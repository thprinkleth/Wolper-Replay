#pragma once

#include "SDK.hpp"

namespace ReplaySpectatorHud {
    void UpdateAmmo(UUIHudCenter* center);
    void BeforeViewportPostRender(ATgDemoRecSpectator* demoController);
    void AfterViewportPostRender(ATgDemoRecSpectator* demoController);
    void Reset() noexcept;
} // namespace ReplaySpectatorHud
