#pragma once

#include "SDK.hpp"
#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::LanePusherSync {
    // Playback only. Call after a lane pusher script event has been dispatched.
    void AfterScript(void* object, const SDK::UFunction* function);

    // Skips spline physics while a demo leaves the pusher on a spline without a
    // segment ahead, which the native move dereferences as null.
    const HookGroup& MoveGroup();
} // namespace ReplayCompat::LanePusherSync
