#pragma once

#include <cstdint>

#include "SDK.hpp"

namespace ReplayCompat::SpectatorState {
    struct ViewRotation {
        std::int32_t pitch = 0;
        std::int32_t yaw = 0;
    };

    bool ResolveHealth(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerReplicationInfo, int* health, int* healthMax);

    ViewRotation ResolveViewRotation(void* pawn);

    void ClearSnapshots();
} // namespace ReplayCompat::SpectatorState
