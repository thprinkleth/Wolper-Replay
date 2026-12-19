#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Replay/ReplayRuntime.h"

namespace ReplayUiTheme {
    constexpr ImU32 kLeftTeamColor = IM_COL32(91, 177, 255, 255);
    constexpr ImU32 kRightTeamColor = IM_COL32(247, 104, 116, 255);
    constexpr ImU32 kStarColor = IM_COL32(255, 198, 74, 255);
    constexpr ImU32 kStarIdleColor = OverlayMenuTheme::Palette::TextFaint;

    ImU32 TeamColor(int column);

    const char* StageLabel(ReplayRuntime::Stage stage);
    const char* StageDetail(ReplayRuntime::Stage stage, ReplayRuntime::LoadPhase phase);
    ImVec4 StageColor(ReplayRuntime::Stage stage);
    bool StageIsBusy(ReplayRuntime::Stage stage);

    void StatusDot(ReplayRuntime::Stage stage, float radius = 5.0f);

    // A switch row bound to a setting the game thread also reads.
    bool SwitchRow(const char* label, std::atomic_bool& value, const char* help = nullptr);

    std::string FileSizeLabel(std::uint64_t bytes);
    std::string DurationLabel(int seconds);
    // Case-insensitive substring match; an empty search matches everything.
    bool MatchesSearch(const std::string& text, const char* search);
} // namespace ReplayUiTheme
