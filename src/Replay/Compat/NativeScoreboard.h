#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::NativeScoreboard {
    // Fills scoreboard rows the demo's incomplete task-force lists omit and
    // resolves recorded loadout cards from resident UI data items.
    const HookGroup& Group();
} // namespace ReplayCompat::NativeScoreboard
