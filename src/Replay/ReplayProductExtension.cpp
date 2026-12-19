#include "ReplayProductExtension.h"

#include "src/Replay/ReplayInput.h"
#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/ReplayUi.h"
#include "src/Settings/Settings.h"
#include "src/Runtime/BuildConfig.h"
#include "src/Runtime/ProductExtension.h"
#include "src/Runtime/ProductRuntimeContext.h"
#include "src/State/OverlayState.h"

namespace {

    void OnFrameUpdate(const ProductFrameUpdate* frame) {
        ProductRuntimeContext::Update update;
        if (!ProductRuntimeContext::BeginUpdate(*frame, &update)) {
            return;
        }

        if (ProductRuntimeContext::ConsumeMenuClosed()) SaveSettings();
        if (update.sessionEnded) {
            ReplayRuntime::ResetSession();
            ReplayInput::Reset();
        }
        ReplayInput::Update(update.foreground, update.menuOpen);
    }

    void GameTick() {
        ReplayRuntime::OnGameTick();
    }

    bool ShouldRenderOverlay() {
        return (ReplayProduct::state.showStatus && ReplayRuntime::IsActive()) || ReplayInput::IsQuickControlsVisible();
    }

    bool ShouldCaptureInput() {
        return ReplayInput::IsQuickControlsVisible() || (overlayState.menuOpen.load(std::memory_order_acquire) && ReplayRuntime::IsPlaying());
    }

    const ProductExtensionApi kApi{
        .structSize = sizeof(ProductExtensionApi),
        .apiVersion = ProductExtension::ApiVersion,
        .productFlag = BuildConfig::ProductFlag,
        .tabId = BuildConfig::ProductTab,
        .tabLabel = "Replay",
        .drawRailGlyph = ReplayUi::DrawGlyph,
        .isReady = ProductRuntimeContext::IsReady,
        .onFrameUpdate = OnFrameUpdate,
        .onGameTick = GameTick,
        .shouldRenderOverlay = ShouldRenderOverlay,
        .shouldCaptureInput = ShouldCaptureInput,
        .renderOverlay = ReplayUi::RenderOverlay,
        .renderTab = ReplayUi::RenderTab,
        .renderKeybinds = ReplayUi::RenderKeybinds,
    };
} // namespace

namespace ReplayProduct {
    void RegisterExtension() {
        RegisterSettings();
        ProductExtension::RegisterBuiltIn(&kApi);
    }
} // namespace ReplayProduct
