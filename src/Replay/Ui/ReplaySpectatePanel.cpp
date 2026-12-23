#include "src/Replay/Ui/ReplaySpectatePanel.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include <windows.h>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiColor.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/Streaming/ReplayConnection.h"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamCatalog.h"
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Settings/Settings.h"
#include "src/State/StreamerMode.h"

namespace ReplaySpectatePanel {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        using UiWidgets::Tone;
        using Role = ReplayRelay::Role;

        constexpr float kRowGap = 4.0f;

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

        // Shortens text to fit, ending in "..."; keeps UTF-8 sequences whole.
        std::string Ellipsized(const std::string& text, const float maxWidth) {
            const auto width = [](const std::string& value) { return ImGui::CalcTextSize(value.c_str()).x; };
            if (width(text) <= maxWidth) return text;
            std::string clipped = text;
            while (!clipped.empty()) {
                while (!clipped.empty() && (static_cast<unsigned char>(clipped.back()) & 0xC0) == 0x80)
                    clipped.pop_back();
                if (!clipped.empty()) clipped.pop_back();
                while (!clipped.empty() && clipped.back() == ' ')
                    clipped.pop_back();
                if (width(clipped + "...") <= maxWidth) break;
            }
            return clipped + "...";
        }

        void DrawStatusDot(const ImVec2 center, const ImU32 color, const bool pulse) {
            const float alpha = ImGui::GetStyle().Alpha;
            const float dotAlpha = pulse ? alpha * (0.4f + 0.6f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f))) : alpha;
            ImGui::GetWindowDrawList()->AddCircleFilled(center, 4.0f, UiColor::ScaleAlpha(color, dotAlpha), 16);
        }

        // One line of text that never wraps; the full text is a tooltip.
        void SingleLine(const std::string& text, const ImU32 color, const float indent, const float maxWidth) {
            const float height = ImGui::GetFrameHeight();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const std::string shown = Ellipsized(text, (std::max)(1.0f, maxWidth - indent));
            const ImVec2 textPosition(origin.x + indent, origin.y + (height - ImGui::GetTextLineHeight()) * 0.5f);
            ImGui::GetWindowDrawList()->AddText(textPosition, UiColor::ScaleAlpha(color, ImGui::GetStyle().Alpha), shown.c_str());
            ImGui::Dummy(ImVec2(maxWidth, height));
            if (shown != text && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) UiWidgets::Tooltip(text.c_str());
        }

        // Tone dot plus one line of text.
        void StatusText(const Tone tone, const std::string& text, const float maxWidth, const bool pulse = false) {
            const ImU32 color = UiWidgets::ToneColor(tone);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            DrawStatusDot(ImVec2(origin.x + 6.0f, origin.y + ImGui::GetFrameHeight() * 0.5f), color, pulse);
            SingleLine(text, tone == Tone::Neutral ? Palette::Text : color, 18.0f, maxWidth);
        }

        struct RowStatus {
            Tone tone = Tone::Neutral;
            std::string text;
            bool pulse = false;
        };

        bool ConnectionIsCurrent(const ReplayStreamCatalog::Catalog& catalog, const ReplayRelay::Config& config) {
            return catalog.relay == config && (catalog.updatedAt || !catalog.error.empty());
        }

        // Quiet unless an upload is running or something went wrong.
        RowStatus StreamStatus(const ReplayRuntime::Snapshot& snapshot) {
            const std::string status = ReplayPublisher::Status();
            if (ReplayPublisher::Active()) {
                if (status.rfind("Password change failed:", 0) == 0) return {Tone::Warning, status};
                if (status == "Stream password updated." || status == "Stream password removed.") return {Tone::Success, status};
                return {Tone::Info, status == "Updating stream password..." ? status : "Streaming your match with a " + std::to_string(ReplayPublisher::DelaySeconds()) + "-second delay", true};
            }
            if (status.rfind("Publishing failed", 0) == 0) return {Tone::Danger, status};
            if (snapshot.mode == ReplayRuntime::Mode::Recording && !snapshot.recordingShared && !snapshot.recordingShareMessage.empty()) {
                return {Tone::Warning, snapshot.recordingShareMessage};
            }
            return {Tone::Success, "Connected"};
        }

        SetupStep CurrentStep() {
            if (ReplayConnection::Connected()) return SetupStep::Connected;
            if (g_changingServer || ReplayConnection::Server().empty()) return SetupStep::Server;
            if (ReplayConnection::HasSavedKey()) return SetupStep::SavedKey;
            return SetupStep::Key;
        }

        const char* StepLabel(const SetupStep step) {
            switch (step) {
                case SetupStep::Server:
                    return "Server";
                case SetupStep::Key:
                    return "Key";
                default:
                    return "Stream";
            }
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
            draw->AddText(ImVec2(textX, minimum.y + padding.y), UiColor::ScaleAlpha(Palette::TextFaint, ImGui::GetStyle().Alpha), completed.c_str() + at + typed.size());
            draw->PopClipRect();
        }

        void TakeSetupFocus() {
            if (!g_setupFocus) return;
            ImGui::SetKeyboardFocusHere();
            g_setupFocus = false;
        }

        // Label | field, saved key, or status | one action. The label and
        // action columns have fixed widths so every step lines up.
        void RenderPublisherRow(const RowStatus& status, const bool locked) {
            FinishCheck();
            const bool checking = ReplayConnection::Check().pending;
            const SetupStep step = CurrentStep();
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float iconWidth = ImGui::GetFrameHeight();
            const float labelWidth = (std::max)({ImGui::CalcTextSize("Server").x, ImGui::CalcTextSize("Key").x, ImGui::CalcTextSize("Stream").x}) + 12.0f;
            const float actionWidth = (std::max)({UiWidgets::ButtonWidth("Next"), UiWidgets::ButtonWidth("Connect"), UiWidgets::ButtonWidth("Disconnect")});
            const float rowStart = ImGui::GetCursorPosX();

            ImGui::PushID("Publisher");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(StepLabel(step));
            ImGui::SameLine();
            ImGui::SetCursorPosX(rowStart + labelWidth);
            const float mainWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - actionWidth - gap);

            switch (step) {
                case SetupStep::Connected:
                    StatusText(status.tone, status.text, mainWidth, status.pulse);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(locked);
                    if (UiWidgets::Button("Disconnect", ImVec2(actionWidth, 0.0f))) {
                        ReplayConnection::Disconnect();
                        SaveSettings();
                    }
                    ImGui::EndDisabled();
                    break;
                case SetupStep::SavedKey:
                    StatusText(Tone::Neutral, "Key saved", (std::max)(1.0f, mainWidth - iconWidth - gap));
                    ImGui::SameLine();
                    if (UiWidgets::IconButton("Forget", UiWidgets::Icon::Delete, "Forget key")) {
                        ReplayConnection::Forget();
                        g_setupError.clear();
                        g_setupFocus = true;
                        SaveSettings();
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(checking);
                    if (UiWidgets::Button("Connect", ImVec2(actionWidth, 0.0f))) {
                        ReplayConnection::Connect({});
                        StartCheck();
                    }
                    ImGui::EndDisabled();
                    break;
                case SetupStep::Server: {
                    const bool canCancel = !ReplayConnection::Server().empty();
                    ImGui::BeginDisabled(checking);
                    TakeSetupFocus();
                    const float fieldWidth = (std::max)(1.0f, mainWidth - (canCancel ? iconWidth + gap : 0.0f));
                    const bool entered = UiWidgets::TextField("##Server", "Server address, e.g. example.com", g_server, sizeof(g_server), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_EnterReturnsTrue, fieldWidth);
                    DrawServerCompletion(g_server);
                    if (canCancel) {
                        ImGui::SameLine();
                        if (UiWidgets::IconButton("KeepServer", UiWidgets::Icon::Close, "Keep the current server")) {
                            g_changingServer = false;
                            g_setupError.clear();
                        }
                    }
                    ImGui::SameLine();
                    if (UiWidgets::Button("Next", ImVec2(actionWidth, 0.0f)) || entered) {
                        ReplayConnection::ChooseServer(g_server);
                        StartCheck();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SetupStep::Key: {
                    ImGui::BeginDisabled(checking);
                    TakeSetupFocus();
                    const bool entered = UiWidgets::TextField("##Key", "Publisher key", g_key, sizeof(g_key), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue, (std::max)(1.0f, mainWidth - iconWidth - gap));
                    ImGui::SameLine();
                    const std::string changeServer = "Change server (" + ReplayConnection::Server() + ")";
                    if (UiWidgets::IconButton("ChangeServer", UiWidgets::Icon::Edit, changeServer.c_str())) {
                        g_changingServer = true;
                        g_setupError.clear();
                        g_setupFocus = true;
                    }
                    ImGui::SameLine();
                    if (UiWidgets::Button("Connect", ImVec2(actionWidth, 0.0f)) || entered) {
                        ReplayConnection::Connect(g_key);
                        StartCheck();
                    }
                    ImGui::EndDisabled();
                    break;
                }
            }

            const float statusWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - labelWidth);
            if (checking) {
                ImGui::SetCursorPosX(rowStart + labelWidth);
                StatusText(Tone::Info, step == SetupStep::Server ? "Checking server..." : "Connecting...", statusWidth, true);
            } else if (!g_setupError.empty() && step != SetupStep::Connected) {
                ImGui::SetCursorPosX(rowStart + labelWidth);
                StatusText(Tone::Danger, g_setupError, statusWidth);
            }
            ImGui::PopID();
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

        float StateColumnWidth() {
            const float labelWidth = (std::max)({ImGui::CalcTextSize(StateLabel(MatchState::Live)).x, ImGui::CalcTextSize(StateLabel(MatchState::Stalled)).x, ImGui::CalcTextSize(StateLabel(MatchState::Starting)).x});
            return 18.0f + labelWidth;
        }

        struct Entry {
            const ReplayStreamCatalog::Match* match;
            MatchState state;
        };

        // Only show the current public list. Never keep rows from a stale relay
        // connection or a failed refresh available for playback.
        bool LiveEntries(ReplayStreamCatalog::Catalog& catalog, std::vector<Entry>& entries) {
            ReplayStreamCatalog::Refresh();
            catalog = ReplayStreamCatalog::GetCatalog();
            if (!ConnectionIsCurrent(catalog, ReplayRelay::GetConfig(Role::Watch)) || !catalog.error.empty()) return false;

            for (const auto& match : catalog.matches) {
                const MatchState state = StateOf(match);
                if (state != MatchState::Ended) entries.push_back({&match, state});
            }
            std::stable_sort(entries.begin(), entries.end(), [](const Entry& left, const Entry& right) { return left.state < right.state; });
            return true;
        }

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

        // Shows the current server, or asks for one. Returns whether Live has a
        // server to list.
        bool RenderWatchServer() {
            FinishWatchCheck();
            const std::string server = ReplayConnection::WatchServer();
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float iconWidth = ImGui::GetFrameHeight();
            if (!server.empty() && !g_changingWatchServer) {
                SingleLine("Server: " + server, Palette::TextMuted, 0.0f, (std::max)(1.0f, ImGui::GetContentRegionAvail().x - iconWidth - gap));
                ImGui::SameLine();
                if (UiWidgets::IconButton("ChangeWatchServer", UiWidgets::Icon::Edit, "Change server")) {
                    g_changingWatchServer = true;
                    g_watchError.clear();
                    g_watchFocus = true;
                }
                return true;
            }

            UiWidgets::Notice(Tone::Warning, "Only use servers you trust", "Streams run inside your game, so a harmful server could put your PC at risk.");
            const bool checking = ReplayConnection::WatchCheck().pending;
            const bool canCancel = !server.empty();
            const float buttonWidth = UiWidgets::ButtonWidth("Connect");
            const float fieldWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - buttonWidth - gap - (canCancel ? iconWidth + gap : 0.0f));
            ImGui::BeginDisabled(checking);
            if (g_watchFocus) {
                ImGui::SetKeyboardFocusHere();
                g_watchFocus = false;
            }
            const bool entered = UiWidgets::TextField("##WatchServer", "Server address, e.g. example.com", g_watchServer, sizeof(g_watchServer), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_EnterReturnsTrue, fieldWidth);
            DrawServerCompletion(g_watchServer);
            if (canCancel) {
                ImGui::SameLine();
                if (UiWidgets::IconButton("KeepWatchServer", UiWidgets::Icon::Close, "Keep the current server")) {
                    g_changingWatchServer = false;
                    g_watchError.clear();
                }
            }
            ImGui::SameLine();
            if (UiWidgets::Button("Connect", ImVec2(buttonWidth, 0.0f)) || entered) {
                ReplayConnection::ChooseWatchServer(g_watchServer);
                g_watchChecking = true;
                g_watchError.clear();
            }
            ImGui::EndDisabled();
            if (checking)
                UiWidgets::StatusLine(Tone::Info, "Checking server...", nullptr, true);
            else if (!g_watchError.empty())
                UiWidgets::StatusLine(Tone::Danger, g_watchError.c_str());
            return false;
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

        void RenderUnlock(const bool canWatch) {
            if (!g_unlockId) return;
            const auto state = ReplayStreamCatalog::GetUnlockState();
            const bool current = state.id == g_unlockId && g_unlockSubmitted;
            const bool pending = state.pending;
            if (current && !state.pending && state.succeeded) {
                ReplayStreamCatalog::Match match;
                if (canWatch && ReplayStreamCatalog::FindReady(g_unlockId, match)) {
                    const int id = g_unlockId;
                    ClearUnlock();
                    ReplayRuntime::RequestPlayStream(id);
                    return;
                }
                g_unlockSubmitted = false;
                g_unlockError = canWatch ? "The stream changed or ended. Select it again from the live list." : "Stream unlocked. Select Watch when you return to the lobby.";
            }

            const std::string title = "Password for stream " + std::to_string(g_unlockId);
            UiWidgets::SubHeader(title.c_str());
            const float buttonWidth = UiWidgets::ButtonWidth("Unlock");
            const float cancelWidth = ImGui::GetFrameHeight();
            const float inputWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x - buttonWidth - cancelWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f);
            ImGui::BeginDisabled(pending || !canWatch);
            if (g_unlockFocus) {
                ImGui::SetKeyboardFocusHere();
                g_unlockFocus = false;
            }
            const bool entered = UiWidgets::TextField("##UnlockStreamPassword", "Stream password", g_unlockPassword, sizeof(g_unlockPassword), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue, inputWidth);
            ImGui::SameLine();
            const bool clicked = UiWidgets::Button("Unlock", ImVec2(buttonWidth, 0.0f));
            if ((clicked || entered) && g_unlockPassword[0] != '\0') {
                ReplayStreamCatalog::Unlock(g_unlockId, g_unlockPassword);
                SecureZeroMemory(g_unlockPassword, sizeof(g_unlockPassword));
                g_unlockSubmitted = true;
                g_unlockError.clear();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (UiWidgets::IconButton("CancelUnlock", UiWidgets::Icon::Close, "Cancel password entry")) ClearUnlock();
            if (!g_unlockId) return;
            if (pending)
                UiWidgets::StatusLine(Tone::Info, current ? "Unlocking stream..." : "Finishing the previous unlock request...", nullptr, true);
            else if (!g_unlockError.empty())
                UiWidgets::Caption(g_unlockError.c_str());
            else if (current && !state.error.empty())
                UiWidgets::StatusLine(Tone::Danger, state.error.c_str());
        }

        // State | name | publisher | elapsed time or lock state | Watch.
        void RenderMatchRow(const ReplayStreamCatalog::Match& match, const MatchState state, const bool canWatch, const float stateWidth) {
            const float height = ImGui::GetFrameHeight();
            const float width = ImGui::GetContentRegionAvail().x;
            const float alpha = ImGui::GetStyle().Alpha;
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 maximum(origin.x + width, origin.y + height);
            const bool hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(origin, maximum);

            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (hovered) draw->AddRectFilled(ImVec2(origin.x - 6.0f, origin.y - 1.0f), ImVec2(maximum.x + 6.0f, maximum.y + 1.0f), UiColor::ScaleAlpha(Palette::BoxHover, alpha), OverlayMenuTheme::Metrics::ControlRounding);

            const ImU32 tone = UiWidgets::ToneColor(state == MatchState::Live ? Tone::Danger : Tone::Warning);
            const float textY = origin.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
            DrawStatusDot(ImVec2(origin.x + 8.0f, origin.y + height * 0.5f), tone, state == MatchState::Live);
            draw->AddText(ImVec2(origin.x + 18.0f, textY), UiColor::ScaleAlpha(tone, alpha), StateLabel(state));

            const float watchWidth = UiWidgets::ButtonWidth("Watch");
            const float textAreaWidth = (std::max)(1.0f, width - watchWidth - kRowGap);
            const std::string time = match.passwordRequired ? (match.unlocked ? "Unlocked" : "Locked") : (state == MatchState::Starting ? std::string{} : ReplayUiTheme::DurationLabel(static_cast<int>(match.seconds)));
            const float timeX = origin.x + textAreaWidth - 8.0f - ImGui::CalcTextSize(time.c_str()).x;
            const float nameX = origin.x + stateWidth + 12.0f;
            const float nameRight = time.empty() ? origin.x + textAreaWidth : timeX - 12.0f;
            const std::string displayName = match.passwordRequired && !match.unlocked ? match.name + " #" + std::to_string(match.id) : match.name;
            const std::string publisherName = StreamerMode::PlayerName(match.publisherName);
            const std::string publisher = publisherName.empty() ? "Publisher unknown" : "by " + publisherName;
            const float publisherWidth = (std::min)(ImGui::CalcTextSize(publisher.c_str()).x, (std::max)(1.0f, nameRight - nameX) * 0.42f);
            const float publisherX = nameRight - publisherWidth;
            const float titleRight = (std::max)(nameX, publisherX - kRowGap);
            const std::string name = Ellipsized(displayName, (std::max)(1.0f, titleRight - nameX));
            const std::string shownPublisher = Ellipsized(publisher, publisherWidth);
            draw->PushClipRect(ImVec2(nameX, origin.y), ImVec2(titleRight, maximum.y), true);
            draw->AddText(ImVec2(nameX, textY), UiColor::ScaleAlpha(Palette::Text, alpha), name.c_str());
            draw->PopClipRect();
            draw->PushClipRect(ImVec2(publisherX, origin.y), ImVec2(nameRight, maximum.y), true);
            draw->AddText(ImVec2(publisherX, textY), UiColor::ScaleAlpha(Palette::TextMuted, alpha), shownPublisher.c_str());
            draw->PopClipRect();
            if (!time.empty()) draw->AddText(ImVec2(timeX, textY), UiColor::ScaleAlpha(Palette::TextMuted, alpha), time.c_str());

            ImGui::Dummy(ImVec2(textAreaWidth, height));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                UiWidgets::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
                ImGui::TextUnformatted(displayName.c_str());
                const ImVec4 muted = ImGui::ColorConvertU32ToFloat4(Palette::TextMuted);
                ImGui::TextColored(muted, "Publisher: %s", publisherName.empty() ? "Unknown" : publisherName.c_str());
                ImGui::TextColored(muted, "Delay: %d seconds", match.delaySeconds);
                ImGui::PopTextWrapPos();
                UiWidgets::EndTooltip();
            }

            ImGui::SameLine(0.0f, kRowGap);
            const bool available = state != MatchState::Starting && canWatch;
            ImGui::BeginDisabled(!available);
            if (UiWidgets::Button("Watch", ImVec2(watchWidth, 0.0f))) Watch(match);
            ImGui::EndDisabled();
            if (!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
                if (state == MatchState::Starting)
                    UiWidgets::Tooltip(("Available after the stream's " + std::to_string(match.delaySeconds) + "-second delay.").c_str());
                else
                    UiWidgets::Tooltip("Available in the lobby while nothing is recording or playing.");
            }
        }
    } // namespace

    void RenderConnection(const ReplayRuntime::Snapshot& snapshot) {
        UiWidgets::SectionHeader("Live streaming", "Watch under Live, or connect a publisher key to stream your matches.");

        if (!g_setupOpen && !ReplayConnection::Connected() && !ReplayConnection::HasSavedKey()) {
            if (UiWidgets::Button("Publisher setup")) {
                g_setupOpen = true;
                g_setupFocus = true;
            }
            return;
        }

        g_setupOpen = true;
        RenderPublisherRow(StreamStatus(snapshot), ReplayPublisher::Active());
    }

    int LiveMatchCount() {
        ReplayStreamCatalog::Catalog catalog;
        std::vector<Entry> entries;
        return LiveEntries(catalog, entries) ? static_cast<int>(entries.size()) : -1;
    }

    void RenderLiveMatches(const ReplayRuntime::Snapshot& snapshot, const char* search) {
        if (!snapshot.streamMessage.empty()) UiWidgets::Caption(snapshot.streamMessage.c_str());
        if (!RenderWatchServer()) return;

        const bool canWatch = snapshot.mode == ReplayRuntime::Mode::Idle && !snapshot.liveMatch;
        RenderUnlock(canWatch);
        ReplayStreamCatalog::Catalog catalog;
        std::vector<Entry> entries;
        if (!LiveEntries(catalog, entries)) {
            if (catalog.error.empty())
                UiWidgets::StatusLine(Tone::Info, "Loading live matches...", nullptr, true);
            else
                UiWidgets::Notice(Tone::Warning, "Live matches unavailable", catalog.error.c_str());
            return;
        }
        if (entries.empty()) {
            UiWidgets::Notice(Tone::Neutral, "No live matches", "Streamed matches show up here.");
            return;
        }

        const float stateWidth = StateColumnWidth();
        int shown = 0;

        UiWidgets::BeginCard("LiveMatches", ImVec2(0.0f, (std::max)(1.0f, ImGui::GetContentRegionAvail().y)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(kRowGap, kRowGap));
        for (const Entry& entry : entries) {
            if (!ReplayUiTheme::MatchesSearch(entry.match->name, search) && !ReplayUiTheme::MatchesSearch(entry.match->publisherName, search)) continue;
            ImGui::PushID(entry.match->id);
            RenderMatchRow(*entry.match, entry.state, canWatch, stateWidth);
            ImGui::PopID();
            ++shown;
        }
        if (shown == 0) UiWidgets::Caption("No live match matches the search.");
        ImGui::PopStyleVar();
        UiWidgets::EndCard();
    }
} // namespace ReplaySpectatePanel
