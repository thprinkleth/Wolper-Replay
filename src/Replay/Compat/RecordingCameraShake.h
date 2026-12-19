#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::RecordingCameraShake {
    // Camera-shake cleanup walks ControllerList, where DEMOREC puts its
    // spectator first; point those two lookups at the live controller.
    const HookGroup& Group();
} // namespace ReplayCompat::RecordingCameraShake
