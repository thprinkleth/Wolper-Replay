#pragma once

#include "SDK.hpp"

namespace ReplayAmmo {
    struct Snapshot {
        int current = 0;
        int maximum = 0; // Native maximum, otherwise the match's observed peak; zero if unknown.
        bool available = false;
    };

    // Read on the game thread; device actors are normally absent for remote pawns.
    Snapshot Read(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo);
    // Learn roster ammo without changing the viewed pawn's flash-event cursor.
    void Observe(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo);
    // Camera changes and seeks discard event timing but retain match peaks.
    void ResetSampling() noexcept;
    // Called when the playback session starts/ends, not when changing targets.
    void Reset() noexcept;
} // namespace ReplayAmmo
