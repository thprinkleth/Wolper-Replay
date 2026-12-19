#pragma once

#include "SDK.hpp"
#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PawnPresentation {
    // Precaches a pawn's champion assets before the native device setup runs.
    const HookGroup& Group();

    // Reattaches or rebuilds the viewed pawn's first-person weapon after seeks.
    void MaintainFirstPersonWeapon(SDK::ATgPawn* pawn);
    // Rebuilds any pawn's weapon actor that a checkpoint restore emptied.
    void MaintainWeapon(SDK::ATgPawn* pawn);
    // Drops animation-node and camera-callback references whose owners were
    // destroyed before the script that would dereference them runs.
    void BeforeScript(void* object, const SDK::UFunction* function);
} // namespace ReplayCompat::PawnPresentation
