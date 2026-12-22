#include "src/Replay/Ui/ReplayRecorderPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <windows.h>

#include "ext/imgui/imgui.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Streaming/ReplayConnection.h"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"
#include "src/Replay/Ui/ReplayTitle.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Settings/Settings.h"

namespace ReplayRecorderPanel {
    namespace {
        namespace Theme = ReplayUiTheme;

        // Starting a stream and changing its password share one prompt. The
        // password is kept only while it is open, never in the settings.
        struct PasswordPrompt {
            char password[129]{};
            bool changing = false;
            bool openRequested = false;
            // The button it opened from, and where the page ends.
            ImVec2 above;
            ImVec2 below;
            float right = 0.0f;
        };

        constexpr const char* kPromptId = "##ReplayStreamPrompt";
        PasswordPrompt g_prompt;

        void ClearPassword() {
            SecureZeroMemory(g_prompt.password, sizeof(g_prompt.password));
        }

        void RequestPrompt(const bool changing) {
            ClearPassword();
            g_prompt.changing = changing;
            g_prompt.openRequested = true;
            const float gap = ImGui::GetStyle().ItemSpacing.y;
            g_prompt.above = ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y - gap);
            g_prompt.below = ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + gap);
            g_prompt.right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        }

        void WriteSeconds(const float value, char* buffer, const std::size_t size) {
            std::snprintf(buffer, size, "%.0f s", value);
        }

        bool PromptApplies(const ReplayRuntime::Snapshot& snapshot) {
            if (g_prompt.changing) return snapshot.mode == ReplayRuntime::Mode::Recording && snapshot.recordingShared && ReplayPublisher::Active();
            return snapshot.mode != ReplayRuntime::Mode::Recording && snapshot.canStartRecording && ReplayConnection::Connected();
        }

        // True when the prompt is done.
        bool PromptContent() {
            const float gap = std::round(ImGui::GetFontSize() * 0.5f);
            UiWidgets::SubHeader(g_prompt.changing ? "New stream password" : "Start stream");
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            const bool entered = UiWidgets::TextField("##StreamPassword", "Password (optional)", g_prompt.password, sizeof(g_prompt.password), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::Dummy(ImVec2(0.0f, gap));
            if (g_prompt.changing) {
                UiWidgets::Caption("Viewers must unlock the stream again.");
            } else {
                float delay = static_cast<float>(ReplayProduct::state.streamDelaySeconds);
                UiWidgets::BeginDials(1, true);
                if (UiWidgets::DialAmount("StreamDelay", "Delay", &delay, static_cast<float>(ReplayStreamValidation::MinDelaySeconds), static_cast<float>(ReplayStreamValidation::MaxDelaySeconds), WriteSeconds, "How far viewers are behind the match. A longer delay stutters less on a weak connection.")) ReplayProduct::state.streamDelaySeconds = static_cast<int>(std::round(delay));
                UiWidgets::EndDials();
            }
            ImGui::Dummy(ImVec2(0.0f, gap));

            const float buttonWidth = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
            if (UiWidgets::Button(g_prompt.changing ? "Change password" : "Start stream", ImVec2(buttonWidth, 0.0f), UiWidgets::ButtonKind::Primary) || entered) {
                if (g_prompt.changing)
                    ReplayPublisher::ChangePassword(g_prompt.password);
                else
                    ReplayRuntime::RequestStartRecording({}, true, g_prompt.password, ReplayProduct::state.streamDelaySeconds);
                return true;
            }
            ImGui::SameLine();
            return UiWidgets::Button("Cancel", ImVec2(buttonWidth, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        }

        void RenderStatus(const ReplayRuntime::Snapshot& snapshot) {
            using ReplayRuntime::Stage;
            const bool recording = snapshot.stage == Stage::Recording;
            std::string text = Theme::StageLabel(snapshot.stage);
            std::string detail;
            std::string tooltip;
            if (recording) {
                text = (snapshot.recordingShared ? "Recording and streaming " : "Recording ") + Theme::DurationLabel(snapshot.recordingSeconds);
                detail = ReplayTitle::Of(snapshot.activeRecording).Line();
                tooltip = snapshot.activeRecording;
            } else if (snapshot.liveMatch && !snapshot.plannedFileName.empty()) {
                detail = "Saves as " + ReplayTitle::Of(snapshot.plannedFileName).Line();
                tooltip = snapshot.plannedFileName;
            } else if (snapshot.stage == Stage::NoGame) {
                detail = "The game has not finished starting";
            } else {
                detail = ReplayProduct::state.autoRecord.load(std::memory_order_acquire) ? "Your next match is recorded" : "You can record once a match begins";
            }
            Theme::State(Theme::StageTone(snapshot.stage), text.c_str(), detail.c_str(), recording, tooltip.c_str());
        }

        void RenderPlannedName(const bool recording) {
            const bool canClear = ReplayProduct::state.plannedRecordingName[0] != '\0';
            const float clearWidth = canClear ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
            if (UiWidgets::TextField("##ReplayPlannedName", recording ? "Name of the next one (optional)" : "Name (optional)", ReplayProduct::state.plannedRecordingName, ReplayProduct::kRecordingNameLimit, 0, (std::max)(1.0f, ImGui::GetContentRegionAvail().x - clearWidth))) {
                ReplayProduct::SetPlannedRecordingName(ReplayProduct::state.plannedRecordingName);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Without one, your champion, the map and the time name it.");
            if (!canClear) return;
            ImGui::SameLine();
            if (UiWidgets::IconButton("ClearPlannedName", UiWidgets::Icon::Close, "Clear name")) ReplayProduct::SetPlannedRecordingName({});
        }

        void StartTooltip(const ReplayRuntime::Snapshot& snapshot, const char* help) {
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) return;
            if (!snapshot.canStartRecording)
                UiWidgets::Tooltip("Available once a live match begins.");
            else if (help)
                UiWidgets::Tooltip(help);
        }

        // Record, plus Stream once a publisher key is connected. While
        // recording, one Stop button replaces both.
        void RenderControls(const ReplayRuntime::Snapshot& snapshot) {
            const float width = ImGui::GetContentRegionAvail().x;
            if (snapshot.mode == ReplayRuntime::Mode::Recording) {
                if (UiWidgets::Button(snapshot.recordingShared ? "Stop stream" : "Stop", ImVec2(width, 0.0f), UiWidgets::ButtonKind::Danger)) ReplayRuntime::RequestStop();
                return;
            }

            const bool canStream = ReplayConnection::Connected();
            const float buttonWidth = canStream ? std::floor((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f) : width;
            ImGui::BeginDisabled(!snapshot.canStartRecording);
            if (UiWidgets::Button("Record", ImVec2(buttonWidth, 0.0f), UiWidgets::ButtonKind::Primary)) ReplayRuntime::RequestStartRecording({});
            StartTooltip(snapshot, canStream ? "Saves this match to your replays." : nullptr);
            if (canStream) {
                ImGui::SameLine();
                if (UiWidgets::Button("Stream", ImVec2(buttonWidth, 0.0f))) RequestPrompt(false);
                StartTooltip(snapshot, "Streams this match and saves it too.");
            }
            ImGui::EndDisabled();
        }

        void RenderRecordRate() {
            static constexpr UiWidgets::Segment kSmoothness[] = {
                {"Normal", nullptr, true, "Saved 30 times a second. Smallest files."},
                {"Smooth", nullptr, true, "Saved 60 times a second."},
                {"Smoother", nullptr, true, "Saved 120 times a second."},
                {"Exact", nullptr, true, "Saves every frame you see, as it happened. Biggest files, costs the most FPS."},
            };
            static_assert(std::size(kSmoothness) == std::size(ReplayProduct::kRecordRates));
            const int rate = ReplayProduct::state.recordRate.load(std::memory_order_acquire);
            int index = static_cast<int>(std::ranges::find(ReplayProduct::kRecordRates, rate) - std::begin(ReplayProduct::kRecordRates));
            if (UiWidgets::RingChoice("replayRecordRate", "Smoothness", kSmoothness, static_cast<int>(std::size(kSmoothness)), &index, "How smoothly your own aim and movement play back. Smoother costs FPS and makes bigger files.")) ReplayProduct::state.recordRate.store(ReplayProduct::kRecordRates[index], std::memory_order_release);
        }
    } // namespace

    void RenderRecording(const ReplayRuntime::Snapshot& snapshot) {
        const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
        UiWidgets::BeginRings("Recording");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        RenderStatus(snapshot);
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
        RenderPlannedName(snapshot.mode == ReplayRuntime::Mode::Recording);
        RenderControls(snapshot);
        ImGui::PopStyleVar();
        ImGui::Dummy(ImVec2(0.0f, spacing.y));
        Theme::RingSwitch("Record every match", ReplayProduct::state.autoRecord);
        RenderRecordRate();
        UiWidgets::EndRings();
    }

    void RenderWatching() {
        UiWidgets::BeginRings("Watching");
        bool changed = Theme::RingSwitch("Pause on start", ReplayProduct::state.pauseOnJoin, "Opens replays paused, with the player menu.");
        changed |= Theme::RingSwitch("Stay on player", ReplayProduct::state.keepAttached, "Keeps watching them after they respawn.");
        changed |= Theme::RingSwitch("Hide nametags", ReplayProduct::state.hideNametags, "Also hides health bars.");
        changed |= UiWidgets::RingSwitch("Status over the game", &ReplayProduct::state.showStatus, "At the top of the screen, while you record as well.");
        UiWidgets::EndRings();
        if (changed) SaveSettings();
    }

    void OpenPasswordPrompt() {
        RequestPrompt(true);
    }

    void RenderPasswordPrompt(const ReplayRuntime::Snapshot& snapshot) {
        if (g_prompt.openRequested) {
            g_prompt.openRequested = false;
            ImGui::OpenPopup(kPromptId);
        }
        if (!ImGui::IsPopupOpen(kPromptId)) {
            ClearPassword();
            return;
        }

        // Under its button, or above where the screen ends before it does.
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float fontSize = ImGui::GetFontSize();
        const float width = std::round(fontSize * 21.0f);
        const bool upward = viewport->WorkPos.y + viewport->WorkSize.y - g_prompt.below.y < fontSize * 18.0f;
        const ImVec2 anchor = upward ? g_prompt.above : g_prompt.below;
        ImGui::SetNextWindowPos(ImVec2((std::max)(fontSize, (std::min)(anchor.x, g_prompt.right - width)), anchor.y), ImGuiCond_Always, ImVec2(0.0f, upward ? 1.0f : 0.0f));
        ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
        const bool open = ImGui::BeginPopup(kPromptId);
        ImGui::PopStyleVar();
        if (!open) return;
        if (!PromptApplies(snapshot) || PromptContent()) {
            ClearPassword();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
} // namespace ReplayRecorderPanel
