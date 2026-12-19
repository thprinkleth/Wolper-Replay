#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::LiveCombatFeedback {
    // Scans the control-bunch and combat-message targets; part of the
    // mandatory signature set.
    bool ResolveTargets();

    // Starting a demo reroutes combat messages and zeroes the local player id;
    // keep the live player's damage numbers working while recording.
    const HookGroup& Group();
    // Enables the native damage, crit and healing filters that the combat HUD
    // applies to demo clients, for recording and playback alike.
    const HookGroup& HudGroup();

    bool EnsureCombatPlayerId(void* playerController);
} // namespace ReplayCompat::LiveCombatFeedback
