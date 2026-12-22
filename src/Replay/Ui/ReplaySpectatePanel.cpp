#include "src/Replay/Ui/ReplaySpectatePanel.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <vector>
#include <windows.h>

#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/Streaming/ReplayConnection.h"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamCatalog.h"
#include "src/Replay/Ui/ReplayRecorderPanel.h"
#include "src/Replay/Ui/ReplayTitle.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Settings/Settings.h"
#include "src/State/StreamerMode.h"

namespace ReplaySpectatePanel {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        namespace Theme = ReplayUiTheme;
        using UiWidgets::Tone;
        using Role = ReplayRelay::Role;

        constexpr const char* kUpdatingPassword = "Updating stream password...";
        constexpr const char* kServerHint = "Server address, e.g. example.com";
        constexpr float kForgetHoldSeconds = 0.6f;

        // Publisher setup asks for the server, then the key.
        enum class SetupStep {
            Server,
            Key,
            SavedKey,
            Connected,
        };

        bool g_setupOpen = false;
        bool g_changingServer = false;
        char g_server[257]{};
        char g_key[257]{};
        bool g_setupFocus = false;
        // Set while a check this panel started runs.
        bool g_checking = false;
        std::string g_setupError;
        bool g_changingWatchServer = false;
        char g_watchServer[257]{};
        bool g_watchFocus = false;
        bool g_watchChecking = false;
        std::string g_watchError;
        int g_unlockId = 0;
        char g_unlockPassword[129]{};
        bool g_unlockFocus = false;
        bool g_unlockSubmitted = false;
        std::string g_unlockError;

        struct StreamState {
            Tone tone = Tone::Neutral;
            std::string text;
            std::string detail;
            bool pulse = false;
        };

        std::string WithoutScheme(const std::string& server) {
            const std::size_t scheme = server.find("://");
            return scheme == std::string::npos ? server : server.substr(scheme + 3);
        }

        // Quiet unless an upload is running or something went wrong.
        StreamState PublishingState(const ReplayRuntime::Snapshot& snapshot) {
            const std::string status = ReplayPublisher::Status();
            if (ReplayPublisher::Active()) {
                if (status.rfind("Password change failed:", 0) == 0) return {Tone::Warning, "Password not changed", status.substr(status.find(':') + 2)};
                const std::string delay = std::to_string(ReplayPublisher::DelaySeconds()) + " seconds behind the match";
                if (status == "Stream password updated." || status == "Stream password removed.") return {Tone::Success, status.substr(0, status.size() - 1), delay};
                if (status == kUpdatingPassword) return {Tone::Info, "Updating the password", delay, true};
                return {Tone::Info, "Streaming your match", delay, true};
            }
            if (status.rfind("Publishing failed", 0) == 0) {
                const std::size_t reason = status.find(": ");
                return {Tone::Danger, "Streaming failed", reason == std::string::npos ? status : status.substr(reason + 2)};
            }
            if (snapshot.mode == ReplayRuntime::Mode::Recording && !snapshot.recordingShared && !snapshot.recordingShareMessage.empty()) return {Tone::Warning, "This match is only recorded", snapshot.recordingShareMessage};
            return {Tone::Success, "Connected", WithoutScheme(ReplayConnection::Server())};
        }

        SetupStep CurrentStep() {
            if (ReplayConnection::Connected()) return SetupStep::Connected;
            if (g_changingServer || ReplayConnection::Server().empty()) return SetupStep::Server;
            if (ReplayConnection::HasSavedKey()) return SetupStep::SavedKey;
            return SetupStep::Key;
        }

        // Saves the outcome of a server or key check once it finishes.
        void FinishCheck() {
            if (!g_checking) return;
            const ReplayConnection::CheckState check = ReplayConnection::Check();
            if (check.pending) return;
            g_checking = false;
            g_setupError = check.error;
            if (!check.error.empty()) {
                g_setupFocus = true;
                return;
            }
            // A new server has no key yet, so the key field comes next.
            g_setupFocus = !ReplayConnection::HasSavedKey();
            g_changingServer = false;
            SecureZeroMemory(g_key, sizeof(g_key));
            SaveSettings();
        }

        void StartCheck() {
            g_checking = true;
            g_setupError.clear();
        }

        // Shows, faintly after the typed text, what completing the address adds.
        void DrawServerCompletion(const std::string& typed) {
            const std::string completed = ReplayConnection::CompleteServer(typed);
            const std::size_t scheme = completed.find("://");
            if (typed.empty() || scheme == std::string::npos) return;
            const std::size_t at = scheme + 3;
            if (completed.compare(at, typed.size(), typed) != 0 || at + typed.size() >= completed.size()) return;

            const ImVec2 padding = ImGui::GetStyle().FramePadding;
            const ImVec2 minimum = ImGui::GetItemRectMin();
            const ImVec2 maximum = ImGui::GetItemRectMax();
            const float textX = minimum.x + padding.x + ImGui::CalcTextSize(typed.c_str()).x;
            // A field that has scrolled no longer ends its text at this point.
            if (textX >= maximum.x - padding.x) return;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(minimum, ImVec2(maximum.x - padding.x, maximum.y), true);
            draw->AddText(ImVec2(textX, minimum.y + padding.y), Theme::Faded(Palette::TextFaint), completed.c_str() + at + typed.size());
            draw->PopClipRect();
        }

        void TakeFocus(bool& wanted) {
            if (!wanted) return;
            ImGui::SetKeyboardFocusHere();
            wanted = false;
        }

        struct FieldResult {
            bool confirmed = false;
            bool canceled = false;
        };

        // A field `width` wide with the button that takes what was typed, and
        // a way back where there is one.
        FieldResult ServerField(const char* id, char* buffer, const std::size_t size, const char* action, const bool canCancel, const float width) {
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float actionWidth = UiWidgets::ButtonWidth(action);
            const float cancelWidth = canCancel ? ImGui::GetFrameHeight() + gap : 0.0f;
            FieldResult result;
            result.confirmed = UiWidgets::TextField(id, kServerHint, buffer, size, ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_EnterReturnsTrue, (std::max)(1.0f, width - actionWidth - gap - cancelWidth));
            DrawServerCompletion(buffer);
            ImGui::SameLine();
            result.confirmed = UiWidgets::Button(action, ImVec2(actionWidth, 0.0f)) || result.confirmed;
            if (canCancel) {
                ImGui::SameLine();
                result.canceled = UiWidgets::IconButton("KeepServer", UiWidgets::Icon::Close, "Keep the current server");
            }
            return result;
        }

        // The last check's progress or error, under what started it.
        void CheckStatus(const bool pending, const char* working, const std::string& error) {
            if (pending)
                Theme::Status(Tone::Info, working, nullptr, true);
            else if (!error.empty())
                Theme::Status(Tone::Danger, error.c_str());
        }

        void RenderServerStep() {
            const FieldResult field = ServerField("##Server", g_server, sizeof(g_server), "Next", !ReplayConnection::Server().empty(), ImGui::GetContentRegionAvail().x);
            if (field.confirmed) {
                ReplayConnection::ChooseServer(g_server);
                StartCheck();
            }
            if (field.canceled) {
                g_changingServer = false;
                g_setupError.clear();
            }
        }

        void RenderKeyStep() {
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float connectWidth = UiWidgets::ButtonWidth("Connect");
            const bool entered = UiWidgets::TextField("##Key", "Publisher key", g_key, sizeof(g_key), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue, (std::max)(1.0f, ImGui::GetContentRegionAvail().x - connectWidth - ImGui::GetFrameHeight() - gap * 2.0f));
            ImGui::SameLine();
            if (UiWidgets::Button("Connect", ImVec2(connectWidth, 0.0f)) || entered) {
                ReplayConnection::Connect(g_key);
                StartCheck();
            }
            ImGui::SameLine();
            const std::string changeServer = "Change the server (" + ReplayConnection::Server() + ")";
            if (UiWidgets::IconButton("ChangeServer", UiWidgets::Icon::Edit, changeServer.c_str())) {
                g_changingServer = true;
                g_setupError.clear();
                g_setupFocus = true;
            }
        }

        // The state on the left, leaving the cursor where buttons that wide end
        // the line.
        void StateBeside(const StreamState& state, const float buttonsWidth) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            UiWidgets::BeginRegion(origin, (std::max)(1.0f, width - buttonsWidth - ImGui::GetStyle().ItemSpacing.x));
            Theme::State(state.tone, state.text.c_str(), state.detail.c_str(), state.pulse);
            UiWidgets::EndRegion();
            ImGui::SetCursorScreenPos(ImVec2(origin.x + width - buttonsWidth, origin.y + std::floor((Theme::StateHeight() - ImGui::GetFrameHeight()) * 0.5f)));
        }

        void RenderSavedKeyStep(const bool checking) {
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            StateBeside({Tone::Neutral, "Key saved", WithoutScheme(ReplayConnection::Server())}, UiWidgets::ButtonWidth("Connect") + gap + ImGui::GetFrameHeight());
            ImGui::BeginDisabled(checking);
            if (UiWidgets::Button("Connect")) {
                ReplayConnection::Connect({});
                StartCheck();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (UiWidgets::HoldButton("Forget", UiWidgets::Icon::Delete, kForgetHoldSeconds, "Hold to forget the key")) {
                ReplayConnection::Forget();
                g_setupError.clear();
                g_setupFocus = true;
                SaveSettings();
            }
        }

        void RenderConnected(const ReplayRuntime::Snapshot& snapshot) {
            const bool streaming = ReplayPublisher::Active();
            StateBeside(PublishingState(snapshot), UiWidgets::ButtonWidth("Disconnect"));
            ImGui::BeginDisabled(streaming);
            if (UiWidgets::Button("Disconnect")) {
                ReplayConnection::Disconnect();
                SaveSettings();
            }
            ImGui::EndDisabled();
            if (streaming && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip("Available once the stream has ended.");

            if (snapshot.mode != ReplayRuntime::Mode::Recording || !snapshot.recordingShared || !streaming) return;
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
            ImGui::BeginDisabled(ReplayPublisher::Status() == kUpdatingPassword);
            if (UiWidgets::Button("Change password")) ReplayRecorderPanel::OpenPasswordPrompt();
            ImGui::EndDisabled();
        }

        enum class MatchState {
            Live,
            Stalled,
            Starting,
            Ended,
        };

        MatchState StateOf(const ReplayStreamCatalog::Match& match) {
            if (!match.error.empty() || match.status == "error" || match.finished) return MatchState::Ended;
            if (!match.ready) return MatchState::Starting;
            if (match.status == "waiting for data") return MatchState::Stalled;
            return MatchState::Live;
        }

        const char* StateLabel(const MatchState state) {
            switch (state) {
                case MatchState::Live:
                    return "Live";
                case MatchState::Stalled:
                    return "Stalled";
                case MatchState::Starting:
                default:
                    return "Starting";
            }
        }

        struct Entry {
            ReplayStreamCatalog::Match match;
            MatchState state = MatchState::Starting;
        };

        struct LiveMatches {
            std::vector<Entry> entries;
            std::string error;
            // Whether the server has answered with a list.
            bool listed = false;
        };

        LiveMatches g_live;

        void ClearUnlock() {
            g_unlockId = 0;
            g_unlockSubmitted = false;
            g_unlockFocus = false;
            g_unlockError.clear();
            SecureZeroMemory(g_unlockPassword, sizeof(g_unlockPassword));
        }

        void FinishWatchCheck() {
            if (!g_watchChecking) return;
            const ReplayConnection::CheckState check = ReplayConnection::WatchCheck();
            if (check.pending) return;
            g_watchChecking = false;
            g_watchError = check.error;
            if (!check.error.empty()) {
                g_watchFocus = true;
                return;
            }
            g_changingWatchServer = false;
            ClearUnlock();
            SaveSettings();
        }

        bool HasWatchServer() {
            return !ReplayConnection::WatchServer().empty();
        }

        void RenderWatchServerChoice(const ImVec2& size) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float fontSize = ImGui::GetFontSize();
            const float top = origin.y + std::floor((std::max)(0.0f, size.y - fontSize * 11.0f) * 0.42f);
            ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
            // As short as its text, so the field can follow it.
            UiWidgets::EmptyState("Only use servers you trust", "Matches other players stream show up here. They run inside your game, so a harmful server could put your PC at risk.", nullptr, ImVec2(size.x, 1.0f));

            const float width = (std::min)(size.x, fontSize * 26.0f);
            const ImVec2 field(origin.x + std::floor((size.x - width) * 0.5f), ImGui::GetCursorScreenPos().y + std::round(fontSize * 0.7f));
            UiWidgets::BeginRegion(field, width);
            const bool checking = ReplayConnection::WatchCheck().pending;
            ImGui::BeginDisabled(checking);
            TakeFocus(g_watchFocus);
            const FieldResult result = ServerField("##WatchServer", g_watchServer, sizeof(g_watchServer), "Connect", HasWatchServer(), width);
            ImGui::EndDisabled();
            if (result.confirmed) {
                ReplayConnection::ChooseWatchServer(g_watchServer);
                g_watchChecking = true;
                g_watchError.clear();
            }
            if (result.canceled) {
                g_changingWatchServer = false;
                g_watchError.clear();
            }
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
            CheckStatus(checking, "Checking the server", g_watchError);
            UiWidgets::EndRegion();
        }

        void Watch(const ReplayStreamCatalog::Match& match) {
            ClearUnlock();
            if (!match.passwordRequired || match.unlocked) {
                ReplayRuntime::RequestPlayStream(match.id);
                return;
            }
            g_unlockId = match.id;
            g_unlockFocus = true;
        }

        // Opens the stream whose password was accepted, and forgets one that
        // is no longer listed.
        void UpdateUnlock(const bool canWatch) {
            if (!g_unlockId) return;
            if (g_live.listed && std::none_of(g_live.entries.begin(), g_live.entries.end(), [](const Entry& entry) { return entry.match.id == g_unlockId; })) {
                ClearUnlock();
                return;
            }
            const auto state = ReplayStreamCatalog::GetUnlockState();
            if (state.id != g_unlockId || !g_unlockSubmitted || state.pending || !state.succeeded) return;

            ReplayStreamCatalog::Match match;
            if (canWatch && ReplayStreamCatalog::FindReady(g_unlockId, match)) {
                const int id = g_unlockId;
                ClearUnlock();
                ReplayRuntime::RequestPlayStream(id);
                return;
            }
            g_unlockSubmitted = false;
            g_unlockError = canWatch ? "The stream changed or ended. Click it again." : "Unlocked. Click it once you are back in the lobby.";
        }

        float UnlockHeight() {
            return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y + ImGui::GetFontSize() + std::round(ImGui::GetFontSize() * 0.8f);
        }

        // Under the locked match's row: the password, and what became of it.
        void RenderUnlock(const Theme::Row& row, const float indent, const float width, const bool canWatch) {
            const auto state = ReplayStreamCatalog::GetUnlockState();
            const bool current = state.id == g_unlockId && g_unlockSubmitted;
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float unlockWidth = UiWidgets::ButtonWidth("Unlock");
            const float fieldWidth = (std::min)(ImGui::GetFontSize() * 18.0f, width - indent - unlockWidth - ImGui::GetFrameHeight() - gap * 2.0f);
            UiWidgets::BeginRegion(ImVec2(row.position.x + indent, row.position.y + Theme::RowHeight()), width - indent);
            ImGui::BeginDisabled(state.pending || !canWatch);
            if (!state.pending) TakeFocus(g_unlockFocus);
            const bool entered = UiWidgets::TextField("##password", "Stream password", g_unlockPassword, sizeof(g_unlockPassword), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue, (std::max)(1.0f, fieldWidth));
            ImGui::SameLine(0.0f, gap);
            const bool clicked = UiWidgets::Button("Unlock", ImVec2(unlockWidth, 0.0f));
            ImGui::EndDisabled();
            if ((clicked || entered) && g_unlockPassword[0] != '\0') {
                ReplayStreamCatalog::Unlock(g_unlockId, g_unlockPassword);
                SecureZeroMemory(g_unlockPassword, sizeof(g_unlockPassword));
                g_unlockSubmitted = true;
                g_unlockFocus = true;
                g_unlockError.clear();
            }
            ImGui::SameLine(0.0f, gap);
            const bool canceled = UiWidgets::IconButton("cancel", UiWidgets::Icon::Close, "Leave it locked");
            if (state.pending)
                Theme::Status(Tone::Info, current ? "Unlocking" : "Finishing the previous password first", nullptr, true);
            else if (!g_unlockError.empty())
                Theme::Status(Tone::Warning, g_unlockError.c_str());
            else if (current && !state.error.empty())
                Theme::Status(Tone::Danger, state.error.c_str());
            UiWidgets::EndRegion();
            if (canceled) ClearUnlock();
        }

        std::string PublisherLabel(const ReplayStreamCatalog::Match& match) {
            const std::string name = StreamerMode::PlayerName(match.publisherName);
            return name.empty() ? "Publisher unknown" : "by " + name;
        }

        void MatchTooltip(const std::string& name, const ReplayStreamCatalog::Match& match, const MatchState state, const bool canWatch) {
            const std::string publisher = StreamerMode::PlayerName(match.publisherName);
            const ImVec4 muted = ImGui::ColorConvertU32ToFloat4(Palette::TextMuted);
            UiWidgets::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
            ImGui::TextUnformatted(name.c_str());
            ImGui::TextColored(muted, "Publisher: %s", publisher.empty() ? "Unknown" : publisher.c_str());
            ImGui::TextColored(muted, "Delay: %d seconds", match.delaySeconds);
            if (state == MatchState::Starting)
                ImGui::TextColored(muted, "Can be watched after that delay.");
            else if (!canWatch)
                ImGui::TextColored(muted, "Can be watched from the lobby, while nothing is recording or playing.");
            ImGui::PopTextWrapPos();
            UiWidgets::EndTooltip();
        }

        // Portrait, champion and map or the name, who streams it, for how
        // long, and its state. A click watches it.
        void MatchRow(const Entry& entry, const float width, const bool canWatch, const bool first) {
            const ReplayStreamCatalog::Match& match = entry.match;
            const float fontSize = ImGui::GetFontSize();
            const float portrait = Theme::RowPortraitSize();
            const float textIndent = portrait + std::round(fontSize * 0.7f);
            const bool available = canWatch && entry.state != MatchState::Starting;
            const ReplayTitle title = ReplayTitle::Of(match.name);

            const Theme::Row row = Theme::BeginRow("##watch", ImVec2(width, Theme::RowHeight()), {.clickable = width, .enabled = available, .first = first});
            const bool pointed = ImGui::IsItemHovered();
            const bool explained = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled);
            Theme::PlayablePortrait(ImVec2(row.position.x, row.position.y + std::floor((Theme::RowHeight() - portrait) * 0.5f)), portrait, title.champion, pointed, available ? 1.0f : 0.55f);

            const float middle = row.position.y + std::floor((Theme::RowHeight() - fontSize) * 0.5f);
            const float stateWidth = Theme::DotIndent() + (std::max)({Theme::TextWidth(StateLabel(MatchState::Live)), Theme::TextWidth(StateLabel(MatchState::Stalled)), Theme::TextWidth(StateLabel(MatchState::Starting))});
            const float stateX = row.position.x + width - stateWidth;
            const Tone tone = entry.state == MatchState::Live ? Tone::Danger : (entry.state == MatchState::Stalled ? Tone::Warning : Tone::Neutral);
            Theme::Dot(ImVec2(stateX + std::round(fontSize * 0.42f), middle + std::round(fontSize * 0.55f)), tone, entry.state == MatchState::Live);
            Theme::TextLine(ImVec2(stateX + Theme::DotIndent(), middle), row.position.x + width + 1.0f, StateLabel(entry.state), {available ? Palette::Text : Palette::TextMuted});

            const float timeRight = stateX - std::round(fontSize * 1.4f);
            const float timeWidth = Theme::TextWidth("0:00:00");
            if (entry.state != MatchState::Starting) {
                const std::string time = Theme::DurationLabel(static_cast<int>(match.seconds));
                Theme::TextLine(ImVec2(std::floor(timeRight - Theme::TextWidth(time.c_str())), middle), timeRight + 1.0f, time.c_str(), {Palette::TextMuted});
            }

            std::string detail = title.champion.empty() ? std::string{} : title.name + "  \xC2\xB7  ";
            detail += PublisherLabel(match);
            if (match.passwordRequired) detail += match.unlocked ? "  \xC2\xB7  Unlocked" : "  \xC2\xB7  #" + std::to_string(match.id) + ", needs a password";
            const float textX = row.position.x + textIndent;
            const float textRight = timeRight - timeWidth - std::round(fontSize * 1.4f);
            const float headingY = row.position.y + std::floor((Theme::RowHeight() - Theme::StateHeight()) * 0.5f);
            Theme::TextLine(ImVec2(textX, headingY), textRight, (title.champion.empty() ? title.name : title.champion).c_str(), {available ? Palette::Text : Palette::TextMuted, true});
            Theme::TextLine(ImVec2(textX, headingY + fontSize + 3.0f), textRight, detail.c_str(), {Palette::TextMuted, false, true});

            const bool unlocking = g_unlockId == match.id;
            if (unlocking)
                RenderUnlock(row, textIndent, width, canWatch);
            else if (explained)
                MatchTooltip(title.Line(), match, entry.state, canWatch);
            Theme::EndRow(row, unlocking ? UnlockHeight() : 0.0f);
            if (row.pressed) Watch(match);
        }
    } // namespace

    void RenderPublishing(const ReplayRuntime::Snapshot& snapshot) {
        FinishCheck();
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 spacing = style.ItemSpacing;
        UiWidgets::BeginRings("Live streaming", "With a publisher key, others can watch your match while you play it. To watch others, open Live above the list.");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));

        if (!g_setupOpen && !ReplayConnection::Connected() && !ReplayConnection::HasSavedKey()) {
            if (UiWidgets::Button("Set up streaming")) {
                g_setupOpen = true;
                g_setupFocus = true;
            }
        } else {
            g_setupOpen = true;
            const bool checking = ReplayConnection::Check().pending;
            const SetupStep step = CurrentStep();
            if (step == SetupStep::Connected) {
                RenderConnected(snapshot);
            } else if (step == SetupStep::SavedKey) {
                RenderSavedKeyStep(checking);
            } else {
                ImGui::BeginDisabled(checking);
                TakeFocus(g_setupFocus);
                if (step == SetupStep::Server)
                    RenderServerStep();
                else
                    RenderKeyStep();
                ImGui::EndDisabled();
            }
            if (step != SetupStep::Connected) {
                ImGui::Dummy(ImVec2(0.0f, 0.0f));
                CheckStatus(checking, step == SetupStep::Server ? "Checking the server" : "Connecting", g_setupError);
            }
        }
        ImGui::PopStyleVar();
        UiWidgets::EndRings();
    }

    int RefreshLiveMatches() {
        ReplayStreamCatalog::Refresh();
        ReplayStreamCatalog::Catalog catalog = ReplayStreamCatalog::GetCatalog();
        g_live.entries.clear();
        g_live.error.clear();
        // Never show rows of another server, or of a refresh that failed.
        const bool answered = catalog.relay == ReplayRelay::GetConfig(Role::Watch) && (catalog.updatedAt || !catalog.error.empty());
        g_live.listed = answered && catalog.error.empty();
        if (answered) g_live.error = std::move(catalog.error);
        if (!g_live.listed) return -1;

        for (ReplayStreamCatalog::Match& match : catalog.matches) {
            const MatchState state = StateOf(match);
            if (state != MatchState::Ended) g_live.entries.push_back({std::move(match), state});
        }
        std::stable_sort(g_live.entries.begin(), g_live.entries.end(), [](const Entry& left, const Entry& right) { return left.state < right.state; });
        return static_cast<int>(g_live.entries.size());
    }

    std::string WatchServerLabel() {
        return g_changingWatchServer ? std::string{} : WithoutScheme(ReplayConnection::WatchServer());
    }

    void ChangeWatchServer() {
        g_changingWatchServer = true;
        g_watchError.clear();
        g_watchFocus = true;
    }

    void RenderLiveMatches(const ReplayRuntime::Snapshot& snapshot, char* search, const std::size_t searchSize, const ImVec2& size) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        FinishWatchCheck();
        if (!HasWatchServer() || g_changingWatchServer) {
            RenderWatchServerChoice(size);
            return;
        }

        const bool canWatch = snapshot.mode == ReplayRuntime::Mode::Idle && !snapshot.liveMatch;
        UpdateUnlock(canWatch);

        // Why the last stream ended or did not start.
        if (!snapshot.streamMessage.empty()) Theme::Status(Tone::Neutral, snapshot.streamMessage.c_str());
        const ImVec2 room(size.x, (std::max)(1.0f, size.y - (ImGui::GetCursorScreenPos().y - origin.y)));
        if (!g_live.error.empty()) {
            if (UiWidgets::EmptyState("Live matches can't be loaded", g_live.error.c_str(), "Try again", room)) ReplayStreamCatalog::Restart();
            return;
        }
        if (!g_live.listed) {
            UiWidgets::EmptyState("Loading live matches", nullptr, nullptr, room);
            return;
        }
        if (g_live.entries.empty()) {
            UiWidgets::EmptyState("No live matches", "Matches other players stream show up here.", nullptr, room);
            return;
        }

        const auto found = [&](const Entry& entry) { return Theme::MatchesSearch(entry.match.name, search) || Theme::MatchesSearch(ReplayTitle::Of(entry.match.name).Subject(), search) || Theme::MatchesSearch(StreamerMode::PlayerName(entry.match.publisherName), search); };
        const auto shown = std::count_if(g_live.entries.begin(), g_live.entries.end(), found);
        if (shown == 0) {
            if (UiWidgets::EmptyState("No live match with that name", nullptr, "Clear search", room)) std::fill_n(search, searchSize, '\0');
            return;
        }

        if (Theme::BeginList("##live", room)) {
            const float width = Theme::ListWidth(static_cast<float>(shown) * Theme::RowHeight() + (g_unlockId ? UnlockHeight() : 0.0f));
            bool first = true;
            for (const Entry& entry : g_live.entries) {
                if (!found(entry)) continue;
                ImGui::PushID(entry.match.id);
                MatchRow(entry, width, canWatch, first);
                ImGui::PopID();
                first = false;
            }
        }
        Theme::EndList();
    }
} // namespace ReplaySpectatePanel
