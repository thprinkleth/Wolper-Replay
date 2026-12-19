#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace SDK {
    class ADecalManager;
}

namespace ReplayCompat::DecalPools {
    // Checkpoint restores leave null components in the decal manager's pools,
    // which native reuse dereferences unchecked.
    const HookGroup& Group();

    void Repair(SDK::ADecalManager* manager);
} // namespace ReplayCompat::DecalPools
