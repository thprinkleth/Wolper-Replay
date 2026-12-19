#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace SDK {
    class ACamera;
    class UFunction;
} // namespace SDK

namespace ReplayCompat::CameraOwnership {
    // Checkpoint restores clear a camera's controller links while the native
    // view-target check still dereferences them.
    const HookGroup& Group();

    // Restores the owner links from a live controller that references this
    // exact camera; false for an orphan.
    bool Repair(SDK::ACamera* camera);
    // False when an orphan camera's Tick must not run.
    bool BeforeScript(void* object, const SDK::UFunction* function);
} // namespace ReplayCompat::CameraOwnership
