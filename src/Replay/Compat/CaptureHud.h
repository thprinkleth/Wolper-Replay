#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::CaptureHud {
    // Lets the native siege HUD paint capture progress for a demo spectator
    // that has no cached task-force player of its own.
    const HookGroup& Group();
} // namespace ReplayCompat::CaptureHud
