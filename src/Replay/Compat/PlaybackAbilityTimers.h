#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PlaybackAbilityTimers {
    // Other players have no devices in a demo, so their skill timer bars are
    // rebuilt from the device form's fire time and the setup's timer type.
    const HookGroup& Group();
} // namespace ReplayCompat::PlaybackAbilityTimers
