#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::AmmoHud {
    // The native HUD reads ammo from the local device, which a spectator has
    // none of; paint the viewed pawn's replicated ammo instead, including
    // after the reticle update queues its fades.
    const HookGroup& Group();
} // namespace ReplayCompat::AmmoHud
