#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PawnMaterials {
    // Checkpoint restores leave null entries in the pawn's replacement
    // material caches that the native parameter setter dereferences.
    const HookGroup& Group();
} // namespace ReplayCompat::PawnMaterials
