#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PlaybackUltimateIcon {
    // A charged ultimate is shaded unless the viewed pawn's slot-2 device can
    // fire; a demo has no such device, so show the ready state instead.
    const HookGroup& Group();
} // namespace ReplayCompat::PlaybackUltimateIcon
