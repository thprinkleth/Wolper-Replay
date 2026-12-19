#pragma once

#include <cstdint>
#include <vector>

#include "SDK.hpp"

// Read-only views of Wwise's state. Game thread only.
namespace ReplayCompat::WwiseStats {
    struct PoolUsage {
        std::uint32_t used = 0;
        std::uint32_t reserved = 0;
    };

    // Wwise's default pool, which holds every loaded bank and every
    // registered emitter. A full pool silences every new emitter and sound.
    bool DefaultPool(PoolUsage& usage);

    struct Emitters {
        // AkComponents the engine believes Wwise registered.
        int engine = 0;
        // Emitters Wwise knows, and those of them playing something.
        int known = 0;
        int active = 0;
    };

    bool CountEmitters(Emitters& emitters);

    // AkComponents the engine believes registered that Wwise does not know:
    // registrations queued since Wwise last rendered, and dropped ones, which
    // also drop every sound posted on the component.
    bool FindUnknownEmitters(std::vector<SDK::UAkComponent*>& unknown);
} // namespace ReplayCompat::WwiseStats
