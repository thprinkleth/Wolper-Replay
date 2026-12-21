#include "src/Replay/Ui/ReplayPlaybackPanel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

#include "ext/imgui/imgui.h"
#include "ext/imgui/imgui_internal.h"
#include "src/Settings/Settings.h"
#include "src/Overlay/ChampionPortraits.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiColor.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Runtime/ReplaySoundCheck.h"
#include "src/Replay/Ui/ReplaySpectatorKeys.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/State/StreamerMode.h"

namespace ReplayPlaybackPanel {
    namespace {
        constexpr float kQuickControlsWidth = 560.0f;
        constexpr float kColumnSpacing = 8.0f;
        constexpr float kPortraitSize = 18.0f;
        constexpr float kPortraitSeatHeight = 22.0f;
        constexpr float kQuickButtonHeight = 30.0f;
        constexpr float kTransportHeight = 34.0f;
        constexpr float kSeekBarHeight = 18.0f;
        constexpr float kSeekTrackHeight = 6.0f;
        constexpr float kSeekKnobRadius = 6.0f;
        constexpr float kPageColumnGap = 16.0f;

        float SeatHeight(const bool portraits) {
            return portraits ? kPortraitSeatHeight : ImGui::GetTextLineHeight();
        }

        float SeatPitch(const bool portraits) {
            return SeatHeight(portraits) + ImGui::GetStyle().ItemSpacing.y;
        }

        float ColumnHeaderHeight() {
            return ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f + 1.0f;
        }

        float ColumnHeight(const int rows, const bool portraits) {
            return ImGui::GetStyle().WindowPadding.y * 2.0f + ColumnHeaderHeight() + static_cast<float>(rows) * SeatPitch(portraits);
        }

        const ReplayRuntime::SpectatorTarget* FindSeat(const ReplayRuntime::Snapshot& snapshot, const int column, const int row, int& index) {
            for (std::size_t candidate = 0; candidate < snapshot.targets.size(); ++candidate) {
                const ReplayRuntime::SpectatorTarget& target = snapshot.targets[candidate];
                if (target.column == column && target.row == row) {
                    index = static_cast<int>(candidate);
                    return &target;
                }
            }
            index = -1;
            return nullptr;
        }

        int ColumnTeamId(const ReplayRuntime::Snapshot& snapshot, const int column) {
            for (const ReplayRuntime::SpectatorTarget& target : snapshot.targets) {
                if (target.column == column && target.teamId >= 0) return target.teamId;
            }
            return -1;
        }

        std::string SeatLabel(const int row, const ReplayRuntime::SpectatorTarget& target) {
            std::string label = std::to_string(row + 1);
            label += "  ";
            label += target.name.empty() ? "Player" : StreamerMode::PlayerName(target.name);
            if (!target.champion.empty()) {
                label += "  -  ";
                label += target.champion;
            }
            if (!target.present) {
                label += "   (not in world)";
            } else if (!target.alive) {
                label += "   (dead)";
            }
            return label;
        }

        void DrawChampionPortrait(const ReplayRuntime::SpectatorTarget& target, const ImVec2 position, const ImU32 border, const float alpha) {
            ImDrawList* const draw = ImGui::GetWindowDrawList();
            const ImVec2 maximum(position.x + kPortraitSize, position.y + kPortraitSize);
            constexpr float rounding = 3.0f;

            if (const ImTextureID portrait = ChampionPortraits::Get(target.champion)) {
                draw->AddImageRounded(portrait, position, maximum, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, static_cast<int>(255.0f * alpha)), rounding);
            } else {
                draw->AddRectFilled(position, maximum, IM_COL32(34, 38, 46, static_cast<int>(255.0f * alpha)), rounding);
                const char* const initial = target.champion.empty() ? "?" : target.champion.c_str();
                const ImVec2 glyph = ImGui::CalcTextSize(initial, initial + 1);
                draw->AddText(ImVec2(position.x + (kPortraitSize - glyph.x) * 0.5f, position.y + (kPortraitSize - glyph.y) * 0.5f), IM_COL32(180, 184, 194, static_cast<int>(255.0f * alpha)), initial, initial + 1);
            }

            ImVec4 borderColor = ImGui::ColorConvertU32ToFloat4(border);
            borderColor.w *= alpha;
            draw->AddRect(position, maximum, ImGui::ColorConvertFloat4ToU32(borderColor), rounding);
        }

        void DrawPortraitSeat(const ReplayRuntime::SpectatorTarget& target, const int column, const int row, const bool active, const ImVec2 minimum, const ImVec2 maximum) {
            const float alpha = ImGui::GetStyle().Alpha * (!target.present ? 0.38f : (target.alive ? 1.0f : 0.58f));
            const ImU32 teamColor = ReplayUiTheme::TeamColor(column);
            const ImVec2 portrait(minimum.x + 3.0f, minimum.y + (kPortraitSeatHeight - kPortraitSize) * 0.5f);
            DrawChampionPortrait(target, portrait, teamColor, alpha);

            const float textX = portrait.x + kPortraitSize + 5.0f;
            const float lineHeight = ImGui::GetTextLineHeight();
            const float textY = minimum.y + (kPortraitSeatHeight - lineHeight) * 0.5f;
            const std::string player = std::to_string(row + 1) + "  " + (target.name.empty() ? "Player" : StreamerMode::PlayerName(target.name));

            ImVec4 nameColor = ImGui::GetStyleColorVec4(ImGuiCol_Text);
            nameColor.w *= alpha;

            const char* state = !target.present ? "Not in world" : (!target.alive ? "Dead" : (active ? "Watching" : nullptr));
            const float stateWidth = state ? ImGui::CalcTextSize(state).x : 0.0f;
            const float textMaximumX = state ? maximum.x - stateWidth - 10.0f : maximum.x - 5.0f;
            ImDrawList* const draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(minimum, ImVec2(textMaximumX, maximum.y), true);
            draw->AddText(ImVec2(textX, textY), ImGui::ColorConvertFloat4ToU32(nameColor), player.c_str());
            draw->PopClipRect();

            if (state) {
                ImVec4 stateColor = active ? ImGui::ColorConvertU32ToFloat4(teamColor) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
                stateColor.w *= alpha;
                const float stateHeight = ImGui::CalcTextSize(state).y;
                draw->AddText(ImVec2(maximum.x - stateWidth - 5.0f, minimum.y + (kPortraitSeatHeight - stateHeight) * 0.5f), ImGui::ColorConvertFloat4ToU32(stateColor), state);
            }
        }

        void RenderSeat(const ReplayRuntime::Snapshot& snapshot, const int column, const int row, const bool portraits) {
            int index = -1;
            const ReplayRuntime::SpectatorTarget* target = FindSeat(snapshot, column, row, index);
            const ImVec2 size(ImGui::GetContentRegionAvail().x, SeatHeight(portraits));

            ImGui::PushID(column * 64 + row);
            if (!target) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::Selectable("-", false, ImGuiSelectableFlags_Disabled, size);
                ImGui::PopStyleColor();
                ImGui::PopID();
                return;
            }

            const bool active = snapshot.activeTarget == index;
            if (portraits) {
                const ImVec2 minimum = ImGui::GetCursorScreenPos();
                const ImVec2 maximum(minimum.x + size.x, minimum.y + size.y);
                const bool clicked = ImGui::Selectable("##ReplaySpectatorTarget", active, target->present ? 0 : ImGuiSelectableFlags_Disabled, size);
                if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                DrawPortraitSeat(*target, column, row, active, minimum, maximum);
                if (clicked) ReplayRuntime::RequestSpectateTarget(index);
                ImGui::PopID();
                return;
            }

            ImVec4 color = ImGui::ColorConvertU32ToFloat4(ReplayUiTheme::TeamColor(column));
            if (!target->present) {
                color.w *= 0.40f;
            } else if (!target->alive) {
                color.w *= 0.62f;
            }

            ImGui::PushStyleColor(ImGuiCol_Text, color);
            const bool clicked = ImGui::Selectable(SeatLabel(row, *target).c_str(), active, target->present ? 0 : ImGuiSelectableFlags_Disabled, size);
            ImGui::PopStyleColor();

            if (clicked) ReplayRuntime::RequestSpectateTarget(index);
            ImGui::PopID();
        }

        void RenderTeamColumn(const ReplayRuntime::Snapshot& snapshot, const int column, const int rows, const float width, const bool portraits) {
            constexpr ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

            ImGui::PushID(column);
            ImGui::BeginChild("ReplayTeam", ImVec2(width, ColumnHeight(rows, portraits)), ImGuiChildFlags_Borders, windowFlags);

            const int teamId = ColumnTeamId(snapshot, column);
            const ImVec4 headerColor = ImGui::ColorConvertU32ToFloat4(ReplayUiTheme::TeamColor(column));
            ImGui::PushFont(OverlayMenuTheme::StrongFont());
            if (teamId >= 0) {
                ImGui::TextColored(headerColor, "Team %d", teamId);
            } else {
                ImGui::TextColored(headerColor, "%s", column == 0 ? "Team A" : "Team B");
            }
            ImGui::PopFont();
            ImGui::Separator();

            for (int row = 0; row < rows; ++row) {
                RenderSeat(snapshot, column, row, portraits);
            }

            ImGui::EndChild();
            ImGui::PopID();
        }

        void RenderRoster(const ReplayRuntime::Snapshot& snapshot, const int rows, const bool portraits) {
            const float available = ImGui::GetContentRegionAvail().x;
            const float columnWidth = available > kColumnSpacing ? (available - kColumnSpacing) * 0.5f : 1.0f;

            RenderTeamColumn(snapshot, 0, rows, columnWidth, portraits);
            ImGui::SameLine(0.0f, kColumnSpacing);
            RenderTeamColumn(snapshot, 1, rows, columnWidth, portraits);
        }

        struct SpeedOption {
            const char* label;
            float speed;
        };

        static constexpr SpeedOption kSpeeds[] = {{"0.25x", 0.25f}, {"0.5x", 0.5f}, {"1x", 1.0f}, {"2x", 2.0f}, {"4x", 4.0f}, {"8x", 8.f}};

        bool PauseButton(const char* id, const bool paused, ImVec2 size) {
            if (size.y <= 0.0f) size.y = ImGui::GetFrameHeight();
            if (size.x <= 0.0f) size.x = size.y * 1.7f;
            const bool pressed = UiWidgets::Button(id, size);
            const ImVec2 minimum = ImGui::GetItemRectMin();
            const ImVec2 maximum = ImGui::GetItemRectMax();
            const ImVec2 center((minimum.x + maximum.x) * 0.5f, (minimum.y + maximum.y) * 0.5f + (ImGui::IsItemActive() ? 1.0f : 0.0f));
            const float radius = std::min(size.x, size.y) * 0.22f;
            const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
            ImDrawList* const draw = ImGui::GetWindowDrawList();
            if (paused) {
                draw->AddTriangleFilled(ImVec2(center.x - radius * 0.7f, center.y - radius), ImVec2(center.x + radius * 0.7f, center.y), ImVec2(center.x - radius * 0.7f, center.y + radius), color);
            } else {
                draw->AddRectFilled(ImVec2(center.x - radius, center.y - radius), ImVec2(center.x - radius * 0.3f, center.y + radius), color);
                draw->AddRectFilled(ImVec2(center.x + radius * 0.3f, center.y - radius), ImVec2(center.x + radius, center.y + radius), color);
            }
            return pressed;
        }

        void RenderPauseButton(const ReplayRuntime::Snapshot& snapshot, const ImVec2 size = ImVec2(0.0f, 0.0f)) {
            if (PauseButton("##ReplayPauseResume", snapshot.paused, size)) ReplayRuntime::RequestPauseToggle();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) {
                UiWidgets::Tooltip(snapshot.paused ? "Resume playback" : "Pause playback");
            }
        }

        void RenderSpeedSelector(const ReplayRuntime::Snapshot& snapshot, const float width, const float height = 0.0f) {
            const char* labels[std::size(kSpeeds)];
            int current = -1;
            for (std::size_t index = 0; index < std::size(kSpeeds); ++index) {
                labels[index] = kSpeeds[index].label;
                if (std::abs(snapshot.playbackSpeed - kSpeeds[index].speed) < 0.01f) current = static_cast<int>(index);
            }
            if (UiWidgets::Segmented("##ReplaySpeed", labels, static_cast<int>(std::size(kSpeeds)), &current, width, height)) {
                ReplayRuntime::RequestPlaybackSpeed(kSpeeds[static_cast<std::size_t>(current)].speed);
            }
        }

        std::string TimeLabel(const ReplayRuntime::Snapshot& snapshot, const float seconds, const int frame) {
            if (snapshot.playbackTimingAvailable) return ReplayUiTheme::DurationLabel(static_cast<int>(std::max(0.0f, seconds)));
            return "Frame " + std::to_string(frame);
        }

        // Position on the timeline: by time when the replay's timing is known, else by frame.
        float RailFraction(const ReplayRuntime::Snapshot& snapshot, const int frame, const float seconds) {
            if (snapshot.playbackTimingAvailable && snapshot.playbackDurationSeconds > 0.0f) return std::clamp(seconds / snapshot.playbackDurationSeconds, 0.0f, 1.0f);
            return std::clamp(static_cast<float>(frame) / static_cast<float>(std::max(1, snapshot.playbackTotalFrames)), 0.0f, 1.0f);
        }

        void DrawClipMark(const ReplayRuntime::Snapshot& snapshot, ImDrawList* draw, const float startX, const float railWidth, const float progressX, const float centerY, const float alpha) {
            if (!snapshot.clipMarking || snapshot.playbackTotalFrames <= 0) return;
            const ImU32 color = UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Danger, alpha);
            const float markX = startX + RailFraction(snapshot, snapshot.clipStartFrame, snapshot.clipStartSeconds) * railWidth;
            const float halfTrack = kSeekTrackHeight * 0.5f;
            if (progressX > markX) draw->AddRectFilled(ImVec2(markX, centerY - halfTrack), ImVec2(progressX, centerY + halfTrack), color);
            draw->AddRectFilled(ImVec2(markX - 1.0f, centerY - kSeekBarHeight * 0.5f), ImVec2(markX + 1.0f, centerY + kSeekBarHeight * 0.5f), color);
        }

        // The part of the bar a seek still has to play, up to its target.
        void DrawSeekTarget(const ReplayRuntime::Snapshot& snapshot, ImDrawList* draw, const float startX, const float railWidth, const float progressX, const float centerY, const float alpha) {
            if (!snapshot.seeking) return;
            const ImU32 color = OverlayMenuTheme::Palette::Accent;
            const float targetX = startX + RailFraction(snapshot, snapshot.seekTargetFrame, snapshot.seekTargetSeconds) * railWidth;
            const float halfTrack = kSeekTrackHeight * 0.5f;
            if (targetX > progressX) draw->AddRectFilled(ImVec2(progressX, centerY - halfTrack), ImVec2(targetX, centerY + halfTrack), UiColor::ScaleAlpha(color, alpha * 0.4f));
            draw->AddRectFilled(ImVec2(targetX - 1.0f, centerY - kSeekBarHeight * 0.5f), ImVec2(targetX + 1.0f, centerY + kSeekBarHeight * 0.5f), UiColor::ScaleAlpha(color, alpha));
        }

        void RenderSeekBar(const ReplayRuntime::Snapshot& snapshot, const float width) {
            ImGui::InvisibleButton("##ReplaySeekBar", ImVec2(std::max(1.0f, width), kSeekBarHeight));
            const ImVec2 minimum = ImGui::GetItemRectMin();
            const ImVec2 maximum = ImGui::GetItemRectMax();
            const float alpha = ImGui::GetStyle().Alpha;
            const float centerY = (minimum.y + maximum.y) * 0.5f;
            const float startX = minimum.x + kSeekKnobRadius;
            const float railWidth = std::max(1.0f, maximum.x - minimum.x - kSeekKnobRadius * 2.0f);
            const float halfTrack = kSeekTrackHeight * 0.5f;
            const float progressX = startX + std::clamp(snapshot.playbackPercent, 0.0f, 1.0f) * railWidth;

            ImDrawList* const draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(ImVec2(startX, centerY - halfTrack), ImVec2(startX + railWidth, centerY + halfTrack), UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Raised, alpha), halfTrack);
            draw->AddRectFilled(ImVec2(startX, centerY - halfTrack), ImVec2(progressX, centerY + halfTrack), UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Accent, alpha), halfTrack);
            DrawClipMark(snapshot, draw, startX, railWidth, progressX, centerY, alpha);
            DrawSeekTarget(snapshot, draw, startX, railWidth, progressX, centerY, alpha);

            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (snapshot.streaming) {
                    UiWidgets::Tooltip("A live stream plays in order, so it can't jump to another moment.");
                } else if (snapshot.playbackControlsReady && snapshot.playbackTotalFrames > 0) {
                    const float fraction = std::clamp((ImGui::GetIO().MousePos.x - startX) / railWidth, 0.0f, 1.0f);
                    const float hoverX = startX + fraction * railWidth;
                    draw->AddRectFilled(ImVec2(hoverX - 1.0f, minimum.y), ImVec2(hoverX + 1.0f, maximum.y), UiColor::ScaleAlpha(OverlayMenuTheme::Palette::TextMuted, alpha));
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    const std::string label = "Jump to " + TimeLabel(snapshot, fraction * snapshot.playbackDurationSeconds, static_cast<int>(fraction * static_cast<float>(snapshot.playbackTotalFrames)));
                    UiWidgets::Tooltip(label.c_str());
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ReplayRuntime::RequestSeek(fraction);
                }
            }

            if (snapshot.playbackTotalFrames > 0) {
                draw->AddCircleFilled(ImVec2(progressX, centerY), kSeekKnobRadius, UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Text, alpha), 20);
            }
        }

        // Elapsed time, seek bar, total time. The time columns share one
        // width so the bar does not shift while the clock runs.
        void RenderTimeline(const ReplayRuntime::Snapshot& snapshot) {
            const std::string elapsed = snapshot.streaming ? "Live" : TimeLabel(snapshot, snapshot.playbackSeconds, snapshot.playbackFrame);
            const std::string total = snapshot.streaming ? "" : TimeLabel(snapshot, snapshot.playbackDurationSeconds, snapshot.playbackTotalFrames);
            const float labelWidth = std::max({ImGui::CalcTextSize(elapsed.c_str()).x, ImGui::CalcTextSize(total.c_str()).x, ImGui::CalcTextSize("00:00").x});
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float barWidth = ImGui::GetContentRegionAvail().x - (labelWidth + gap) * 2.0f;
            const float textOffset = (kSeekBarHeight - ImGui::GetTextLineHeight()) * 0.5f;

            const float rowY = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(rowY + textOffset);
            ImGui::TextUnformatted(elapsed.c_str());
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + labelWidth - ImGui::CalcTextSize(elapsed.c_str()).x + gap, rowY));
            RenderSeekBar(snapshot, barWidth);
            ImGui::SameLine(0.0f, gap);
            ImGui::SetCursorPosY(rowY + textOffset);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(OverlayMenuTheme::Palette::TextMuted));
            ImGui::TextUnformatted(total.c_str());
            ImGui::PopStyleColor();
        }

        constexpr const char* kClipHelp = "Saved to your replays.";
        constexpr const char* kRecentClipLabel = "Save last 30 s";

        // The player menu leaves out the 30-second save to stay compact.
        void RenderClipActions(const ReplayRuntime::Snapshot& snapshot, const float height, const float mainWidth, const bool offerRecent) {
            ImGui::BeginDisabled(!snapshot.canClip || snapshot.clipSaving);
            if (!snapshot.clipMarking) {
                if (UiWidgets::Button("Start clip", ImVec2(mainWidth > 0.0f ? mainWidth : UiWidgets::ButtonWidth("Start clip"), height))) ReplayRuntime::RequestClipMark();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) UiWidgets::Tooltip(kClipHelp);
                if (offerRecent) {
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!snapshot.clipCanSaveRecent);
                    if (UiWidgets::Button(kRecentClipLabel, ImVec2(UiWidgets::ButtonWidth(kRecentClipLabel), height))) ReplayRuntime::RequestClipRecent();
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) UiWidgets::Tooltip("Saves the 30 seconds before this moment as a clip.");
                }
            } else {
                ImGui::BeginDisabled(!snapshot.clipCanEnd);
                if (UiWidgets::Button("Save clip", ImVec2(mainWidth > 0.0f ? mainWidth : UiWidgets::ButtonWidth("Save clip", UiWidgets::ButtonKind::Primary), height), UiWidgets::ButtonKind::Primary)) ReplayRuntime::RequestClipMark();
                ImGui::EndDisabled();
                if (!snapshot.clipCanEnd && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) UiWidgets::Tooltip("A clip needs at least a second.");
                ImGui::SameLine();
                if (UiWidgets::Button("Cancel", ImVec2(UiWidgets::ButtonWidth("Cancel"), height))) ReplayRuntime::RequestClipCancel();
            }
            ImGui::EndDisabled();
        }

        float ClipActionsWidth(const ReplayRuntime::Snapshot& snapshot) {
            if (!snapshot.clipMarking) return UiWidgets::ButtonWidth("Start clip") + ImGui::GetStyle().ItemSpacing.x + UiWidgets::ButtonWidth(kRecentClipLabel);
            return UiWidgets::ButtonWidth("Save clip", UiWidgets::ButtonKind::Primary) + ImGui::GetStyle().ItemSpacing.x + UiWidgets::ButtonWidth("Cancel");
        }

        struct ClipStatus {
            UiWidgets::Tone tone = UiWidgets::Tone::Neutral;
            std::string text;
            bool pulse = false;
        };

        ClipStatus CurrentClipStatus(const ReplayRuntime::Snapshot& snapshot) {
            if (snapshot.clipSaving) return {UiWidgets::Tone::Accent, "Saving clip", true};
            if (snapshot.clipMarking) {
                const std::string start = ReplayUiTheme::DurationLabel(static_cast<int>(snapshot.clipStartSeconds));
                if (snapshot.playbackFrame < snapshot.clipStartFrame) return {UiWidgets::Tone::Accent, "Start at " + start, true};
                if (!snapshot.playbackTimingAvailable) return {UiWidgets::Tone::Accent, "Clip from " + start, true};
                return {UiWidgets::Tone::Accent, "Clip " + start + " to " + ReplayUiTheme::DurationLabel(static_cast<int>(snapshot.playbackSeconds)), true};
            }
            if (!snapshot.clipError.empty()) return {UiWidgets::Tone::Danger, snapshot.clipError};
            if (!snapshot.clipSavedFileName.empty()) return {UiWidgets::Tone::Success, "Saved " + ReplayLibrary::DisplayName(snapshot.clipSavedFileName) + " (" + ReplayUiTheme::DurationLabel(static_cast<int>(snapshot.clipSavedSeconds + 0.5f)) + ")"};
            return {};
        }

        // Tone dot and one line of text centred in a `width` x `height` slot,
        // so the status shares the row with the clip buttons. Text that does
        // not fit ends in "..." and shows in full as a tooltip.
        void RenderInlineClipStatus(const ReplayRuntime::Snapshot& snapshot, const float width, const float height, const bool alignRight) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(std::max(0.0f, width), height));
            const ClipStatus status = CurrentClipStatus(snapshot);
            constexpr float kDotRadius = 4.0f;
            constexpr float kTextIndent = kDotRadius * 2.0f + 8.0f;
            if (status.text.empty() || width <= kTextIndent) return;

            const ImVec2 textSize = ImGui::CalcTextSize(status.text.c_str());
            const float shownWidth = std::min(textSize.x, width - kTextIndent);
            const float startX = alignRight ? origin.x + width - kTextIndent - shownWidth : origin.x;
            const float centerY = origin.y + height * 0.5f;
            const float alpha = ImGui::GetStyle().Alpha;
            const float dotAlpha = status.pulse ? alpha * (0.4f + 0.6f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f))) : alpha;
            const ImU32 color = UiWidgets::ToneColor(status.tone);
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(startX + kDotRadius + 1.0f, centerY), kDotRadius, UiColor::ScaleAlpha(color, dotAlpha), 16);

            const ImVec2 textMinimum(startX + kTextIndent, centerY - textSize.y * 0.5f);
            const float textEnd = textMinimum.x + shownWidth;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(color));
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), textMinimum, ImVec2(textEnd, textMinimum.y + textSize.y), textEnd, status.text.c_str(), nullptr, &textSize);
            ImGui::PopStyleColor();
            if (shownWidth < textSize.x && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(status.text.c_str());
        }

        std::string PlaybackStateLabel(const ReplayRuntime::Snapshot& snapshot) {
            if (snapshot.seeking) return "Seeking " + std::to_string(static_cast<int>(snapshot.seekProgress * 100.0f)) + "%";
            if (snapshot.streamBuffering) return "Buffering";
            if (snapshot.paused) return "Paused";
            return snapshot.streaming ? "Watching live" : "Playing";
        }

        // State and replay name, with the way out at the right end.
        void RenderPlayerHeader(const ReplayRuntime::Snapshot& snapshot) {
            const float leaveWidth = UiWidgets::ButtonWidth("Return to lobby", UiWidgets::ButtonKind::Danger);
            const float rowY = ImGui::GetCursorPosY();
            const float textY = rowY + (ImGui::GetFrameHeight() - ImGui::GetTextLineHeight()) * 0.5f;

            ImGui::SetCursorPosY(textY);
            ReplayUiTheme::StatusDot(snapshot.stage, 5.0f);
            const std::string state = PlaybackStateLabel(snapshot);
            ImGui::PushFont(OverlayMenuTheme::StrongFont());
            ImGui::TextColored(ReplayUiTheme::StageColor(snapshot.stage), "%s", state.c_str());
            ImGui::PopFont();

            const std::string name = ReplayLibrary::DisplayName(snapshot.activeRecording);
            if (!name.empty()) {
                ImGui::SameLine(0.0f, ImGui::GetFontSize() * 0.6f);
                const ImVec2 position = ImGui::GetCursorScreenPos();
                const float nameEnd = position.x + ImGui::GetContentRegionAvail().x - leaveWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f;
                const ImVec2 size = ImGui::CalcTextSize(name.c_str());
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(OverlayMenuTheme::Palette::TextMuted));
                ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), position, ImVec2(nameEnd, position.y + size.y), nameEnd, name.c_str(), nullptr, &size);
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(std::max(0.0f, std::min(size.x, nameEnd - position.x)), size.y));
                if (size.x > nameEnd - position.x && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(name.c_str());
            }

            ImGui::SameLine();
            ImGui::SetCursorPos(ImVec2(ImGui::GetWindowContentRegionMax().x - leaveWidth, rowY));
            if (UiWidgets::Button("Return to lobby", ImVec2(leaveWidth, 0.0f), UiWidgets::ButtonKind::Danger)) ReplayRuntime::RequestStop();
        }

        constexpr float kSkipSeconds = 10.0f;

        void RenderSkipButton(const char* label, const char* tooltip, const float seconds) {
            if (UiWidgets::Button(label, ImVec2(UiWidgets::ButtonWidth(label), kTransportHeight))) ReplayRuntime::RequestSeekBy(seconds);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(tooltip);
        }

        // Skips, pause and speed on the left, clip status and actions on the right.
        void RenderTransportRow(const ReplayRuntime::Snapshot& snapshot) {
            const float rowY = ImGui::GetCursorPosY();
            if (!snapshot.streaming) {
                RenderSkipButton("-10 s", "Back 10 seconds", -kSkipSeconds);
                ImGui::SameLine();
            }
            RenderPauseButton(snapshot, ImVec2(kTransportHeight * 1.6f, kTransportHeight));
            ImGui::SameLine();
            if (!snapshot.streaming) {
                RenderSkipButton("+10 s", "Ahead 10 seconds", kSkipSeconds);
                ImGui::SameLine();
            }
            RenderSpeedSelector(snapshot, 0.0f, kTransportHeight);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Playback speed");
            if (snapshot.streaming) return;

            const float gap = ImGui::GetStyle().ItemSpacing.x;
            ImGui::SameLine();
            const float statusX = ImGui::GetCursorPosX() + gap;
            const float actionsX = std::max(statusX, ImGui::GetWindowContentRegionMax().x - ClipActionsWidth(snapshot));
            ImGui::SetCursorPos(ImVec2(statusX, rowY));
            RenderInlineClipStatus(snapshot, actionsX - gap - statusX, kTransportHeight, true);
            ImGui::SameLine();
            ImGui::SetCursorPos(ImVec2(actionsX, rowY));
            RenderClipActions(snapshot, kTransportHeight, 0.0f, true);
        }

        void RenderPlayerCard(const ReplayRuntime::Snapshot& snapshot) {
            UiWidgets::BeginCard("ReplayPlayerCard");
            RenderPlayerHeader(snapshot);
            if (snapshot.streaming && !snapshot.streamMessage.empty()) UiWidgets::Caption(snapshot.streamMessage.c_str());
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            RenderTimeline(snapshot);
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            RenderTransportRow(snapshot);
            UiWidgets::EndCard();
        }

        void RenderPlayers(const ReplayRuntime::Snapshot& snapshot) {
            UiWidgets::SectionHeader("Players", "Click a player to watch them.");
            RenderRoster(snapshot, std::max(5, snapshot.rosterRows), true);
        }

        void RenderSettings() {
            UiWidgets::BeginSection("Watching");
            bool changed = ReplayUiTheme::SwitchRow("Stay on player", ReplayProduct::state.keepAttached, "Keeps watching them after they respawn.");
            changed |= ReplayUiTheme::SwitchRow("Hide nametags", ReplayProduct::state.hideNametags, "Also hides health bars.");
            changed |= UiWidgets::SwitchRow("Status over the game", &ReplayProduct::state.showStatus);
            UiWidgets::EndSection();

            UiWidgets::BeginSection("Keys");
            UiWidgets::KeybindRow("Player menu", "ReplayQuickControls", ReplayProduct::state.quickControlsKey, "Opens the player picker over the game.");
            UiWidgets::KeybindRow("Clip", "ReplayClipKey", ReplayProduct::state.clipKey, "Press again to save the clip.");
            UiWidgets::KeybindRow("Last 30 seconds", "ReplayRecentClipKey", ReplayProduct::state.recentClipKey, "Saves them as a clip.");
            UiWidgets::EndSection();

            if (changed) SaveSettings();
        }

        UiWidgets::Tone SoundTone(const ReplayRuntime::SoundVerdict verdict) {
            using ReplayRuntime::SoundVerdict;
            switch (verdict) {
                case SoundVerdict::Checking:
                    return UiWidgets::Tone::Accent;
                case SoundVerdict::Unavailable:
                    return UiWidgets::Tone::Neutral;
                case SoundVerdict::Playing:
                    return UiWidgets::Tone::Success;
                case SoundVerdict::PoolFull:
                    return UiWidgets::Tone::Danger;
                default:
                    return UiWidgets::Tone::Warning;
            }
        }

        const char* SoundRemedy(const ReplayRuntime::SoundVerdict verdict) {
            if (verdict == ReplayRuntime::SoundVerdict::PoolFull) return "Restart the game.";
            if (verdict == ReplayRuntime::SoundVerdict::WindowsMuted) return "Check the volume mixer.";
            return nullptr;
        }

        constexpr double kReportCopiedSeconds = 2.0;
        double g_reportCopiedAt = -kReportCopiedSeconds;

        void RenderSound(const ReplayRuntime::Snapshot& snapshot) {
            UiWidgets::BeginSection("Sound");
            const auto verdict = snapshot.soundVerdict;
            UiWidgets::StatusLine(SoundTone(verdict), ReplaySoundCheck::Describe(verdict), SoundRemedy(verdict), verdict == ReplayRuntime::SoundVerdict::Checking);
            const bool copied = ImGui::GetTime() - g_reportCopiedAt < kReportCopiedSeconds;
            ImGui::BeginDisabled(snapshot.soundReport.empty());
            if (UiWidgets::ActionRow(copied ? "Report copied" : "Copy report", "Paste it to whoever is helping you.", UiWidgets::ButtonKind::Secondary)) {
                ImGui::SetClipboardText(snapshot.soundReport.c_str());
                g_reportCopiedAt = ImGui::GetTime();
            }
            ImGui::EndDisabled();
            UiWidgets::EndSection();
        }

        void RenderPlayersAndSettings(const ReplayRuntime::Snapshot& snapshot) {
            constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX;
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(kPageColumnGap * 0.5f, 0.0f));
            if (ImGui::BeginTable("ReplayPlaybackColumns", 2, flags)) {
                ImGui::TableSetupColumn("Players", ImGuiTableColumnFlags_WidthStretch, 0.56f);
                ImGui::TableSetupColumn("Settings", ImGuiTableColumnFlags_WidthStretch, 0.44f);
                ImGui::TableNextColumn();
                RenderPlayers(snapshot);
                ImGui::TableNextColumn();
                RenderSettings();
                RenderSound(snapshot);
                ImGui::EndTable();
            }
            ImGui::PopStyleVar();
        }

        void RenderQuickBody(const ReplayRuntime::Snapshot& snapshot, const int rows) {
            if (!snapshot.playbackControlsReady) return;

            RenderRoster(snapshot, rows, true);
            RenderTimeline(snapshot);
            // Pause and the clip button below it share one width.
            const float mainWidth = UiWidgets::ButtonWidth("End clip and save");
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            RenderPauseButton(snapshot, ImVec2(mainWidth, kQuickButtonHeight));
            ImGui::SameLine(0.0f, gap * 2.0f);
            RenderSpeedSelector(snapshot, -1.0f, kQuickButtonHeight);

            const float rowY = ImGui::GetCursorPosY();
            const float leaveWidth = UiWidgets::ButtonWidth("Return to lobby", UiWidgets::ButtonKind::Danger);
            const float leaveX = ImGui::GetWindowContentRegionMax().x - leaveWidth;
            if (!snapshot.streaming) {
                RenderClipActions(snapshot, kQuickButtonHeight, mainWidth, false);
                ImGui::SameLine();
                RenderInlineClipStatus(snapshot, leaveX - gap - ImGui::GetCursorPosX(), kQuickButtonHeight, false);
                ImGui::SameLine();
            }
            ImGui::SetCursorPos(ImVec2(leaveX, rowY));
            if (UiWidgets::Button("Return to lobby", ImVec2(leaveWidth, kQuickButtonHeight), UiWidgets::ButtonKind::Danger)) ReplayRuntime::RequestStop();
        }

        int QuickRosterRows(const ReplayRuntime::Snapshot& snapshot) {
            int rows = 0;
            for (const ReplayRuntime::SpectatorTarget& target : snapshot.targets) {
                rows = (std::max)(rows, target.row + 1);
            }
            return (std::max)(1, rows);
        }
    } // namespace

    void RenderPage(const ReplayRuntime::Snapshot& snapshot) {
        if (snapshot.streamStopping) {
            UiWidgets::StatusLine(UiWidgets::Tone::Accent, "Stopping stream", nullptr, true);
            return;
        }
        if (!snapshot.playbackControlsReady) {
            UiWidgets::StatusLine(UiWidgets::Tone::Accent, ReplayUiTheme::StageDetail(ReplayRuntime::Stage::PlaybackLoading, snapshot.loadPhase), nullptr, true);
            if (UiWidgets::Button("Return to lobby", ImVec2(-1.0f, 0.0f), UiWidgets::ButtonKind::Danger)) ReplayRuntime::RequestStop();
            return;
        }

        RenderPlayerCard(snapshot);
        RenderPlayersAndSettings(snapshot);
        ReplaySpectatorKeys::Render();
    }

    void RenderQuickControls(const ReplayRuntime::Snapshot& snapshot) {
        const int rows = QuickRosterRows(snapshot);

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.90f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(kQuickControlsWidth, 0.0f), ImVec2(kQuickControlsWidth, FLT_MAX));

        UiWidgets::PushHudStyle("WolperReplayQuickControls", 0.95f, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 5.0f));
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        if (ImGui::Begin("Replay player menu###WolperReplayQuickControls", nullptr, flags)) {
            ReplayUiTheme::StatusDot(snapshot.stage, 4.0f);
            ImGui::PushFont(OverlayMenuTheme::StrongFont());
            ImGui::TextColored(ReplayUiTheme::StageColor(snapshot.stage), "%s", ReplayUiTheme::StageLabel(snapshot.stage));
            ImGui::PopFont();
            if (!snapshot.playbackControlsReady) {
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(OverlayMenuTheme::Palette::TextMuted), "%s", ReplayUiTheme::StageDetail(snapshot.stage, snapshot.loadPhase));
            }

            RenderQuickBody(snapshot, rows);
        }
        ImGui::End();
        ImGui::PopStyleVar();
        UiWidgets::PopHudStyle();
    }
} // namespace ReplayPlaybackPanel
