#include "src/Replay/Ui/ReplayLibraryPanel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <windows.h>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiFeedback.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayCatalog.h"
#include "src/Replay/Runtime/ReplayFavorites.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Ui/ReplaySpectatePanel.h"
#include "src/Replay/Ui/ReplayTitle.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Settings/Settings.h"

namespace ReplayLibraryPanel {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        namespace Theme = ReplayUiTheme;

        constexpr float kDeleteHoldSeconds = 0.6f;
        constexpr int kRowActions = 3;

        // The catalog as rows read it, worked out once per catalog and day.
        struct ShownFile {
            ReplayTitle title;
            // Under the heading: a generated name's map, and a clip's part.
            std::string detail;
            std::string subject;
            std::string date;
            std::string length;
            std::string size;
        };

        struct ShownCatalog {
            std::shared_ptr<const ReplayCatalog::Catalog> source;
            WORD day = 0;
            std::vector<ShownFile> files;
            int starred = 0;
        };

        struct ActiveRename {
            std::string fileName;
            // What the field started with; saving it unchanged renames nothing.
            std::string original;
            char buffer[ReplayProduct::kRecordingNameLimit]{};
            bool focusRequested = false;
        };

        ShownCatalog g_shown;
        std::vector<std::size_t> g_matching;
        ActiveRename g_rename;
        char g_search[64]{};
        bool g_liveView = false;

        SYSTEMTIME LocalNow() {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            return now;
        }

        SYSTEMTIME DayBefore(const SYSTEMTIME& day) {
            FILETIME ticks{};
            SystemTimeToFileTime(&day, &ticks);
            ULARGE_INTEGER value{{ticks.dwLowDateTime, ticks.dwHighDateTime}};
            value.QuadPart -= 24ull * 60ull * 60ull * 10'000'000ull;
            ticks = {value.LowPart, value.HighPart};
            SYSTEMTIME before{};
            FileTimeToSystemTime(&ticks, &before);
            return before;
        }

        // "2026-12-22 21:34" as "Today 21:34", "Yesterday 21:34" or "20 Dec 21:34".
        std::string DateLabel(const std::string& recordedAt, const SYSTEMTIME& now) {
            static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0;
            if (sscanf_s(recordedAt.c_str(), "%u-%u-%u %u:%u", &year, &month, &day, &hour, &minute) != 5 || month < 1 || month > std::size(kMonths)) return recordedAt;

            const auto isDay = [&](const SYSTEMTIME& other) { return other.wYear == year && other.wMonth == month && other.wDay == day; };
            char buffer[48]{};
            if (isDay(now))
                sprintf_s(buffer, "Today %02u:%02u", hour, minute);
            else if (isDay(DayBefore(now)))
                sprintf_s(buffer, "Yesterday %02u:%02u", hour, minute);
            else if (now.wYear == year)
                sprintf_s(buffer, "%u %s %02u:%02u", day, kMonths[month - 1], hour, minute);
            else
                sprintf_s(buffer, "%u %s %u %02u:%02u", day, kMonths[month - 1], year, hour, minute);
            return buffer;
        }

        ShownFile Describe(const ReplayLibrary::ReplayFile& file, const SYSTEMTIME& now) {
            ShownFile shown;
            shown.title = ReplayTitle::Of(file.fileName);
            shown.subject = shown.title.Subject();
            if (!shown.title.champion.empty()) shown.detail = shown.title.name;
            if (!shown.title.clip.empty()) shown.detail += (shown.detail.empty() ? "Clip " : "  \xC2\xB7  Clip ") + shown.title.clip;
            shown.date = DateLabel(file.recordedAt, now);
            shown.length = file.durationSeconds >= 0 ? Theme::DurationLabel(file.durationSeconds) : "--:--";
            shown.size = Theme::FileSizeLabel(file.sizeBytes);
            return shown;
        }

        const ReplayCatalog::Catalog& UpdateCatalog() {
            std::shared_ptr<const ReplayCatalog::Catalog> current = ReplayCatalog::Current();
            // A refresh starts from an empty list for a moment. The rows stay
            // until it has some, so that the list keeps its place.
            const bool starting = current->loading && current->files.empty() && g_shown.source;
            const SYSTEMTIME now = LocalNow();
            if ((!starting && current != g_shown.source) || !g_shown.source || now.wDay != g_shown.day) {
                if (!starting) g_shown.source = std::move(current);
                g_shown.day = now.wDay;
                g_shown.files.clear();
                g_shown.starred = 0;
                for (const ReplayLibrary::ReplayFile& file : g_shown.source->files) {
                    g_shown.files.push_back(Describe(file, now));
                    if (file.favorite) ++g_shown.starred;
                }
            }
            return *g_shown.source;
        }

        void FindMatching(const ReplayCatalog::Catalog& catalog) {
            g_matching.clear();
            for (std::size_t index = 0; index < catalog.files.size(); ++index) {
                const ReplayLibrary::ReplayFile& file = catalog.files[index];
                if (ReplayProduct::state.favoritesOnly && !file.favorite) continue;
                if (!Theme::MatchesSearch(g_shown.files[index].subject, g_search) && !Theme::MatchesSearch(file.displayName, g_search)) continue;
                g_matching.push_back(index);
            }
        }

        // Why no replay can be opened right now, or nullptr.
        const char* Blocked(const ReplayRuntime::Snapshot& snapshot) {
            if (snapshot.canStartPlayback) return nullptr;
            return snapshot.stage == ReplayRuntime::Stage::NoGame ? "Replays play once Paladins has started" : "Replays play from the main menu";
        }

        bool StarButton(const bool favorite) {
            const float size = ImGui::GetFrameHeight();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton("##star", ImVec2(size, size));
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemActivated()) UiFeedback::Play(UiFeedback::Sound::Click);
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            const ImVec2 center(origin.x + size * 0.5f, origin.y + size * 0.5f);
            const float outer = size * 0.25f;
            const float inner = outer * 0.45f;
            constexpr float kPi = 3.14159265f;
            ImVec2 points[10];
            for (int index = 0; index < 10; ++index) {
                const float angle = -kPi * 0.5f + static_cast<float>(index) * kPi / 5.0f;
                const float radius = (index % 2 == 0) ? outer : inner;
                points[index] = ImVec2(center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius);
            }

            ImDrawList* const draw = ImGui::GetWindowDrawList();
            if (hovered) draw->AddRectFilled(origin, ImVec2(origin.x + size, origin.y + size), Theme::Faded(Palette::FillHover), OverlayMenuTheme::Metrics::ControlRounding);
            if (favorite)
                draw->AddConcavePolyFilled(points, 10, Theme::Faded(Theme::kStarColor));
            else
                draw->AddPolyline(points, 10, Theme::Faded(hovered ? Theme::kStarColor : Palette::IconIdle), ImDrawFlags_Closed, 1.3f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(favorite ? "Remove star" : "Star");
            return pressed;
        }

        void StartRename(const ReplayLibrary::ReplayFile& replay, const ShownFile& shown) {
            g_rename.fileName = replay.fileName;
            g_rename.original = shown.subject.substr(0, std::size(g_rename.buffer) - 1);
            g_rename.focusRequested = true;
            strcpy_s(g_rename.buffer, g_rename.original.c_str());
        }

        // Where the parts of every row stand, from the row's left edge.
        struct Columns {
            float text = 0.0f;
            float actions = 0.0f;
            // Right edges; zero for what the list is too narrow for, which
            // then stands under the name or in the tooltip.
            float date = 0.0f;
            float length = 0.0f;
            float size = 0.0f;
            float textRight = 0.0f;
        };

        Columns LayoutColumns(const float width) {
            const float fontSize = ImGui::GetFontSize();
            const float gap = std::round((std::max)(fontSize * 1.6f, width * 0.05f));
            Columns columns;
            columns.text = Theme::RowPortraitSize() + std::round(fontSize * 0.7f);
            columns.actions = width - ImGui::GetFrameHeight() * kRowActions;
            float right = columns.actions - gap;
            if (width > fontSize * 42.0f) {
                columns.size = right;
                right -= Theme::TextWidth("0000.0 MB") + gap;
            }
            columns.length = right;
            right -= Theme::TextWidth("0:00:00") + gap;
            if (width > fontSize * 34.0f) {
                columns.date = right;
                right -= Theme::TextWidth("20 Dec 2020 00:00") + gap;
            }
            columns.textRight = right;
            return columns;
        }

        void RightText(const ImVec2& row, const float right, const float y, const std::string& text) {
            const float x = row.x + right - Theme::TextWidth(text.c_str());
            Theme::TextLine(ImVec2(std::floor(x), y), row.x + right + 1.0f, text.c_str(), {Palette::TextMuted});
        }

        void RenameFields(const Theme::Row& row, const Columns& columns, const float width) {
            const float y = row.position.y + std::floor((Theme::RowHeight() - ImGui::GetFrameHeight()) * 0.5f);
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float saveWidth = UiWidgets::ButtonWidth("Rename");
            const float cancelWidth = ImGui::GetFrameHeight();
            ImGui::SetCursorScreenPos(ImVec2(row.position.x + columns.text, y));
            if (g_rename.focusRequested) {
                ImGui::SetKeyboardFocusHere();
                g_rename.focusRequested = false;
            }
            const bool entered = UiWidgets::TextField("##name", "New name", g_rename.buffer, std::size(g_rename.buffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll, width - columns.text - saveWidth - cancelWidth - gap * 2.0f);
            const bool escaped = (ImGui::IsItemActive() || ImGui::IsItemDeactivated()) && ImGui::IsKeyPressed(ImGuiKey_Escape);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Characters a file name cannot hold are replaced.");
            ImGui::SameLine(0.0f, gap);
            const bool saved = UiWidgets::Button("Rename", ImVec2(saveWidth, 0.0f));
            ImGui::SameLine(0.0f, gap);
            const bool canceled = UiWidgets::IconButton("cancel", UiWidgets::Icon::Close, "Keep the name");

            if (entered || saved) {
                if (g_rename.buffer[0] != '\0' && g_rename.original != g_rename.buffer) ReplayRuntime::RequestRename(g_rename.fileName, g_rename.buffer);
                g_rename.fileName.clear();
            } else if (escaped || canceled) {
                g_rename.fileName.clear();
            }
        }

        void RowActions(const Theme::Row& row, const Columns& columns, const ReplayLibrary::ReplayFile& replay, const ShownFile& shown) {
            ImGui::SetCursorScreenPos(ImVec2(row.position.x + columns.actions, row.position.y + std::floor((Theme::RowHeight() - ImGui::GetFrameHeight()) * 0.5f)));
            if (StarButton(replay.favorite)) {
                ReplayFavorites::Toggle(replay.fileName);
                SaveSettings();
                ReplayCatalog::Refresh(true);
            }
            ImGui::SameLine(0.0f, 0.0f);
            if (UiWidgets::IconButton("rename", UiWidgets::Icon::Edit, "Rename")) StartRename(replay, shown);
            ImGui::SameLine(0.0f, 0.0f);
            if (UiWidgets::HoldButton("delete", UiWidgets::Icon::Delete, kDeleteHoldSeconds, "Hold to delete\nMoves it to the folder's \"archived\" folder.")) ReplayRuntime::RequestDelete(replay.fileName);
        }

        void RowTooltip(const ReplayLibrary::ReplayFile& replay, const ShownFile& shown, const Columns& columns, const char* blocked) {
            UiWidgets::BeginTooltip();
            ImGui::TextUnformatted(replay.fileName.c_str());
            const ImVec4 muted = ImGui::ColorConvertU32ToFloat4(Palette::TextMuted);
            if (columns.date <= 0.0f) ImGui::TextColored(muted, "%s", shown.date.c_str());
            if (columns.size <= 0.0f) ImGui::TextColored(muted, "%s", shown.size.c_str());
            if (blocked) ImGui::TextColored(muted, "%s", blocked);
            UiWidgets::EndTooltip();
        }

        // Portrait, champion and map or the name, when, how long, how large,
        // and what can be done with it. True when it was opened.
        bool ReplayRow(const ReplayLibrary::ReplayFile& replay, const ShownFile& shown, const Columns& columns, const float width, const char* blocked, const bool detailsKnown, const bool first) {
            const float fontSize = ImGui::GetFontSize();
            const float portrait = Theme::RowPortraitSize();
            const bool renaming = g_rename.fileName == replay.fileName;
            const bool playable = !blocked && detailsKnown;

            const Theme::Row row = Theme::BeginRow("##play", ImVec2(width, Theme::RowHeight()), {.clickable = renaming ? columns.text : columns.actions, .enabled = playable && !renaming, .first = first});
            const bool pointed = ImGui::IsItemHovered();
            const bool explained = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled);
            const ImVec2 corner(row.position.x, row.position.y + std::floor((Theme::RowHeight() - portrait) * 0.5f));
            Theme::PlayablePortrait(corner, portrait, shown.title.champion, pointed, blocked ? 0.55f : 1.0f);

            if (renaming) {
                RenameFields(row, columns, width);
                Theme::EndRow(row);
                return false;
            }

            const std::string& heading = shown.title.champion.empty() ? shown.title.name : shown.title.champion;
            std::string detail = shown.detail;
            if (columns.date <= 0.0f) detail += (detail.empty() ? "" : "  \xC2\xB7  ") + shown.date;
            const float middle = row.position.y + std::floor((Theme::RowHeight() - fontSize) * 0.5f);
            const float textX = row.position.x + columns.text;
            const float textRight = row.position.x + columns.textRight;
            const float headingY = detail.empty() ? middle : row.position.y + std::floor((Theme::RowHeight() - Theme::StateHeight()) * 0.5f);
            Theme::TextLine(ImVec2(textX, headingY), textRight, heading.c_str(), {blocked ? Palette::TextMuted : Palette::Text, true});
            if (!detail.empty()) Theme::TextLine(ImVec2(textX, headingY + fontSize + 3.0f), textRight, detail.c_str(), {Palette::TextMuted, false, true});

            if (columns.date > 0.0f) RightText(row.position, columns.date, middle, shown.date);
            RightText(row.position, columns.length, middle, shown.length);
            if (columns.size > 0.0f) RightText(row.position, columns.size, middle, shown.size);
            if (explained) RowTooltip(replay, shown, columns, blocked);
            RowActions(row, columns, replay, shown);
            Theme::EndRow(row);
            if (row.pressed) ReplayRuntime::RequestPlay(replay.fileName);
            return row.pressed;
        }

        bool ReplayList(const ReplayRuntime::Snapshot& snapshot, const ReplayCatalog::Catalog& catalog, const ImVec2& size) {
            bool opened = false;
            if (Theme::BeginList("##replays", size)) {
                const char* blocked = Blocked(snapshot);
                const float contentHeight = static_cast<float>(g_matching.size()) * Theme::RowHeight();
                const float width = Theme::ListWidth(contentHeight);
                const Columns columns = LayoutColumns(width);
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                const float viewTop = ImGui::GetWindowPos().y;
                const float viewBottom = viewTop + ImGui::GetWindowSize().y;
                for (std::size_t place = 0; place < g_matching.size(); ++place) {
                    const float top = origin.y + static_cast<float>(place) * Theme::RowHeight();
                    if (top + Theme::RowHeight() < viewTop) continue;
                    if (top > viewBottom) break;
                    const ReplayLibrary::ReplayFile& replay = catalog.files[g_matching[place]];
                    ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
                    ImGui::PushID(replay.fileName.c_str());
                    // The timeline needs the details, which follow the file.
                    const bool detailsKnown = !catalog.loading || replay.durationSeconds >= 0;
                    opened = ReplayRow(replay, g_shown.files[g_matching[place]], columns, width, blocked, detailsKnown, place == 0) || opened;
                    ImGui::PopID();
                }
                ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + contentHeight));
            }
            Theme::EndList();
            return opened;
        }

        bool Replays(const ReplayRuntime::Snapshot& snapshot, const ReplayCatalog::Catalog& catalog, const ImVec2& size) {
            if (!g_matching.empty()) return ReplayList(snapshot, catalog, size);
            if (catalog.files.empty()) {
                if (!catalog.loading) UiWidgets::EmptyState("No replays yet", "Recorded matches show up here. Press Record in a match, or switch on Record every match.", nullptr, size);
            } else if (g_search[0] != '\0') {
                if (UiWidgets::EmptyState("No replay with that name", nullptr, "Clear search", size)) g_search[0] = '\0';
            } else if (UiWidgets::EmptyState("No starred replays", "The star at the end of a replay's row keeps it here.", "Show all", size)) {
                ReplayProduct::state.favoritesOnly = false;
            }
            return false;
        }

        std::string WithCount(const char* word, const int count) {
            return count > 0 ? word + (" " + std::to_string(count)) : word;
        }

        // What stands between the choice of a list and the buttons.
        struct Note {
            ImVec2 position;
            float right = 0.0f;
        };

        void DrawNote(const Note& note, const std::string& text, const char* tooltip = nullptr) {
            if (text.empty() || note.right - note.position.x < ImGui::GetFontSize() * 4.0f) return;
            ImGui::SetCursorScreenPos(note.position);
            const float width = (std::min)(note.right - note.position.x, std::ceil(Theme::TextWidth(text.c_str())) + 1.0f);
            ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
            const bool cut = Theme::TextLine(ImVec2(note.position.x, note.position.y + std::floor((ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f)), note.position.x + width, text.c_str(), {Palette::TextMuted});
            if ((tooltip || cut) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(tooltip ? tooltip : text.c_str());
        }

        void ListButtons(const ReplayCatalog::Catalog& catalog) {
            if (g_liveView) {
                if (UiWidgets::Button("Change server")) ReplaySpectatePanel::ChangeWatchServer();
                return;
            }
            if (UiWidgets::Button("Open folder")) ReplayLibrary::OpenDirectory();
            if (!catalog.directory.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(catalog.directory.c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(catalog.loading);
            if (UiWidgets::Button("Refresh")) ReplayCatalog::Refresh();
            ImGui::EndDisabled();
        }

        float ListButtonsWidth() {
            if (g_liveView) return ReplaySpectatePanel::WatchServerLabel().empty() ? 0.0f : UiWidgets::ButtonWidth("Change server");
            return UiWidgets::ButtonWidth("Open folder") + ImGui::GetStyle().ItemSpacing.x + UiWidgets::ButtonWidth("Refresh");
        }

        // The search, which list it is about and what goes with it stand on
        // one line, or on two where the page is narrow.
        Note Toolbar(const ReplayCatalog::Catalog& catalog, const int liveCount, const float searchWidth) {
            const std::string words[] = {WithCount("All", static_cast<int>(catalog.files.size())), WithCount("Starred", g_shown.starred), WithCount("Live", liveCount)};
            const char* const lists[] = {words[0].c_str(), words[1].c_str(), words[2].c_str()};
            const float gap = std::round(ImGui::GetFontSize() * 1.4f);
            const float width = ImGui::GetContentRegionAvail().x;
            const float wordsWidth = UiWidgets::RingWordsWidth(lists, static_cast<int>(std::size(lists)));
            const float buttonsWidth = ListButtonsWidth();
            const float buttonsRoom = buttonsWidth > 0.0f ? buttonsWidth + gap : 0.0f;
            const float besideWords = width - wordsWidth - gap - buttonsRoom;
            const bool oneLine = besideWords >= ImGui::GetFontSize() * 13.0f;
            const ImVec2 origin = ImGui::GetCursorScreenPos();

            UiWidgets::SearchField("##ReplaySearch", g_liveView ? "Name or publisher" : "Champion, map or name", g_search, std::size(g_search), oneLine ? (std::min)(searchWidth, besideWords) : width - buttonsRoom);
            if (buttonsWidth > 0.0f) {
                ImGui::SetCursorScreenPos(ImVec2(origin.x + width - buttonsWidth, origin.y));
                ListButtons(catalog);
            }

            const float line = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
            const float wordsX = oneLine ? (std::min)(searchWidth, besideWords) + gap : 0.0f;
            const float wordsY = oneLine ? 0.0f : line;
            ImGui::SetCursorScreenPos(ImVec2(origin.x + wordsX, origin.y + wordsY));
            int list = g_liveView ? 2 : (ReplayProduct::state.favoritesOnly ? 1 : 0);
            if (UiWidgets::RingWords("##ReplayFilter", lists, static_cast<int>(std::size(lists)), &list)) {
                g_liveView = list == 2;
                if (!g_liveView) ReplayProduct::state.favoritesOnly = list == 1;
            }
            // The last word is the item just drawn.
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Matches other players are streaming right now.");

            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + wordsY + line + std::round(ImGui::GetFontSize() * 0.4f)));
            return {ImVec2(origin.x + wordsX + wordsWidth + gap, origin.y + wordsY), origin.x + width - (oneLine ? buttonsRoom : 0.0f)};
        }
    } // namespace

    bool Render(const ReplayRuntime::Snapshot& snapshot, const float searchWidth, const float height) {
        const int liveCount = ReplaySpectatePanel::RefreshLiveMatches();
        const ReplayCatalog::Catalog& catalog = UpdateCatalog();

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const Note note = Toolbar(catalog, liveCount, searchWidth);
        const ImVec2 listOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, (std::max)(Theme::RowHeight() * 3.0f, height - (listOrigin.y - origin.y)));
        if (g_liveView) {
            const std::string server = ReplaySpectatePanel::WatchServerLabel();
            DrawNote(note, server, server.empty() ? nullptr : "The server these matches are streamed through.");
            ImGui::SetCursorScreenPos(listOrigin);
            ReplaySpectatePanel::RenderLiveMatches(snapshot, g_search, std::size(g_search), size);
            return false;
        }

        FindMatching(catalog);
        const char* blocked = catalog.files.empty() ? nullptr : Blocked(snapshot);
        if (blocked)
            DrawNote(note, blocked);
        else if (g_search[0] != '\0' && !g_matching.empty())
            DrawNote(note, std::to_string(g_matching.size()) + " found");
        ImGui::SetCursorScreenPos(listOrigin);
        return Replays(snapshot, catalog, size);
    }
} // namespace ReplayLibraryPanel
