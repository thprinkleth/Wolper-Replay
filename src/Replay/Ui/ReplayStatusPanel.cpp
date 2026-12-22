#include "src/Replay/Ui/ReplayStatusPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/Ui/ReplayTitle.h"
#include "src/Replay/Ui/ReplayUiTheme.h"

namespace ReplayStatusPanel {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        namespace Theme = ReplayUiTheme;
        using ReplayRuntime::Stage;

        constexpr float kBarHeight = 4.0f;

        // How far playback is, or something moving while that is unknown.
        void ProgressBar(const ImVec2& origin, const float width, const ImU32 color, const float fraction, const bool unknown) {
            ImDrawList* const draw = ImGui::GetWindowDrawList();
            const ImVec2 end(origin.x + width, origin.y + kBarHeight);
            constexpr float rounding = kBarHeight * 0.5f;
            draw->AddRectFilled(origin, end, Theme::Faded(Palette::Fill), rounding);
            float left = origin.x;
            float right = origin.x + width * std::clamp(fraction, 0.0f, 1.0f);
            if (unknown) {
                const float span = width * 0.28f;
                const float travel = static_cast<float>(std::fmod(ImGui::GetTime() * 0.9, 1.0)) * (width + span);
                left = (std::max)(origin.x, origin.x + travel - span);
                right = (std::min)(end.x, origin.x + travel);
            }
            if (right > left) draw->AddRectFilled(ImVec2(left, origin.y), ImVec2(right, end.y), Theme::Faded(color), rounding);
        }

        std::string Title(const ReplayRuntime::OverlaySnapshot& snapshot) {
            if (snapshot.streamStopping) return "Stopping stream";
            if (snapshot.streamBuffering) return "Buffering stream";
            if (snapshot.stage == Stage::Recording) return "Recording " + Theme::DurationLabel(snapshot.recordingSeconds);
            if (snapshot.streaming && snapshot.stage == Stage::PlaybackPlaying) return "Watching live";
            return Theme::StageLabel(snapshot.stage);
        }

        std::string SpeedLabel(const ReplayRuntime::OverlaySnapshot& snapshot) {
            if (snapshot.stage != Stage::PlaybackPlaying && snapshot.stage != Stage::PlaybackPaused) return {};
            char buffer[16]{};
            sprintf_s(buffer, "%gx", snapshot.playbackSpeed);
            return buffer;
        }
    } // namespace

    void RenderOverlay(const ReplayRuntime::OverlaySnapshot& snapshot) {
        const float fontSize = ImGui::GetFontSize();
        const float gap = std::round(fontSize * 0.7f);
        const bool loading = snapshot.stage == Stage::PlaybackLoading;
        const bool playback = snapshot.mode == ReplayRuntime::Mode::Playback;
        const std::string title = Title(snapshot);
        const std::string name = ReplayTitle::Of(snapshot.activeRecording).Line();
        const std::string speed = SpeedLabel(snapshot);
        const char* detail = loading ? Theme::LoadDetail(snapshot.loadPhase) : nullptr;

        const Theme::TextStyle strong{Palette::Text, true};
        const Theme::TextStyle muted{Palette::TextMuted};
        const float titleWidth = Theme::TextWidth(title.c_str(), strong);
        const float speedWidth = speed.empty() ? 0.0f : Theme::TextWidth(speed.c_str(), muted) + gap;
        const float nameWidth = name.empty() ? 0.0f : Theme::TextWidth(name.c_str(), muted) + gap;
        const float lineWidth = Theme::DotIndent() + titleWidth + nameWidth + speedWidth + 1.0f;
        // As wide as a loading line, so it holds still while a replay opens.
        const float width = std::clamp(std::ceil(lineWidth), playback ? fontSize * 19.0f : fontSize * 8.0f, fontSize * 32.0f);

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 18.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        UiWidgets::PushHudStyle("WolperReplayStatus", 0.82f, ImVec2(14.0f, 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("Replay status###WolperReplayStatus", nullptr, flags)) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float right = origin.x + width;
            Theme::Dot(ImVec2(origin.x + std::round(fontSize * 0.42f), origin.y + std::round(fontSize * 0.55f)), Theme::StageTone(snapshot.stage), loading || snapshot.stage == Stage::Recording);
            const float titleX = origin.x + Theme::DotIndent();
            Theme::TextLine(ImVec2(titleX, origin.y), right + 1.0f, title.c_str(), strong);
            if (!speed.empty()) Theme::TextLine(ImVec2(right - speedWidth + gap, origin.y), right + 1.0f, speed.c_str(), muted);
            if (!name.empty()) Theme::TextLine(ImVec2(titleX + titleWidth + gap, origin.y), right - speedWidth + 1.0f, name.c_str(), muted);

            float height = fontSize;
            if (detail) {
                Theme::TextLine(ImVec2(titleX, origin.y + height + 3.0f), right + 1.0f, detail, {Palette::TextMuted, false, true});
                height += 3.0f + Theme::SmallSize();
            }
            if (playback) {
                const float barTop = height + std::round(fontSize * 0.5f);
                ProgressBar(ImVec2(origin.x, origin.y + barTop), width, UiWidgets::ToneColor(Theme::StageTone(snapshot.stage)), snapshot.playbackPercent, loading || snapshot.streaming);
                height = barTop + kBarHeight;
            }
            ImGui::Dummy(ImVec2(width, height));
        }
        ImGui::End();
        ImGui::PopStyleVar();
        UiWidgets::PopHudStyle();
    }
} // namespace ReplayStatusPanel
