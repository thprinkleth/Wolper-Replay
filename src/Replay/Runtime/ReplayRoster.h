#pragma once

#include <vector>

#include <windows.h>

#include "SDK.hpp"
#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/Runtime/ReplayAmmo.h"

// Who can be watched and which seat they hold. Seats are assigned once both
// teams are known and survive death, respawn and PRI replacement, so the
// spectator picker never reorders during playback.
namespace ReplayRoster {
    inline constexpr int kDefaultRows = 5;

    void Clear();
    void PrepareForSeek();

    void Refresh(AWorldInfo* world, ULONGLONG now);
    void EnsureBuilt(AWorldInfo* world, ULONGLONG now);

    // Column-major seats for the UI.
    std::vector<ReplayRuntime::SpectatorTarget> Targets();
    int Rows();
    int ActiveIndex();

    ReplayRuntime::SpectatedHud Hud(ATgDemoRecSpectator* demoController);
    ReplayAmmo::Snapshot Ammo(ATgDemoRecSpectator* demoController);

    bool ApplyTarget(ATgDemoRecSpectator* demoController, int index);
    bool CycleTarget(ATgDemoRecSpectator* demoController, bool reverse);
    // Reattaches the camera to the selected player's new body after a respawn
    // when enabled; always clears a selection the viewer detached from.
    bool MaintainAttachedTarget(ATgDemoRecSpectator* demoController, bool enabled);
    void BeforeCameraScript(void* object, const UFunction* function);
    bool IsFollowCameraMode(ESpectatorCameraMode mode);
} // namespace ReplayRoster
