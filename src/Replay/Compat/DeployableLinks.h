#pragma once

namespace SDK {
    class AWorldInfo;
}

namespace ReplayCompat::DeployableLinks {
    // Playback only. Repairs the game's deployable bookkeeping that a demo
    // leaves inconsistent: destroyed projectile blockers and missing links
    // between a deployable and its TgRepInfo_Deployable.
    void Repair(SDK::AWorldInfo* world);
} // namespace ReplayCompat::DeployableLinks
