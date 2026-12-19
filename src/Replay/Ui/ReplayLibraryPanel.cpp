#include "src/Replay/Ui/ReplayLibraryPanel.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Game/GameContext.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayCatalog.h"
#include "src/Replay/Runtime/ReplayFavorites.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Ui/ReplaySpectatePanel.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Settings/Settings.h"

namespace ReplayLibraryPanel {
    namespace {
        constexpr double kArmedDeleteTimeoutSeconds = 2.0;

        struct ArmedDelete {
            std::string fileName;
            double armedAt = 0.0;
        };

        struct ActiveRename {
            std::string fileName;
            char buffer[ReplayProduct::kRecordingNameLimit]{};
            bool focusRequested = false;
        };

        ArmedDelete g_armedDelete;
        ActiveRename g_rename;
        char g_search[64]{};
        bool g_liveView = false;

        constexpr float kRowGap = 4.0f;

        void ExpireArmedDelete(const double now) {
            if (!g_armedDelete.fileName.empty() && now - g_armedDelete.armedAt > kArmedDeleteTimeoutSeconds) {
                g_armedDelete.fileName.clear();
            }
        }

        bool StarButton(const bool favorite) {
            const float height = ImGui::GetFrameHeight();
            const float width = height * 0.72f;
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton("##star", ImVec2(width, height));
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            const ImVec2 center(origin.x + width * 0.5f, origin.y + height * 0.5f);
            const float outer = height * 0.25f;
            const float inner = outer * 0.45f;

            ImVec2 points[10];
            constexpr float kPi = 3.14159265f;
            for (int index = 0; index < 10; ++index) {
                const float angle = -kPi * 0.5f + static_cast<float>(index) * kPi / 5.0f;
                const float radius = (index % 2 == 0) ? outer : inner;
                points[index] = ImVec2(center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius);
            }

            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (favorite) {
                for (int index = 0; index < 10; ++index) {
                    draw->AddTriangleFilled(center, points[index], points[(index + 1) % 10], ImGui::GetColorU32(ReplayUiTheme::kStarColor));
                }
            } else {
                draw->AddPolyline(points, 10, ImGui::GetColorU32(hovered ? ReplayUiTheme::kStarColor : ReplayUiTheme::kStarIdleColor), ImDrawFlags_Closed, 1.15f);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(favorite ? "Remove star" : "Star replay");
            return pressed;
        }

        void RenderDeleteButton(const std::string& fileName, const double now) {
            const bool armed = g_armedDelete.fileName == fileName;
            if (UiWidgets::IconButton("##delete", UiWidgets::Icon::Delete, armed ? "Click again to confirm delete" : "Delete replay", armed ? UiWidgets::ButtonKind::Danger : UiWidgets::ButtonKind::Secondary)) {
                if (armed) {
                    ReplayRuntime::RequestDelete(fileName);
                    g_armedDelete.fileName.clear();
                    if (g_rename.fileName == fileName) g_rename.fileName.clear();
                } else {
                    g_armedDelete = {fileName, now};
                }
            }
        }

        void BeginRename(const ReplayLibrary::ReplayFile& replay) {
            g_rename.fileName = replay.fileName;
            g_rename.focusRequested = true;
            const std::size_t length = (std::min)(replay.displayName.size(), static_cast<std::size_t>(ReplayProduct::kRecordingNameLimit - 1));
            std::memcpy(g_rename.buffer, replay.displayName.data(), length);
            g_rename.buffer[length] = '\0';
        }

        void CommitRename() {
            if (!g_rename.fileName.empty() && g_rename.buffer[0] != '\0') {
                ReplayRuntime::RequestRename(g_rename.fileName, g_rename.buffer);
            }
            g_rename.fileName.clear();
        }

        void DrawTextCell(const char* label, const float width, const ImU32 color) {
            const float height = ImGui::GetFrameHeight();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 size((std::max)(1.0f, width), height);
            ImGui::Dummy(size);

            const float textY = origin.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
            draw->AddText(ImVec2(origin.x, textY), color, label);
            draw->PopClipRect();
        }

        std::string ReplayDurationLabel(const ReplayLibrary::ReplayFile& replay) {
            return replay.durationSeconds >= 0 ? ReplayUiTheme::DurationLabel(replay.durationSeconds) : "--:--";
        }

        void ReplayTooltip(const ReplayLibrary::ReplayFile& replay, const char* actionHint = nullptr) {
            const std::string duration = ReplayDurationLabel(replay);
            const std::string size = ReplayUiTheme::FileSizeLabel(replay.sizeBytes);
            UiWidgets::BeginTooltip();
            ImGui::TextUnformatted(replay.displayName.c_str());
            ImGui::TextDisabled("%s  %s  %s", replay.recordedAt.c_str(), duration.c_str(), size.c_str());
            if (actionHint) ImGui::TextDisabled("%s", actionHint);
            UiWidgets::EndTooltip();
        }

        bool ClickableReplayName(const ReplayLibrary::ReplayFile& replay, const float width, const bool playable) {
            const float height = ImGui::GetFrameHeight();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 size((std::max)(1.0f, width), height);
            if (!playable) ImGui::BeginDisabled();
            const bool pressed = ImGui::InvisibleButton("##ReplayName", size);
            const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            const bool actionableHover = playable && hovered;
            if (actionableHover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            // The name plays the replay: hovering it fills the cell and turns
            // the name to the accent, the way a list row reads as tappable.
            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (actionableHover) {
                draw->AddRectFilled(ImVec2(origin.x - 6.0f, origin.y), ImVec2(origin.x + size.x, origin.y + size.y), ImGui::GetColorU32(ImGuiCol_ButtonHovered), ImGui::GetStyle().FrameRounding);
            }

            const float textY = origin.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
            const ImU32 color = ImGui::GetColorU32(playable ? (actionableHover ? ImGuiCol_CheckMark : ImGuiCol_Text) : ImGuiCol_TextDisabled);
            draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
            draw->AddText(ImVec2(origin.x, textY), color, replay.displayName.c_str());
            draw->PopClipRect();

            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) {
                ReplayTooltip(replay, playable ? "Click to play" : "Return to the main menu to play this replay");
            }
            if (!playable) ImGui::EndDisabled();
            return playable && pressed;
        }

        void RenderRenameFields(const ReplayLibrary::ReplayFile& replay, const double now) {
            const float applyWidth = UiWidgets::ButtonWidth("Apply", UiWidgets::ButtonKind::Primary);
            const float deleteWidth = ImGui::GetFrameHeight();
            const float inputWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - applyWidth - deleteWidth - kRowGap * 2.0f);

            if (g_rename.focusRequested) {
                ImGui::SetKeyboardFocusHere();
                g_rename.focusRequested = false;
            }
            const bool submitted = UiWidgets::TextField("##ReplayRename", nullptr, g_rename.buffer, ReplayProduct::kRecordingNameLimit, ImGuiInputTextFlags_EnterReturnsTrue, inputWidth);
            const bool cancel = ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Characters a file name cannot hold are replaced.");

            ImGui::SameLine(0.0f, kRowGap);
            const bool applied = UiWidgets::Button("Apply", ImVec2(applyWidth, 0.0f), UiWidgets::ButtonKind::Primary);
            ImGui::SameLine(0.0f, kRowGap);
            RenderDeleteButton(replay.fileName, now);

            if (cancel) {
                g_rename.fileName.clear();
            } else if (submitted || applied) {
                CommitRename();
            }
        }

        bool RenderRow(const ReplayLibrary::ReplayFile& replay, const bool playable, const double now) {
            if (StarButton(replay.favorite)) {
                ReplayFavorites::Toggle(replay.fileName);
                SaveSettings();
                ReplayCatalog::Refresh();
            }
            ImGui::SameLine(0.0f, kRowGap);

            if (g_rename.fileName == replay.fileName) {
                RenderRenameFields(replay, now);
                return false;
            }

            const std::string duration = ReplayDurationLabel(replay);
            const float durationWidth = ImGui::CalcTextSize(duration.c_str()).x;
            const float editWidth = ImGui::GetFrameHeight();
            const float deleteWidth = ImGui::GetFrameHeight();
            const float nameWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - durationWidth - editWidth - deleteWidth - kRowGap * 3.0f);
            bool playbackRequested = false;
            if (ClickableReplayName(replay, nameWidth, playable)) {
                ReplayRuntime::RequestPlay(replay.fileName);
                playbackRequested = true;
            }

            ImGui::SameLine(0.0f, kRowGap);
            DrawTextCell(duration.c_str(), durationWidth, ImGui::GetColorU32(ImGuiCol_TextDisabled));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ReplayTooltip(replay);
            ImGui::SameLine(0.0f, kRowGap);
            if (UiWidgets::IconButton("##rename", UiWidgets::Icon::Edit, "Rename replay")) BeginRename(replay);
            ImGui::SameLine(0.0f, kRowGap);
            RenderDeleteButton(replay.fileName, now);
            return playbackRequested;
        }

        // Public live viewing stays available while the relay is loading or offline.
        void RenderToolbar(const ReplayCatalog::Catalog& catalog, const int liveCount) {
            UiWidgets::SearchField("##ReplaySearch", "Search by name", g_search, IM_ARRAYSIZE(g_search));
            if (!catalog.directory.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                UiWidgets::BeginTooltip();
                ImGui::TextDisabled("Replay folder");
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
                ImGui::TextUnformatted(catalog.directory.c_str());
                ImGui::PopTextWrapPos();
                UiWidgets::EndTooltip();
            }

            const std::string liveBadge = liveCount > 0 ? std::to_string(liveCount) : std::string{};
            const UiWidgets::Segment filters[] = {
                {"All"},
                {"Starred"},
                {"Live", liveBadge.empty() ? nullptr : liveBadge.c_str(), true, "Matches other players are streaming right now."},
            };
            int filter = g_liveView ? 2 : (ReplayProduct::state.favoritesOnly ? 1 : 0);
            if (UiWidgets::Segmented("##ReplayFilter", filters, IM_ARRAYSIZE(filters), &filter, 0.0f)) {
                g_liveView = filter == 2;
                if (!g_liveView) ReplayProduct::state.favoritesOnly = filter == 1;
            }
            if (g_liveView) return;

            constexpr const char* kRefreshLabel = "Refresh";
            constexpr const char* kOpenFolderLabel = "Open folder";
            ImGui::SameLine();
            const float buttonWidth = UiWidgets::ButtonWidth(kRefreshLabel) + ImGui::GetStyle().ItemSpacing.x + UiWidgets::ButtonWidth(kOpenFolderLabel);
            ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - buttonWidth));
            if (UiWidgets::Button(kOpenFolderLabel)) ReplayLibrary::OpenDirectory();
            ImGui::SameLine();
            if (catalog.loading) ImGui::BeginDisabled();
            if (UiWidgets::Button(kRefreshLabel)) ReplayCatalog::Refresh();
            if (catalog.loading) ImGui::EndDisabled();
        }
    } // namespace

    bool Render(const ReplayRuntime::Snapshot& snapshot, const float listHeight) {
        const int liveCount = ReplaySpectatePanel::LiveMatchCount();
        const std::shared_ptr<const ReplayCatalog::Catalog> catalog = ReplayCatalog::Current();

        UiWidgets::SectionHeader(g_liveView ? "Live matches" : "Your replays");
        RenderToolbar(*catalog, liveCount);
        if (g_liveView) {
            ReplaySpectatePanel::RenderLiveMatches(snapshot, g_search);
            return false;
        }

        if (catalog->files.empty()) {
            if (!catalog->loading) UiWidgets::Notice(UiWidgets::Tone::Neutral, "No replays yet", "Recorded matches show up here.");
            return false;
        }

        const double now = ImGui::GetTime();
        ExpireArmedDelete(now);

        if (!snapshot.canStartPlayback && snapshot.mode == ReplayRuntime::Mode::Idle && GameContext::isInGame.load(std::memory_order_acquire)) {
            UiWidgets::Caption("Return to the main menu to play a replay.");
        }

        int shown = 0;
        bool playbackRequested = false;
        UiWidgets::BeginCard("ReplayCatalog", ImVec2(0.0f, listHeight > 0.0f ? listHeight : (std::max)(1.0f, ImGui::GetContentRegionAvail().y)));
        if (catalog->loading) ImGui::BeginDisabled();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(kRowGap, kRowGap));
        for (std::size_t index = 0; index < catalog->files.size(); ++index) {
            const ReplayLibrary::ReplayFile& replay = catalog->files[index];
            if (ReplayProduct::state.favoritesOnly && !replay.favorite) continue;
            if (!ReplayUiTheme::MatchesSearch(replay.displayName, g_search)) continue;

            ImGui::PushID(static_cast<int>(index));
            playbackRequested = RenderRow(replay, snapshot.canStartPlayback, now) || playbackRequested;
            ImGui::PopID();
            ++shown;
        }
        if (shown == 0) {
            UiWidgets::Caption("No replay matches the current filter.");
        }
        ImGui::PopStyleVar();
        if (catalog->loading) ImGui::EndDisabled();
        UiWidgets::EndCard();
        return playbackRequested;
    }
} // namespace ReplayLibraryPanel
