#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::RecordingAbilityTimers {
    // Talents acquired after DEMOREC can miss the HUD's timer-slot
    // registration; supply the casting-bar writer the complete slot list.
    const HookGroup& Group();
} // namespace ReplayCompat::RecordingAbilityTimers
