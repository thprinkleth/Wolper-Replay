#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PawnBoneMaps {
    // Replay mesh setup can tick a parent mesh before a child rebuilt its
    // transient ParentBoneMap; rebuild it before the native collector reads it.
    const HookGroup& Group();
} // namespace ReplayCompat::PawnBoneMaps
