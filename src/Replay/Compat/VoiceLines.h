#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::VoiceLines {
    // A viewer that never signed in has no account voice packs, so champion
    // voice lines resolve to the announcer and stay silent. Playback names the
    // champion's own voice instead.
    const HookGroup& Group();
} // namespace ReplayCompat::VoiceLines
