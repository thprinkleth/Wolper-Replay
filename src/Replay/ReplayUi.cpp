#include "ReplayUi.h"

#include <algorithm>
#include <atomic>

#include "ext/imgui/imgui.h"
#include "src/Game/GameContext.h"
#include "src/Overlay/OverlayMenuTheme.h"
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
#include "src/Replay/Ui/ReplayUiTheme.h"
#include "src/Runtime/ProductUiSupport.h"

namespace {
    constexpr float kColumnGap = 0.0f;
    constexpr float kColumnAnimationPadding = 8.0f;
    constexpr float kLeftColumnShare = 0.46f;

    struct TabState {
        bool catalogRequested = false;
        float bottomBlockHeight = 96.0f;
    };

    TabState g_tab;

    bool BeginWorkspaceColumn(const char* id, const ImVec2 size, const ImGuiWindowFlags flags) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kColumnAnimationPadding, 0.0f));
        UiWidgets::PrepareSmoothScroll(id);
        const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding, flags);
        UiWidgets::FinishSmoothScroll();
        ImGui::PopStyleVar();
        return visible;
    }

    // Live streaming keys above the status card, measured so the block can sit
    // at the bottom of the column.
    void RenderMeasuredBottomBlock(const ReplayRuntime::Snapshot& snapshot) {
        const float start = ImGui::GetCursorPosY();
        ReplaySpectatePanel::RenderConnection(snapshot);
        ReplayStatusPanel::RenderCard(snapshot);
        const float measuredHeight = ImGui::GetCursorPosY() - start;
        if (measuredHeight > 0.0f) g_tab.bottomBlockHeight = measuredHeight;
    }

    void RenderBottomAnchoredBlock(const ReplayRuntime::Snapshot& snapshot) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float afterSettings = ImGui::GetCursorPosY() + style.ItemSpacing.y;
        const float bottomAligned = ImGui::GetWindowContentRegionMax().y - g_tab.bottomBlockHeight;
        ImGui::SetCursorPosY((std::max)(afterSettings, bottomAligned));

        RenderMeasuredBottomBlock(snapshot);
    }

    void RenderOutOfGameReferenceAndBottomBlock(const ReplayRuntime::Snapshot& snapshot) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float availableHeight = ImGui::GetContentRegionAvail().y;
        const float bottomReserve = (std::max)(g_tab.bottomBlockHeight, ImGui::GetFrameHeight() * 3.0f);
        const float referenceHeight = (std::max)(1.0f, availableHeight - bottomReserve - style.ItemSpacing.y);

        if (UiWidgets::BeginCard("ReplaySpectatorReference", ImVec2(0.0f, referenceHeight))) {
            ReplaySpectatorKeys::Render();
        }
        UiWidgets::EndCard();

        RenderMeasuredBottomBlock(snapshot);
    }

    bool RenderRecordingWorkspace(const ReplayRuntime::Snapshot& snapshot) {
        const float availableWidth = ImGui::GetContentRegionAvail().x;
        // Leave room for the menu's trailing spacer and the gap after EndChild.
        const float bottomReserve = OverlayMenuTheme::Metrics::PageBottomSpacing + ImGui::GetStyle().ItemSpacing.y;
        const float columnHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y - bottomReserve);
        const float usableWidth = (availableWidth > kColumnGap) ? availableWidth - kColumnGap : availableWidth;
        const float leftWidth = usableWidth * kLeftColumnShare;

        if (BeginWorkspaceColumn("ReplayLeftColumn", ImVec2(leftWidth, columnHeight), ImGuiWindowFlags_NoBackground)) {
            ReplayRecorderPanel::RenderSettings();
            if (GameContext::isInGame.load(std::memory_order_acquire)) {
                ReplaySpectatorKeys::Render();
                RenderBottomAnchoredBlock(snapshot);
            } else {
                RenderOutOfGameReferenceAndBottomBlock(snapshot);
            }
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, kColumnGap);
        bool closeMenu = false;
        if (BeginWorkspaceColumn("ReplayRightColumn", ImVec2(0.0f, columnHeight), ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ReplayRecorderPanel::RenderNextRecording(snapshot);
            closeMenu = ReplayLibraryPanel::Render(snapshot, 0.0f);
        }
        ImGui::EndChild();
        return closeMenu;
    }
} // namespace

namespace ReplayUi {
    std::uint32_t __cdecl RenderTab(ImGuiContext* context, const int accent, ImGuiMemAllocFunc allocate, ImGuiMemFreeFunc free, void* userData) {
        if (!context) return 0;
        ProductUiSupport::ImGuiHostContext host(context, accent, allocate, free, userData);
        ImGui::PushID("Replay");

        if (!g_tab.catalogRequested) {
            g_tab.catalogRequested = true;
            ReplayCatalog::Refresh();
        }
        const ReplayRuntime::Snapshot snapshot = ReplayRuntime::GetSnapshot();
        UiWidgets::PageHeader("Replay", "Record matches and watch them again.");

        bool closeMenu = false;
        if (snapshot.mode == ReplayRuntime::Mode::Playback) {
            ReplayPlaybackPanel::RenderPage(snapshot);
        } else {
            closeMenu = RenderRecordingWorkspace(snapshot);
        }

        ImGui::PopID();
        return ProductExtension::Rendered | (closeMenu ? ProductExtension::CloseMenu : 0);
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
