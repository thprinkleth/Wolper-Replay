#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::PackageStandIns {
    // A demo lists every package its recorder had loaded, including ones only
    // a mod provides; give a missing package an empty stand-in, and match
    // loading art that a mod changed on either side to this game's, so the
    // map load does not send the viewer back to the lobby.
    const HookGroup& Group();
} // namespace ReplayCompat::PackageStandIns
