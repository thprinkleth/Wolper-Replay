#include "src/Replay/Ui/ReplayRecorderPanel.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <windows.h>

#include "ext/imgui/imgui.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Streaming/ReplayConnection.h"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"
#include "src/Replay/Ui/ReplayUiTheme.h"

namespace ReplayRecorderPanel {
    namespace {
        // Starting a stream and changing its password share one prompt.
        constexpr const char* kStreamPrompt = "###ReplayStreamPrompt";
        // Kept only while the prompt is open, never written to ReplayProduct settings.
        char g_streamPassword[129]{};
        bool g_changingStreamPassword = false;

        void OpenStreamPasswordPrompt(const bool changingPassword) {
            SecureZeroMemory(g_streamPassword, sizeof(g_streamPassword));
            g_changingStreamPassword = changingPassword;
            ImGui::OpenPopup(kStreamPrompt);
        }

        void RenderStreamPasswordPrompt(const ReplayRuntime::Snapshot& snapshot) {
            if (!ImGui::IsPopupOpen(kStreamPrompt)) {
                SecureZeroMemory(g_streamPassword, sizeof(g_streamPassword));
                return;
            }

            ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 26.0f, 0.0f));
            const std::string title = std::string(g_changingStreamPassword ? "Stream password" : "Start stream") + kStreamPrompt;
            if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

            const bool available = g_changingStreamPassword ? snapshot.mode == ReplayRuntime::Mode::Recording && snapshot.recordingShared && ReplayPublisher::Active() : snapshot.mode != ReplayRuntime::Mode::Recording && snapshot.canStartRecording && ReplayConnection::Connected();
            if (!available) {
                SecureZeroMemory(g_streamPassword, sizeof(g_streamPassword));
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                return;
            }

            if (g_changingStreamPassword) {
                UiWidgets::Caption("Viewers must unlock again.");
                ImGui::Spacing();
            }
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            const bool submitted = UiWidgets::TextField("##StreamPassword", "Password (optional)", g_streamPassword, sizeof(g_streamPassword), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::Spacing();
            if (!g_changingStreamPassword) {
                float delay = static_cast<float>(ReplayProduct::state.streamDelaySeconds);
                if (UiWidgets::SliderRow("StreamDelay", "Delay", &delay, static_cast<float>(ReplayStreamValidation::MinDelaySeconds), static_cast<float>(ReplayStreamValidation::MaxDelaySeconds), "%.0f seconds", "Longer delays stutter less on a weak connection.")) {
                    ReplayProduct::state.streamDelaySeconds = static_cast<int>(std::round(delay));
                }
                ImGui::Spacing();
            }
            const float buttonWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            bool close = false;
            if (UiWidgets::Button(g_changingStreamPassword ? "Update access" : "Start stream", ImVec2(buttonWidth, 0.0f), UiWidgets::ButtonKind::Primary) || submitted) {
                if (g_changingStreamPassword)
                    ReplayPublisher::ChangePassword(g_streamPassword);
                else
                    ReplayRuntime::RequestStartRecording({}, true, g_streamPassword, ReplayProduct::state.streamDelaySeconds);
                close = true;
            }
            ImGui::SameLine();
            if (UiWidgets::Button("Cancel", ImVec2(buttonWidth, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
            if (close) {
                SecureZeroMemory(g_streamPassword, sizeof(g_streamPassword));
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        void RenderPlayerKeys() {
            UiWidgets::KeybindRow("Player menu", "ReplayQuickControls", ReplayProduct::state.quickControlsKey, "Opens the player picker over the game.");
            UiWidgets::KeybindRow("Clip", "ReplayClipKey", ReplayProduct::state.clipKey, "Press again to save the clip.");
        }

        void RenderPlannedName(const ReplayRuntime::Snapshot& snapshot) {
            const bool canClear = ReplayProduct::state.plannedRecordingName[0] != '\0';
            const float clearWidth = canClear ? ImGui::GetFrameHeight() : 0.0f;
            const float inputWidth = canClear ? (std::max)(1.0f, ImGui::GetContentRegionAvail().x - clearWidth - ImGui::GetStyle().ItemSpacing.x) : -1.0f;

            if (UiWidgets::TextField("##ReplayPlannedName", "Name (automatic when empty)", ReplayProduct::state.plannedRecordingName, ReplayProduct::kRecordingNameLimit, 0, inputWidth)) {
                ReplayProduct::SetPlannedRecordingName(ReplayProduct::state.plannedRecordingName);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Empty names use the champion, map, and time.");

            if (canClear) {
                ImGui::SameLine();
                if (UiWidgets::IconButton("ClearPlannedName", UiWidgets::Icon::Close, "Clear name")) ReplayProduct::SetPlannedRecordingName({});
            }

            if (snapshot.liveMatch && !snapshot.plannedFileName.empty()) {
                const std::string savesAs = "Saves as " + snapshot.plannedFileName;
                UiWidgets::Caption(savesAs.c_str());
            }
        }

        void StartButtonTooltip(const ReplayRuntime::Snapshot& snapshot, const char* availableHelp) {
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) return;
            if (!snapshot.canStartRecording) {
                UiWidgets::Tooltip("Available once a live match begins.");
            } else if (availableHelp) {
                UiWidgets::Tooltip(availableHelp);
            }
        }

        // Record, plus Stream once a stream key is connected. While recording,
        // one Stop button replaces both.
        void RenderControls(const ReplayRuntime::Snapshot& snapshot) {
            const bool recording = snapshot.mode == ReplayRuntime::Mode::Recording;
            const bool canStream = !recording && ReplayConnection::Connected();
            const ImGuiStyle& style = ImGui::GetStyle();
            const float actionsWidth = ImGui::GetContentRegionAvail().x;
            const float actionWidth = canStream ? (actionsWidth - style.ItemSpacing.x) * 0.5f : actionsWidth;

            if (recording) {
                if (UiWidgets::Button(snapshot.recordingShared ? "Stop stream" : "Stop", ImVec2(actionWidth, 0.0f), UiWidgets::ButtonKind::Danger)) ReplayRuntime::RequestStop();
            } else {
                ImGui::BeginDisabled(!snapshot.canStartRecording);
                if (UiWidgets::Button("Record", ImVec2(actionWidth, 0.0f), UiWidgets::ButtonKind::Primary)) ReplayRuntime::RequestStartRecording({});
                StartButtonTooltip(snapshot, canStream ? "Saves this match to your local replays." : nullptr);
                if (canStream) {
                    ImGui::SameLine();
                    if (UiWidgets::Button("Stream", ImVec2(actionWidth, 0.0f))) {
                        OpenStreamPasswordPrompt(false);
                    }
                    StartButtonTooltip(snapshot, "Streams this match and saves it too.");
                }
                ImGui::EndDisabled();
            }
        }
    } // namespace

    void RenderSettings() {
        UiWidgets::BeginSection("Replays");
        UiWidgets::SwitchRow("Status over the game", &ReplayProduct::state.showStatus);
        ReplayUiTheme::SwitchRow("Pause on start", ReplayProduct::state.pauseOnJoin, "Opens replays paused, with the player picker.");
        RenderPlayerKeys();
        UiWidgets::EndSection();
    }

    void RenderRecordRate() {
        static constexpr UiWidgets::Segment kSmoothness[] = {
            {"Normal", nullptr, true, "Saved 30 times a second. Smallest files."},
            {"Smooth", nullptr, true, "Saved 60 times a second."},
            {"Smoother", nullptr, true, "Saved 120 times a second."},
            {"Exact", nullptr, true, "Saves every frame you see, as it happened. Biggest files, costs the most FPS."},
        };
        static_assert(std::size(kSmoothness) == std::size(ReplayProduct::kRecordRates));
        constexpr const char* kLabel = "Smoothness";
        constexpr const char* kHelp = "How smoothly your own aim and movement play back. Smoother costs FPS and makes bigger files.";
        const int rate = ReplayProduct::state.recordRate.load(std::memory_order_acquire);
        int index = static_cast<int>(std::ranges::find(ReplayProduct::kRecordRates, rate) - std::begin(ReplayProduct::kRecordRates));

        // The choices are wider than the list's control column, where a
        // SegmentedRow would put them under the label; they stay beside the
        // label while it has room.
        const float width = UiWidgets::SegmentedWidth(kSmoothness, IM_ARRAYSIZE(kSmoothness));
        const float labelRoom = ImGui::CalcTextSize(kLabel).x + ImGui::GetFontSize() * 3.0f;
        bool changed = false;
        if (width + labelRoom <= ImGui::GetContentRegionAvail().x) {
            UiWidgets::BeginRow(kLabel, kHelp, width);
            changed = UiWidgets::Segmented("replayRecordRate", kSmoothness, IM_ARRAYSIZE(kSmoothness), &index, width);
            UiWidgets::EndRow();
        } else {
            changed = UiWidgets::SegmentedRow("replayRecordRate", kLabel, kSmoothness, IM_ARRAYSIZE(kSmoothness), &index, kHelp);
        }
        if (changed) ReplayProduct::state.recordRate.store(ReplayProduct::kRecordRates[index], std::memory_order_release);
    }

    void RenderNextRecording(const ReplayRuntime::Snapshot& snapshot) {
        UiWidgets::BeginSection("Next recording");
        UiWidgets::BeginBlock();
        RenderPlannedName(snapshot);
        RenderControls(snapshot);
        UiWidgets::EndBlock();
        ReplayUiTheme::SwitchRow("Record every match", ReplayProduct::state.autoRecord, nullptr);
        RenderRecordRate();
        if (snapshot.mode == ReplayRuntime::Mode::Recording && snapshot.recordingShared && ReplayPublisher::Active()) {
            ImGui::BeginDisabled(ReplayPublisher::Status() == "Updating stream password...");
            if (UiWidgets::ActionRow("Change the stream password")) OpenStreamPasswordPrompt(true);
            ImGui::EndDisabled();
        }
        // The section's child window and ID scope must match where the prompt was opened.
        RenderStreamPasswordPrompt(snapshot);
        UiWidgets::EndSection();
    }
} // namespace ReplayRecorderPanel
