#include "src/Replay/Ui/ReplayUiTheme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "src/Overlay/UiWidgets.h"

namespace ReplayUiTheme {
    ImU32 TeamColor(const int column) {
        return column == 0 ? kLeftTeamColor : kRightTeamColor;
    }

    const char* StageLabel(const ReplayRuntime::Stage stage) {
        switch (stage) {
            case ReplayRuntime::Stage::Lobby:
                return "Ready";
            case ReplayRuntime::Stage::MatchLive:
                return "Match live";
            case ReplayRuntime::Stage::Recording:
                return "Recording";
            case ReplayRuntime::Stage::PlaybackLoading:
                return "Loading replay";
            case ReplayRuntime::Stage::PlaybackPlaying:
                return "Replay";
            case ReplayRuntime::Stage::PlaybackPaused:
                return "Replay paused";
            case ReplayRuntime::Stage::NoGame:
            default:
                return "Waiting for Paladins";
        }
    }

    const char* StageDetail(const ReplayRuntime::Stage stage, const ReplayRuntime::LoadPhase phase) {
        if (stage == ReplayRuntime::Stage::PlaybackLoading) {
            switch (phase) {
                case ReplayRuntime::LoadPhase::WaitingForStream:
                    return "Downloading initial replay frames";
                case ReplayRuntime::LoadPhase::Travelling:
                    return "Leaving the menu and opening the demo file";
                case ReplayRuntime::LoadPhase::WorldReady:
                    return "Replay world loaded, creating the spectator";
                case ReplayRuntime::LoadPhase::Stabilising:
                    return "Spectator found, waiting for it to settle";
                case ReplayRuntime::LoadPhase::Ready:
                case ReplayRuntime::LoadPhase::None:
                default:
                    return "Preparing playback";
            }
        }

        switch (stage) {
            case ReplayRuntime::Stage::Lobby:
                return "In the menu - a replay can be started";
            case ReplayRuntime::Stage::MatchLive:
                return "In a match - recording can be started";
            case ReplayRuntime::Stage::Recording:
                return "Writing this match to disk";
            case ReplayRuntime::Stage::PlaybackPlaying:
                return "Replay is running";
            case ReplayRuntime::Stage::PlaybackPaused:
                return "Replay is held on this frame";
            case ReplayRuntime::Stage::NoGame:
            default:
                return "Paladins is not ready yet";
        }
    }

    ImVec4 StageColor(const ReplayRuntime::Stage stage) {
        namespace Palette = OverlayMenuTheme::Palette;
        switch (stage) {
            case ReplayRuntime::Stage::Recording:
                return ImGui::ColorConvertU32ToFloat4(Palette::Danger);
            case ReplayRuntime::Stage::PlaybackPlaying:
                return ImGui::ColorConvertU32ToFloat4(Palette::Info);
            case ReplayRuntime::Stage::PlaybackPaused:
                return ImGui::ColorConvertU32ToFloat4(Palette::Warning);
            case ReplayRuntime::Stage::PlaybackLoading:
                return ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
            case ReplayRuntime::Stage::Lobby:
            case ReplayRuntime::Stage::MatchLive:
                return ImGui::ColorConvertU32ToFloat4(Palette::Success);
            case ReplayRuntime::Stage::NoGame:
            default:
                return ImGui::ColorConvertU32ToFloat4(Palette::TextMuted);
        }
    }

    bool StageIsBusy(const ReplayRuntime::Stage stage) {
        return stage == ReplayRuntime::Stage::PlaybackLoading || stage == ReplayRuntime::Stage::Recording;
    }

    void StatusDot(const ReplayRuntime::Stage stage, const float radius) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float height = ImGui::GetTextLineHeight();
        const ImVec2 center(origin.x + radius, origin.y + height * 0.5f);

        // Recording and loading are live work, so only they pulse.
        ImVec4 color = StageColor(stage);
        if (StageIsBusy(stage)) {
            const float pulse = 0.4f + 0.6f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f));
            color.w *= pulse;
        }

        ImGui::GetWindowDrawList()->AddCircleFilled(center, radius, ImGui::GetColorU32(color), 20);

        ImGui::Dummy(ImVec2(radius * 2.0f + 4.0f, height));
        ImGui::SameLine();
    }

    bool SwitchRow(const char* label, std::atomic_bool& value, const char* help) {
        bool plain = value.load(std::memory_order_acquire);
        if (!UiWidgets::SwitchRow(label, &plain, help)) return false;
        value.store(plain, std::memory_order_release);
        return true;
    }

    std::string FileSizeLabel(const std::uint64_t bytes) {
        constexpr double kKibibyte = 1024.0;
        constexpr double kMebibyte = kKibibyte * kKibibyte;

        char buffer[32]{};
        const double mebibytes = static_cast<double>(bytes) / kMebibyte;
        if (mebibytes >= 1.0) {
            sprintf_s(buffer, "%.1f MiB", mebibytes);
        } else {
            sprintf_s(buffer, "%.0f KiB", static_cast<double>(bytes) / kKibibyte);
        }
        return buffer;
    }

    std::string DurationLabel(const int seconds) {
        const int safe = seconds < 0 ? 0 : seconds;
        char buffer[32]{};
        if (safe >= 3600) {
            sprintf_s(buffer, "%d:%02d:%02d", safe / 3600, (safe / 60) % 60, safe % 60);
        } else {
            sprintf_s(buffer, "%d:%02d", safe / 60, safe % 60);
        }
        return buffer;
    }

    bool MatchesSearch(const std::string& text, const char* search) {
        if (!search || *search == '\0') return true;

        const std::string pattern(search);
        const auto match = std::search(text.begin(), text.end(), pattern.begin(), pattern.end(), [](const unsigned char a, const unsigned char b) { return std::tolower(a) == std::tolower(b); });
        return match != text.end();
    }
} // namespace ReplayUiTheme
