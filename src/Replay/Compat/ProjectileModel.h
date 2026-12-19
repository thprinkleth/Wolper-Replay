#pragma once

#include "SDK.hpp"

namespace ReplayCompat::Projectile {
    enum class Event {
        Other,
        Spawned,
        Destroyed,
        TornOff,
        HitWall,
        Touch,
        Explosion,
    };

    Event Classify(const void* function);

    bool IsTerminalImpactFunction(const void* function);

    void PrepareClassificationCache();

    bool Is(void* actor);

    bool HasExploded(void* projectile);
    bool IsShutDown(void* projectile);
    unsigned int TerminalState(void* projectile);

    bool IsFreeGrenade(void* projectile);
    bool FreeGrenadeExplodesOnTouch(void* projectile);

    SDK::UFunction* ResolveShutDown(SDK::UClass* projectileClass);
    SDK::UFunction* ResolveCleanUpExploded(SDK::UClass* projectileClass);

    void ResetFunctionCaches();
} // namespace ReplayCompat::Projectile
