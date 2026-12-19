#pragma once

// The engine marks a sound emitter registered before Wwise's audio thread
// registers it, and Wwise drops the registration while its default pool is
// full. Such an emitter stays silent for good: playback that loads many
// champions at once loses whole players this way.
namespace ReplayCompat::AudioEmitters {
    // Registers every lost emitter again once the pool has room. Game thread.
    void RestoreLost();
} // namespace ReplayCompat::AudioEmitters
