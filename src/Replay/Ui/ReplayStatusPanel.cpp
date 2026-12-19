#include "src/Replay/Ui/ReplayStatusPanel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/Ui/ReplayUiTheme.h"

namespace ReplayStatusPanel {
    namespace {
        constexpr float kBarHeight = 4.0f;

        void ProgressBar(const ImVec4& color, const float fraction, const bool indeterminate) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            if (width <= 0.0f) return;

            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImU32 track = ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, 0.18f));
            const ImU32 fill = ImGui::GetColorU32(color);
            draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + kBarHeight), track, kBarHeight * 0.5f);

            if (indeterminate) {
                const float span = width * 0.28f;
                const float travel = static_cast<float>(std::fmod(ImGui::GetTime() * 0.9, 1.0)) * (width + span);
                const float start = (std::max)(origin.x, origin.x + travel - span);
                const float end = (std::min)(origin.x + width, origin.x + travel);
                if (end > start) {
                    draw->AddRectFilled(ImVec2(start, origin.y), ImVec2(end, origin.y + kBarHeight), fill, kBarHeight * 0.5f);
                }
            } else if (fraction > 0.0f) {
                const float end = origin.x + width * (fraction > 1.0f ? 1.0f : fraction);
                draw->AddRectFilled(origin, ImVec2(end, origin.y + kBarHeight), fill, kBarHeight * 0.5f);
            }

            ImGui::Dummy(ImVec2(width, kBarHeight));
        }

        std::string TrailingLabel(const ReplayRuntime::Stage stage, const float speed, const int recordingSeconds) {
            switch (stage) {
                case ReplayRuntime::Stage::Recording:
                    return ReplayUiTheme::DurationLabel(recordingSeconds);
                case ReplayRuntime::Stage::PlaybackPlaying:
                case ReplayRuntime::Stage::PlaybackPaused: {
                    char buffer[16]{};
                    sprintf_s(buffer, "%.2fx", speed);
                    return buffer;
                }
                default:
                    return {};
            }
        }

        const char* StatusTitle(const ReplayRuntime::Stage stage, const bool streaming, const bool buffering, const bool stopping) {
            if (stopping) return "Stopping stream";
            if (buffering) return "Buffering stream";
            if (streaming) return "Stream playback";
            return ReplayUiTheme::StageLabel(stage);
        }

        const char* StatusDetail(const ReplayRuntime::Snapshot& snapshot) {
            if (snapshot.streamStopping) return "Waiting for the downloader to exit.";
            if (snapshot.streamBuffering) return "Waiting for the recording to provide more frames.";
            if (snapshot.streamComplete) return "Recording finished. Playing received frames.";
            return ReplayUiTheme::StageDetail(snapshot.stage, snapshot.loadPhase);
        }

        bool ShowsBar(const ReplayRuntime::Stage stage) {
            return stage == ReplayRuntime::Stage::PlaybackLoading || stage == ReplayRuntime::Stage::PlaybackPlaying || stage == ReplayRuntime::Stage::PlaybackPaused || stage == ReplayRuntime::Stage::Recording;
        }
    } // namespace

    void RenderCard(const ReplayRuntime::Snapshot& snapshot) {
        const ImVec4 color = ReplayUiTheme::StageColor(snapshot.stage);

        UiWidgets::BeginCard("ReplayStatusCard", ImVec2(0.0f, 0.0f), ImGui::ColorConvertFloat4ToU32(color));

        ReplayUiTheme::StatusDot(snapshot.stage, 6.0f);
        ImGui::TextColored(color, "%s", StatusTitle(snapshot.stage, snapshot.streaming, snapshot.streamBuffering, snapshot.streamStopping));

        const std::string trailing = TrailingLabel(snapshot.stage, snapshot.playbackSpeed, snapshot.recordingSeconds);
        if (!trailing.empty()) {
            const ImVec2 size = ImGui::CalcTextSize(trailing.c_str());
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - size.x);
            ImGui::TextColored(color, "%s", trailing.c_str());
        }

        UiWidgets::Caption(StatusDetail(snapshot));
        if (!snapshot.activeRecording.empty()) {
            ImGui::TextWrapped("%s", snapshot.activeRecording.c_str());
        }

        if (ShowsBar(snapshot.stage)) {
            ImGui::Spacing();
            const bool loading = snapshot.stage == ReplayRuntime::Stage::PlaybackLoading || snapshot.stage == ReplayRuntime::Stage::Recording;
            ProgressBar(color, snapshot.playbackPercent, loading || snapshot.streaming);
        }

        UiWidgets::EndCard();
    }

    void RenderOverlay(const ReplayRuntime::OverlaySnapshot& snapshot) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 18.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(240.0f, 0.0f), ImVec2(520.0f, FLT_MAX));
        UiWidgets::PushHudStyle("WolperReplayStatus", 0.82f, ImVec2(14.0f, 10.0f));

        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("Replay status###WolperReplayStatus", nullptr, flags)) {
            const ImVec4 color = ReplayUiTheme::StageColor(snapshot.stage);

            ReplayUiTheme::StatusDot(snapshot.stage, 5.0f);
            ImGui::TextColored(color, "%s", StatusTitle(snapshot.stage, snapshot.streaming, snapshot.streamBuffering, snapshot.streamStopping));

            const std::string trailing = TrailingLabel(snapshot.stage, snapshot.playbackSpeed, snapshot.recordingSeconds);
            if (!trailing.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(OverlayMenuTheme::Palette::TextMuted), "%s", trailing.c_str());
            }
            if (!snapshot.activeRecording.empty()) {
                ImGui::SameLine();
                ImGui::TextUnformatted(snapshot.activeRecording.c_str());
            }

            if (snapshot.stage == ReplayRuntime::Stage::PlaybackLoading) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(OverlayMenuTheme::Palette::TextMuted), "%s", ReplayUiTheme::StageDetail(snapshot.stage, snapshot.loadPhase));
            }
            if (ShowsBar(snapshot.stage)) {
                const bool loading = snapshot.stage == ReplayRuntime::Stage::PlaybackLoading || snapshot.stage == ReplayRuntime::Stage::Recording;
                ProgressBar(color, snapshot.playbackPercent, loading || snapshot.streaming);
            }
        }
        ImGui::End();
        UiWidgets::PopHudStyle();
    }
} // namespace ReplayStatusPanel
