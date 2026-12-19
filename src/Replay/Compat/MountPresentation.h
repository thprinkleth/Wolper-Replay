#pragma once

#include "SDK.hpp"

// Mount state replicates without the RepNotify that creates or removes the
// local presentation. Playback tracks every participant and uses the native
// creation and dismount paths once the mount's assets are loaded.
namespace ReplayCompat::MountPresentation {
    // Marks every tracked pawn unseen; Repair marks the ones still present.
    void BeginRefresh();
    void Repair(ATgPawn* pawn, ATgRepInfo_Player* playerInfo);
    // Forgets pawns that were not repaired since BeginRefresh.
    void EndRefresh();

    // Forces a full component scan on the next refresh, as after a seek.
    void RequestFullInspection();
    void Reset();
} // namespace ReplayCompat::MountPresentation
