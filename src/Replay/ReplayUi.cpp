#include "ReplayUi.h"

#include <algorithm>
#include <atomic>
#include <iterator>

#include "ext/imgui/imgui.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayCatalog.h"
#include "src/Replay/Ui/ReplayLibraryPanel.h"
#include "src/Replay/Ui/ReplayPlaybackPanel.h"
#include "src/Replay/Ui/ReplayRecorderPanel.h"
#include "src/Replay/Ui/ReplaySpectatePanel.h"
#include "src/Replay/Ui/ReplaySpectatorKeys.h"
#include "src/Replay/Ui/ReplayStatusPanel.h"
#include "src/Runtime/ProductUiSupport.h"

namespace {
    enum View {
        ReplaysView,
        KeysView,
    };

    bool g_catalogRequested = false;
    int g_view = ReplaysView;

    // The list, with recording, watching and streaming beside it. True when a
    // replay was opened.
    bool RenderReplays(const ReplayRuntime::Snapshot& snapshot) {
        const UiWidgets::Grid grid = UiWidgets::PageGrid();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const bool beside = grid.columns > 1;
        const float listWidth = beside ? grid.Span(grid.columns - 1) : width;
        const float room = UiWidgets::PageRoom();

        bool opened = false;
        float bottom = origin.y;
        if (!UiWidgets::ReadingForSearch()) {
            UiWidgets::BeginRegion(origin, listWidth);
            opened = ReplayLibraryPanel::Render(snapshot, grid.column, room);
            bottom = UiWidgets::EndRegion();
        }

        UiWidgets::BeginRegion(beside ? ImVec2(origin.x + listWidth + grid.gap, origin.y) : ImVec2(origin.x, bottom + grid.gap), beside ? grid.column : width);
        ReplayRecorderPanel::RenderRecording(snapshot);
        ReplayRecorderPanel::RenderWatching();
        ReplaySpectatePanel::RenderPublishing(snapshot);
        ReplayRecorderPanel::RenderPasswordPrompt(snapshot);
        bottom = (std::max)(origin.y + room, UiWidgets::EndRegion());
        ImGui::Dummy(ImVec2(width, bottom - origin.y));
        return opened;
    }

    void RenderKeys() {
        UiWidgets::BeginGroups();
        UiWidgets::BeginRings("Replay");
        ReplaySpectatorKeys::RenderRecordKey();
        ReplaySpectatorKeys::RenderPlayerKeys();
        UiWidgets::EndRings();
        ReplaySpectatorKeys::RenderCameraKeys();
        UiWidgets::EndGroups();
    }
} // namespace

namespace ReplayUi {
    std::uint32_t __cdecl RenderTab(ImGuiContext* context, const int accent, ImGuiMemAllocFunc allocate, ImGuiMemFreeFunc free, void* userData) {
        if (!context) return 0;
        ProductUiSupport::ImGuiHostContext host(context, accent, allocate, free, userData);
        ImGui::PushID("Replay");

        if (!g_catalogRequested) {
            g_catalogRequested = true;
            ReplayCatalog::Refresh();
        }
        const ReplayRuntime::Snapshot snapshot = ReplayRuntime::GetSnapshot();

        bool closeMenu = false;
        if (snapshot.mode == ReplayRuntime::Mode::Playback) {
            // The keys stand on the page of the replay being watched.
            UiWidgets::PageHeader("Replay");
            ReplayPlaybackPanel::RenderPage(snapshot);
        } else {
            static constexpr const char* kViews[] = {"Replays", "Keys"};
            UiWidgets::PageHeader("Replay", kViews, static_cast<int>(std::size(kViews)), &g_view);
            if (g_view == KeysView)
                RenderKeys();
            else
                closeMenu = RenderReplays(snapshot);
        }

        ImGui::PopID();
        return ProductUiSupport::RebindResult() | (closeMenu ? ProductExtension::CloseMenu : 0u);
    }

    void __cdecl RenderOverlay(ImGuiContext* context, ImGuiMemAllocFunc allocate, ImGuiMemFreeFunc free, void* userData, bool) {
        if (!context) return;
        ProductUiSupport::ImGuiHostContext host(context, allocate, free, userData);

        const bool quickControlsVisible = ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire);
        if (quickControlsVisible) {
            ImGui::GetIO().MouseDrawCursor = true;
            ReplayPlaybackPanel::RenderQuickControls(ReplayRuntime::GetSnapshot());
        }

        if (!ReplayProduct::state.showStatus) return;
        const ReplayRuntime::OverlaySnapshot snapshot = ReplayRuntime::GetOverlaySnapshot();
        if (snapshot.mode != ReplayRuntime::Mode::Recording && snapshot.mode != ReplayRuntime::Mode::Playback) {
            return;
        }
        if (quickControlsVisible && snapshot.mode == ReplayRuntime::Mode::Playback) return;

        ReplayStatusPanel::RenderOverlay(snapshot);
    }

    std::uint32_t __cdecl RenderKeybinds(ImGuiContext* context, const int accent, ImGuiMemAllocFunc allocate, ImGuiMemFreeFunc free, void* userData) {
        if (!context) return 0;
        ProductUiSupport::ImGuiHostContext host(context, accent, allocate, free, userData);
        ImGui::PushID("ReplayBinds");

        UiWidgets::BeginRings("Replay");
        UiWidgets::RingKey("ReplayRecord", "Start or stop recording", ReplayProduct::state.recordKey);
        UiWidgets::RingKey("ReplayClip", "Start or end a clip", ReplayProduct::state.clipKey);
        UiWidgets::RingKey("ReplayRecentClip", "Save the last 30 seconds as a clip", ReplayProduct::state.recentClipKey);
        UiWidgets::RingKey("ReplayQuickControls", "Player menu", ReplayProduct::state.quickControlsKey, "Opens the player picker over the game.");
        UiWidgets::EndRings();

        ImGui::PopID();
        return ProductUiSupport::RebindResult();
    }

    void __cdecl DrawGlyph(ImDrawList* draw, const ImVec2 center, const float size, const ImU32 color) {
        if (!draw) return;

        const ImVec2 minimum(center.x - size * 0.82f, center.y - size * 0.62f);
        const ImVec2 maximum(center.x + size * 0.82f, center.y + size * 0.62f);
        draw->AddRect(minimum, maximum, color, size * 0.12f, 0, 2.0f);

        const ImVec2 topLeft(center.x - size * 0.20f, center.y - size * 0.34f);
        const ImVec2 bottomLeft(center.x - size * 0.20f, center.y + size * 0.34f);
        const ImVec2 tip(center.x + size * 0.38f, center.y);
        draw->AddTriangleFilled(topLeft, bottomLeft, tip, color);
    }
} // namespace ReplayUi
