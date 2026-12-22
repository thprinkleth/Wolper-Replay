#include "src/Replay/Ui/ReplayPlaybackPanel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplaySoundCheck.h"
#include "src/Replay/Ui/ReplayRecorderPanel.h"
#include "src/Replay/Ui/ReplaySpectatorKeys.h"
#include "src/Replay/Ui/ReplayTitle.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/State/StreamerMode.h"

namespace ReplayPlaybackPanel {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        namespace Theme = ReplayUiTheme;
        using UiWidgets::Tone;

        constexpr float kSeekBarHeight = 18.0f;
        constexpr float kSeekTrackHeight = 6.0f;
        constexpr float kSeekKnobRadius = 6.0f;
        constexpr float kSkipSeconds = 10.0f;
        constexpr int kTeams = 2;

        void Space(const float lines) {
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::round(ImGui::GetFontSize() * lines));
        }

        // ---- Header ----------------------------------------------------

        std::string StateLabel(const ReplayRuntime::Snapshot& snapshot) {
            if (!snapshot.playbackControlsReady) return Theme::StageLabel(ReplayRuntime::Stage::PlaybackLoading);
            if (snapshot.seeking) return "Seeking " + std::to_string(static_cast<int>(snapshot.seekProgress * 100.0f)) + "%";
            if (snapshot.streamBuffering) return "Buffering";
            if (snapshot.paused) return "Paused";
            return snapshot.streaming ? "Watching live" : "Playing";
        }

        // The state and what plays, with the way out at the right end.
        void RenderHeader(const ReplayRuntime::Snapshot& snapshot) {
            const float fontSize = ImGui::GetFontSize();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float right = origin.x + ImGui::GetContentRegionAvail().x;
            const float leaveX = right - UiWidgets::ButtonWidth("Return to lobby");
            const float textY = origin.y + std::floor((ImGui::GetFrameHeight() - fontSize) * 0.5f);
            const std::string state = StateLabel(snapshot);
            const std::string name = ReplayTitle::Of(snapshot.activeRecording).Line();
            const Theme::TextStyle strong{Palette::Text, true};

            Theme::Dot(ImVec2(origin.x + std::round(fontSize * 0.42f), textY + std::round(fontSize * 0.55f)), Theme::StageTone(snapshot.stage), !snapshot.playbackControlsReady || snapshot.seeking || snapshot.streamBuffering);
            const float stateX = origin.x + Theme::DotIndent();
            Theme::TextLine(ImVec2(stateX, textY), leaveX - fontSize, state.c_str(), strong);
            const float nameX = stateX + Theme::TextWidth(state.c_str(), strong) + std::round(fontSize * 0.7f);
            Theme::TextLine(ImVec2(nameX, textY), leaveX - fontSize, name.c_str(), {Palette::TextMuted});
            ImGui::Dummy(ImVec2((std::max)(1.0f, leaveX - fontSize - origin.x), ImGui::GetFrameHeight()));
            if (!snapshot.activeRecording.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(snapshot.activeRecording.c_str());

            ImGui::SetCursorScreenPos(ImVec2(leaveX, origin.y));
            if (UiWidgets::Button("Return to lobby")) ReplayRuntime::RequestStop();
        }

        // ---- Timeline --------------------------------------------------

        std::string TimeLabel(const ReplayRuntime::Snapshot& snapshot, const float seconds, const int frame) {
            if (snapshot.playbackTimingAvailable) return Theme::DurationLabel(static_cast<int>(std::max(0.0f, seconds)));
            return "Frame " + std::to_string(frame);
        }

        // The seek bar's rail on screen.
        struct Rail {
            float left = 0.0f;
            float width = 1.0f;
            float centerY = 0.0f;
            float progress = 0.0f;
        };

        // Position on the rail: by time when the replay's timing is known, else by frame.
        float RailX(const ReplayRuntime::Snapshot& snapshot, const Rail& rail, const int frame, const float seconds) {
            const bool timed = snapshot.playbackTimingAvailable && snapshot.playbackDurationSeconds > 0.0f;
            const float fraction = timed ? seconds / snapshot.playbackDurationSeconds : static_cast<float>(frame) / static_cast<float>(std::max(1, snapshot.playbackTotalFrames));
            return rail.left + std::clamp(fraction, 0.0f, 1.0f) * rail.width;
        }

        void DrawTrack(const Rail& rail, const float from, const float to, const ImU32 color, const float rounding = 0.0f) {
            constexpr float half = kSeekTrackHeight * 0.5f;
            if (to > from) ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(from, rail.centerY - half), ImVec2(to, rail.centerY + half), color, rounding);
        }

        void DrawMark(const Rail& rail, const float x, const ImU32 color) {
            constexpr float half = kSeekBarHeight * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x - 1.0f, rail.centerY - half), ImVec2(x + 1.0f, rail.centerY + half), color);
        }

        void DrawSeekBar(const ReplayRuntime::Snapshot& snapshot, const Rail& rail) {
            constexpr float rounding = kSeekTrackHeight * 0.5f;
            DrawTrack(rail, rail.left, rail.left + rail.width, Theme::Faded(Palette::Raised), rounding);
            DrawTrack(rail, rail.left, rail.progress, Theme::Faded(Palette::Accent), rounding);
            if (snapshot.clipMarking && snapshot.playbackTotalFrames > 0) {
                const ImU32 color = Theme::Faded(Palette::Danger);
                const float start = RailX(snapshot, rail, snapshot.clipStartFrame, snapshot.clipStartSeconds);
                DrawTrack(rail, start, rail.progress, color);
                DrawMark(rail, start, color);
            }
            // The part a seek still has to play, up to its target.
            if (snapshot.seeking) {
                const float target = RailX(snapshot, rail, snapshot.seekTargetFrame, snapshot.seekTargetSeconds);
                DrawTrack(rail, rail.progress, target, Theme::Faded(Palette::Accent, 0.4f));
                DrawMark(rail, target, Theme::Faded(Palette::Accent));
            }
        }

        void RenderSeekBar(const ReplayRuntime::Snapshot& snapshot, const float width) {
            ImGui::InvisibleButton("##ReplaySeekBar", ImVec2(std::max(1.0f, width), kSeekBarHeight));
            const ImVec2 minimum = ImGui::GetItemRectMin();
            const ImVec2 maximum = ImGui::GetItemRectMax();
            Rail rail;
            rail.left = minimum.x + kSeekKnobRadius;
            rail.width = std::max(1.0f, maximum.x - minimum.x - kSeekKnobRadius * 2.0f);
            rail.centerY = (minimum.y + maximum.y) * 0.5f;
            rail.progress = rail.left + std::clamp(snapshot.playbackPercent, 0.0f, 1.0f) * rail.width;
            DrawSeekBar(snapshot, rail);

            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (snapshot.streaming) {
                    UiWidgets::Tooltip("A live stream plays in order, so it can't jump to another moment.");
                } else if (snapshot.playbackControlsReady && snapshot.playbackTotalFrames > 0) {
                    const float fraction = std::clamp((ImGui::GetIO().MousePos.x - rail.left) / rail.width, 0.0f, 1.0f);
                    DrawMark(rail, rail.left + fraction * rail.width, Theme::Faded(Palette::TextMuted));
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    const std::string label = "Jump to " + TimeLabel(snapshot, fraction * snapshot.playbackDurationSeconds, static_cast<int>(fraction * static_cast<float>(snapshot.playbackTotalFrames)));
                    UiWidgets::Tooltip(label.c_str());
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ReplayRuntime::RequestSeek(fraction);
                }
            }
            if (snapshot.playbackTotalFrames > 0) ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(rail.progress, rail.centerY), kSeekKnobRadius, Theme::Faded(Palette::Text), 20);
        }

        // Elapsed time, seek bar, total time. The bar keeps its place while
        // the clock runs, since the time has the room the total takes.
        void RenderTimeline(const ReplayRuntime::Snapshot& snapshot) {
            const std::string elapsed = snapshot.streaming ? "Live" : TimeLabel(snapshot, snapshot.playbackSeconds, snapshot.playbackFrame);
            const std::string total = snapshot.streaming ? "" : TimeLabel(snapshot, snapshot.playbackDurationSeconds, snapshot.playbackTotalFrames);
            const float gap = std::round(ImGui::GetFontSize() * 0.6f);
            const float elapsedWidth = std::max(Theme::TextWidth(total.c_str()), Theme::TextWidth(elapsed.c_str()));
            const float totalWidth = Theme::TextWidth(total.c_str());
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float right = origin.x + ImGui::GetContentRegionAvail().x;
            const float textY = origin.y + std::floor((kSeekBarHeight - ImGui::GetFontSize()) * 0.5f);
            const float barX = origin.x + elapsedWidth + gap;
            const float barRight = total.empty() ? right : right - totalWidth - gap;

            Theme::TextLine(ImVec2(origin.x, textY), barX, elapsed.c_str());
            if (!total.empty()) Theme::TextLine(ImVec2(right - totalWidth, textY), right + 1.0f, total.c_str(), {Palette::TextMuted});
            ImGui::SetCursorScreenPos(ImVec2(barX, origin.y));
            RenderSeekBar(snapshot, barRight - barX);
        }

        // ---- Controls --------------------------------------------------

        struct SpeedOption {
            const char* label;
            float speed;
        };

        constexpr SpeedOption kSpeeds[] = {{"0.25x", 0.25f}, {"0.5x", 0.5f}, {"1x", 1.0f}, {"2x", 2.0f}, {"4x", 4.0f}, {"8x", 8.0f}};

        void RenderPauseButton(const ReplayRuntime::Snapshot& snapshot, const float width) {
            if (UiWidgets::Button("##ReplayPauseResume", ImVec2(width, 0.0f))) ReplayRuntime::RequestPauseToggle();
            const ImVec2 minimum = ImGui::GetItemRectMin();
            const ImVec2 maximum = ImGui::GetItemRectMax();
            const ImVec2 center((minimum.x + maximum.x) * 0.5f, (minimum.y + maximum.y) * 0.5f + (ImGui::IsItemActive() ? 1.0f : 0.0f));
            const float radius = std::round((maximum.y - minimum.y) * 0.22f);
            const ImU32 color = Theme::Faded(Palette::Text);
            if (snapshot.paused) {
                Theme::PlayGlyph(center, radius * 2.0f, color);
            } else {
                ImDrawList* const draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(ImVec2(center.x - radius, center.y - radius), ImVec2(center.x - radius * 0.3f, center.y + radius), color);
                draw->AddRectFilled(ImVec2(center.x + radius * 0.3f, center.y - radius), ImVec2(center.x + radius, center.y + radius), color);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(snapshot.paused ? "Resume" : "Pause");
        }

        void RenderSkipButton(const char* label, const char* tooltip, const float seconds) {
            if (UiWidgets::Button(label)) ReplayRuntime::RequestSeekBy(seconds);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(tooltip);
        }

        float SpeedsWidth() {
            UiWidgets::Segment segments[std::size(kSpeeds)];
            for (std::size_t index = 0; index < std::size(kSpeeds); ++index)
                segments[index].label = kSpeeds[index].label;
            return UiWidgets::SegmentedWidth(segments, static_cast<int>(std::size(segments)));
        }

        void RenderSpeeds(const ReplayRuntime::Snapshot& snapshot, const float width) {
            const char* labels[std::size(kSpeeds)];
            int current = -1;
            for (std::size_t index = 0; index < std::size(kSpeeds); ++index) {
                labels[index] = kSpeeds[index].label;
                if (std::abs(snapshot.playbackSpeed - kSpeeds[index].speed) < 0.01f) current = static_cast<int>(index);
            }
            if (UiWidgets::Segmented("##ReplaySpeed", labels, static_cast<int>(std::size(kSpeeds)), &current, width)) ReplayRuntime::RequestPlaybackSpeed(kSpeeds[static_cast<std::size_t>(current)].speed);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Playback speed");
        }

        float PauseWidth() {
            return std::round(ImGui::GetFrameHeight() * 1.9f);
        }

        float TransportWidth(const ReplayRuntime::Snapshot& snapshot) {
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float skips = snapshot.streaming ? 0.0f : UiWidgets::ButtonWidth("-10 s") + UiWidgets::ButtonWidth("+10 s") + gap * 2.0f;
            return skips + PauseWidth() + gap * 2.0f + SpeedsWidth();
        }

        // Back, pause, ahead and the speed, with whose natural width a
        // `speedsWidth` of zero goes.
        void RenderTransport(const ReplayRuntime::Snapshot& snapshot, const float speedsWidth) {
            if (!snapshot.streaming) {
                RenderSkipButton("-10 s", "Back 10 seconds", -kSkipSeconds);
                ImGui::SameLine();
            }
            RenderPauseButton(snapshot, PauseWidth());
            if (!snapshot.streaming) {
                ImGui::SameLine();
                RenderSkipButton("+10 s", "Ahead 10 seconds", kSkipSeconds);
            }
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
            RenderSpeeds(snapshot, speedsWidth);
        }

        // ---- Clips -----------------------------------------------------

        constexpr const char* kRecentClipLabel = "Save last 30 s";

        float ClipButtonsWidth() {
            // Both pairs of buttons have the same places.
            return UiWidgets::ButtonWidth("Start clip") + ImGui::GetStyle().ItemSpacing.x + UiWidgets::ButtonWidth(kRecentClipLabel);
        }

        void RenderClipButtons(const ReplayRuntime::Snapshot& snapshot) {
            const float mainWidth = UiWidgets::ButtonWidth("Start clip");
            const float sideWidth = UiWidgets::ButtonWidth(kRecentClipLabel);
            constexpr ImGuiHoveredFlags hover = ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled;
            ImGui::BeginDisabled(!snapshot.canClip || snapshot.clipSaving);
            if (!snapshot.clipMarking) {
                if (UiWidgets::Button("Start clip", ImVec2(mainWidth, 0.0f))) ReplayRuntime::RequestClipMark();
                if (ImGui::IsItemHovered(hover)) UiWidgets::Tooltip("Saved to your replays once you end it.");
                ImGui::SameLine();
                ImGui::BeginDisabled(!snapshot.clipCanSaveRecent);
                if (UiWidgets::Button(kRecentClipLabel, ImVec2(sideWidth, 0.0f))) ReplayRuntime::RequestClipRecent();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(hover)) UiWidgets::Tooltip("Saves the 30 seconds before this moment as a clip.");
            } else {
                ImGui::BeginDisabled(!snapshot.clipCanEnd);
                if (UiWidgets::Button("Save clip", ImVec2(mainWidth, 0.0f), UiWidgets::ButtonKind::Primary)) ReplayRuntime::RequestClipMark();
                ImGui::EndDisabled();
                if (!snapshot.clipCanEnd && ImGui::IsItemHovered(hover)) UiWidgets::Tooltip("A clip needs at least a second.");
                ImGui::SameLine();
                if (UiWidgets::Button("Cancel", ImVec2(sideWidth, 0.0f))) ReplayRuntime::RequestClipCancel();
            }
            ImGui::EndDisabled();
        }

        struct LineStatus {
            Tone tone = Tone::Neutral;
            std::string text;
            bool pulse = false;
        };

        LineStatus ClipStatus(const ReplayRuntime::Snapshot& snapshot) {
            if (snapshot.clipSaving) return {Tone::Accent, "Saving the clip", true};
            if (snapshot.clipMarking) {
                const std::string start = Theme::DurationLabel(static_cast<int>(snapshot.clipStartSeconds));
                if (snapshot.playbackFrame < snapshot.clipStartFrame) return {Tone::Danger, "Clip starts at " + start, true};
                if (!snapshot.playbackTimingAvailable) return {Tone::Danger, "Clip from " + start, true};
                return {Tone::Danger, "Clip from " + start + " to " + Theme::DurationLabel(static_cast<int>(snapshot.playbackSeconds)), true};
            }
            if (!snapshot.clipError.empty()) return {Tone::Danger, snapshot.clipError};
            if (!snapshot.clipSavedFileName.empty()) return {Tone::Success, "Saved to your replays, " + Theme::DurationLabel(static_cast<int>(snapshot.clipSavedSeconds + 0.5f))};
            return {};
        }

        // One line with a dot, at the left or the right end of `width`. The
        // whole text shows on hover where it is cut.
        void RenderLineStatus(const LineStatus& status, const float width, const bool atRight, const char* tooltip = nullptr) {
            const float height = ImGui::GetFrameHeight();
            const float fontSize = ImGui::GetFontSize();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2((std::max)(1.0f, width), height));
            if (status.text.empty() || width < fontSize * 3.0f) return;
            const float shown = (std::min)(width, Theme::DotIndent() + std::ceil(Theme::TextWidth(status.text.c_str())) + 1.0f);
            const float left = std::floor(atRight ? origin.x + width - shown : origin.x);
            const float textY = origin.y + std::floor((height - fontSize) * 0.5f);
            Theme::Dot(ImVec2(left + std::round(fontSize * 0.42f), textY + std::round(fontSize * 0.55f)), status.tone, status.pulse);
            const bool cut = Theme::TextLine(ImVec2(left + Theme::DotIndent(), textY), left + shown, status.text.c_str());
            if ((cut || tooltip) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(cut || !tooltip ? status.text.c_str() : tooltip);
        }

        void RenderClipStatus(const ReplayRuntime::Snapshot& snapshot, const float width, const bool atRight) {
            const bool saved = !snapshot.clipSaving && !snapshot.clipMarking && snapshot.clipError.empty() && !snapshot.clipSavedFileName.empty();
            RenderLineStatus(ClipStatus(snapshot), width, atRight, saved ? snapshot.clipSavedFileName.c_str() : nullptr);
        }

        // Playing on the left and clips on the right of one line, or under
        // each other where the page is narrow.
        void RenderControls(const ReplayRuntime::Snapshot& snapshot) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            const float gap = std::round(ImGui::GetFontSize() * 1.4f);
            const float transport = TransportWidth(snapshot);
            RenderTransport(snapshot, 0.0f);
            if (snapshot.streaming) {
                if (snapshot.streamMessage.empty()) return;
                ImGui::SetCursorScreenPos(ImVec2(origin.x + transport + gap, origin.y));
                RenderLineStatus({Tone::Neutral, snapshot.streamMessage}, width - transport - gap, true);
                return;
            }

            const float buttons = ClipButtonsWidth();
            const float statusRoom = width - transport - buttons - gap * 2.0f;
            if (statusRoom < ImGui::GetFontSize() * 13.0f) {
                RenderClipButtons(snapshot);
                ImGui::SameLine(0.0f, gap);
                RenderClipStatus(snapshot, width - buttons - gap, false);
                return;
            }
            ImGui::SetCursorScreenPos(ImVec2(origin.x + transport + gap, origin.y));
            RenderClipStatus(snapshot, statusRoom, true);
            ImGui::SetCursorScreenPos(ImVec2(origin.x + width - buttons, origin.y));
            RenderClipButtons(snapshot);
        }

        // ---- Players ---------------------------------------------------

        struct SeatStyle {
            float height = 0.0f;
            float portrait = 0.0f;
            // Names the champion under the player.
            bool detailed = false;
        };

        SeatStyle PageSeats() {
            return {Theme::RowHeight(), Theme::RowPortraitSize(), true};
        }

        SeatStyle MenuSeats() {
            const float fontSize = ImGui::GetFontSize();
            return {std::round(fontSize * 1.9f), std::round(fontSize * 1.4f), false};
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

        std::string TeamLabel(const ReplayRuntime::Snapshot& snapshot, const int column) {
            for (const ReplayRuntime::SpectatorTarget& target : snapshot.targets) {
                if (target.column == column && target.teamId >= 0) return "Team " + std::to_string(target.teamId);
            }
            return column == 0 ? "Team A" : "Team B";
        }

        // Portrait, player and champion, and what stands out about them. A
        // click watches the player.
        void RenderSeat(const ReplayRuntime::Snapshot& snapshot, const int column, const int place, const SeatStyle& style) {
            int index = -1;
            const ReplayRuntime::SpectatorTarget* target = FindSeat(snapshot, column, place, index);
            const float fontSize = ImGui::GetFontSize();
            const float width = ImGui::GetContentRegionAvail().x;
            const bool present = target && target->present;
            const bool watched = present && snapshot.activeTarget == index;

            ImGui::PushID(place);
            const Theme::Row row = Theme::BeginRow("##seat", ImVec2(width, style.height), {.clickable = width, .enabled = present, .first = place == 0, .chosen = watched});
            const float textX = row.position.x + style.portrait + std::round(fontSize * 0.7f);
            const float middle = row.position.y + std::floor((style.height - fontSize) * 0.5f);
            if (target) {
                const float opacity = !target->present ? 0.4f : (target->alive ? 1.0f : 0.6f);
                const ImVec2 corner(row.position.x, row.position.y + std::floor((style.height - style.portrait) * 0.5f));
                if (!Theme::Portrait(corner, style.portrait, target->champion, opacity)) ImGui::GetWindowDrawList()->AddRectFilled(corner, ImVec2(corner.x + style.portrait, corner.y + style.portrait), Theme::Faded(Palette::Fill, opacity), std::round(style.portrait * 0.16f));

                const char* state = !target->present ? "Not in world" : (!target->alive ? "Dead" : (watched ? "Watching" : ""));
                const float stateWidth = Theme::TextWidth(state);
                const float right = row.position.x + width;
                Theme::TextLine(ImVec2(right - stateWidth, middle), right + 1.0f, state, {watched && target->alive ? Theme::TeamColor(column) : Palette::TextMuted});

                const std::string name = target->name.empty() ? "Player" : StreamerMode::PlayerName(target->name);
                const float textRight = right - stateWidth - fontSize;
                const ImU32 nameColor = present && target->alive ? Palette::Text : Palette::TextMuted;
                const bool twoLines = style.detailed && !target->champion.empty();
                const float nameY = twoLines ? row.position.y + std::floor((style.height - Theme::StateHeight()) * 0.5f) : middle;
                const bool cut = Theme::TextLine(ImVec2(textX, nameY), textRight, name.c_str(), {nameColor, style.detailed});
                if (twoLines) Theme::TextLine(ImVec2(textX, nameY + fontSize + 3.0f), textRight, target->champion.c_str(), {Palette::TextMuted, false, true});
                if ((cut || !twoLines) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) UiWidgets::Tooltip((target->champion.empty() ? name : name + "\n" + target->champion).c_str());
                if (row.pressed) ReplayRuntime::RequestSpectateTarget(index);
            } else {
                Theme::TextLine(ImVec2(textX, middle), row.position.x + width, "Empty seat", {Palette::TextFaint});
            }
            Theme::EndRow(row);
            ImGui::PopID();
        }

        void RenderRoster(const ReplayRuntime::Snapshot& snapshot, const int rows, const SeatStyle& style) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            const float gap = std::round(ImGui::GetFontSize() * 1.4f);
            const float teamWidth = std::floor((width - gap) / kTeams);
            const float headingHeight = Theme::SmallSize() + std::round(ImGui::GetFontSize() * 0.4f);
            const float height = headingHeight + style.height * static_cast<float>(rows);
            if (snapshot.targets.empty()) {
                UiWidgets::EmptyState("No players yet", "They show up here once the replay has them.", nullptr, ImVec2(width, height));
                return;
            }

            for (int column = 0; column < kTeams; ++column) {
                ImGui::PushID(column);
                UiWidgets::BeginRegion(ImVec2(origin.x + (teamWidth + gap) * static_cast<float>(column), origin.y), teamWidth);
                const ImVec2 heading = ImGui::GetCursorScreenPos();
                Theme::TextLine(heading, heading.x + teamWidth, TeamLabel(snapshot, column).c_str(), {Theme::TeamColor(column), true, true});
                ImGui::SetCursorScreenPos(ImVec2(heading.x, heading.y + headingHeight));
                for (int row = 0; row < rows; ++row)
                    RenderSeat(snapshot, column, row, style);
                UiWidgets::EndRegion();
                ImGui::PopID();
            }
            ImGui::Dummy(ImVec2(width, height));
        }

        // ---- Sound -----------------------------------------------------

        Tone SoundTone(const ReplayRuntime::SoundVerdict verdict) {
            using ReplayRuntime::SoundVerdict;
            switch (verdict) {
                case SoundVerdict::Checking:
                    return Tone::Accent;
                case SoundVerdict::Unavailable:
                    return Tone::Neutral;
                case SoundVerdict::Playing:
                    return Tone::Success;
                case SoundVerdict::PoolFull:
                    return Tone::Danger;
                default:
                    return Tone::Warning;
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
            const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
            const auto verdict = snapshot.soundVerdict;
            UiWidgets::BeginRings("Sound");
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);

            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float buttonWidth = UiWidgets::ButtonWidth("Report copied");
            const float buttonX = origin.x + ImGui::GetContentRegionAvail().x - buttonWidth;
            const float textY = origin.y + std::floor((ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f);
            UiWidgets::BeginRegion(ImVec2(origin.x, textY), std::max(1.0f, buttonX - spacing.x - origin.x));
            Theme::Status(SoundTone(verdict), ReplaySoundCheck::Describe(verdict), SoundRemedy(verdict), verdict == ReplayRuntime::SoundVerdict::Checking);
            const float bottom = UiWidgets::EndRegion();

            ImGui::SetCursorScreenPos(ImVec2(buttonX, origin.y));
            const bool copied = ImGui::GetTime() - g_reportCopiedAt < kReportCopiedSeconds;
            ImGui::BeginDisabled(snapshot.soundReport.empty());
            if (UiWidgets::Button(copied ? "Report copied###CopyReport" : "Copy report###CopyReport", ImVec2(buttonWidth, 0.0f))) {
                ImGui::SetClipboardText(snapshot.soundReport.c_str());
                g_reportCopiedAt = ImGui::GetTime();
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Paste it to whoever is helping you.");
            ImGui::SetCursorScreenPos(ImVec2(origin.x, std::max(bottom, origin.y + ImGui::GetFrameHeight())));
            ImGui::PopStyleVar();
            UiWidgets::EndRings();
        }

        // ---- The page --------------------------------------------------

        void RenderPlayer(const ReplayRuntime::Snapshot& snapshot) {
            RenderHeader(snapshot);
            Space(0.5f);
            RenderTimeline(snapshot);
            Space(0.5f);
            RenderControls(snapshot);
            Space(1.0f);
            RenderRoster(snapshot, std::max(5, snapshot.rosterRows), PageSeats());
        }

        void RenderSettings(const ReplayRuntime::Snapshot& snapshot) {
            ReplayRecorderPanel::RenderWatching();
            UiWidgets::BeginRings("Keys");
            ReplaySpectatorKeys::RenderPlayerKeys();
            UiWidgets::EndRings();
            RenderSound(snapshot);
        }

        int MenuRows(const ReplayRuntime::Snapshot& snapshot) {
            int rows = 1;
            for (const ReplayRuntime::SpectatorTarget& target : snapshot.targets)
                rows = std::max(rows, target.row + 1);
            return rows;
        }
    } // namespace

    void RenderPage(const ReplayRuntime::Snapshot& snapshot) {
        if (snapshot.streamStopping) {
            UiWidgets::EmptyState("Stopping the stream", "Waiting for the download to end.");
            return;
        }
        if (!snapshot.playbackControlsReady && !UiWidgets::ReadingForSearch()) {
            const std::string name = ReplayTitle::Of(snapshot.activeRecording).Line();
            if (UiWidgets::EmptyState(name.empty() ? "Loading the replay" : ("Loading " + name).c_str(), Theme::LoadDetail(snapshot.loadPhase), "Return to lobby")) ReplayRuntime::RequestStop();
            return;
        }

        const UiWidgets::Grid grid = UiWidgets::PageGrid();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const bool beside = grid.columns > 2;
        UiWidgets::BeginRegion(origin, beside ? grid.Span(grid.columns - 1) : width);
        RenderPlayer(snapshot);
        float bottom = UiWidgets::EndRegion();
        if (beside) {
            UiWidgets::BeginRegion(ImVec2(origin.x + grid.Span(grid.columns - 1) + grid.gap, origin.y), grid.column);
            RenderSettings(snapshot);
            bottom = std::max(bottom, UiWidgets::EndRegion());
        }

        ImGui::SetCursorScreenPos(ImVec2(origin.x, bottom + grid.gap));
        UiWidgets::BeginGroups();
        if (!beside) RenderSettings(snapshot);
        ReplaySpectatorKeys::RenderCameraKeys();
        UiWidgets::EndGroups();
    }

    void RenderQuickControls(const ReplayRuntime::Snapshot& snapshot) {
        const float width = std::round(ImGui::GetFontSize() * 38.0f);
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.90f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));

        UiWidgets::PushHudStyle("WolperReplayQuickControls", 0.95f, ImVec2(16.0f, 14.0f));
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        if (ImGui::Begin("Replay player menu###WolperReplayQuickControls", nullptr, flags)) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            UiWidgets::BeginRegion(origin, width);
            RenderHeader(snapshot);
            if (snapshot.playbackControlsReady) {
                Space(0.4f);
                RenderRoster(snapshot, MenuRows(snapshot), MenuSeats());
                Space(0.4f);
                RenderTimeline(snapshot);
                Space(0.2f);
                RenderTransport(snapshot, width - (TransportWidth(snapshot) - SpeedsWidth()));
                if (!snapshot.streaming) {
                    RenderClipButtons(snapshot);
                    const float gap = std::round(ImGui::GetFontSize() * 0.7f);
                    ImGui::SameLine(0.0f, gap);
                    RenderClipStatus(snapshot, width - ClipButtonsWidth() - gap, false);
                }
            } else {
                const ImVec2 line = ImGui::GetCursorScreenPos();
                Theme::TextLine(ImVec2(line.x + Theme::DotIndent(), line.y), origin.x + width, Theme::LoadDetail(snapshot.loadPhase), {Palette::TextMuted, false, true});
                Space(1.2f);
            }
            const float bottom = UiWidgets::EndRegion();
            ImGui::Dummy(ImVec2(width, bottom - origin.y));
        }
        ImGui::End();
        UiWidgets::PopHudStyle();
    }
} // namespace ReplayPlaybackPanel
