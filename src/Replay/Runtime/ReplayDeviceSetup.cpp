#include "src/Replay/Runtime/ReplayDeviceSetup.h"

#include <cstddef>
#include <cstdint>

#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayDeviceSetup {
    bool ReadFireModeProperty(const void* setup, const int modeIndex, const int propertyId, float* value) {
        using namespace ReplayCompat;
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
        if (!setup || !value || modeIndex < 0 || !ReplayMemory::ReadField(setup, kDeviceSetupModesBeginOffset, &begin) || !ReplayMemory::ReadField(setup, kDeviceSetupModesEndOffset, &end) || !begin || end < begin || (end - begin) % sizeof(void*) != 0 || (end - begin) / sizeof(void*) > kSetupMaximumFireModes || static_cast<std::size_t>(modeIndex) >= (end - begin) / sizeof(void*)) return false;

        const void* mode = nullptr;
        if (!ReplayMemory::ReadField(reinterpret_cast<const void*>(begin), modeIndex * sizeof(void*), &mode)) return false;
        const void* head = nullptr;
        const void* node = nullptr;
        if (!ReplayMemory::ReadField(mode, kFireModePropertiesOffset, &head) || !ReplayMemory::ReadField(head, kSetupPropertyParentOffset, &node)) return false;

        // MSVC's asset-manager property tree, not the engine's TMap layout.
        for (int depth = 0; node && node != head && depth < kSetupMaximumPropertyDepth; ++depth) {
            int property = 0;
            if (!ReplayMemory::ReadField(node, kSetupPropertyIdOffset, &property)) return false;
            if (property == propertyId) return ReplayMemory::ReadField(node, kSetupPropertyValueOffset, value);
            if (!ReplayMemory::ReadField(node, property < propertyId ? kSetupPropertyRightOffset : kSetupPropertyLeftOffset, &node)) return false;
        }
        return false;
    }
} // namespace ReplayDeviceSetup
