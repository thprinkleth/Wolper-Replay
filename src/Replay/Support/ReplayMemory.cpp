#include "src/Replay/Support/ReplayMemory.h"

#include <windows.h>

namespace {
    thread_local ReadableMemory::RegionCache* t_regions = nullptr;

    bool IsExecutableProtection(const DWORD protection) noexcept {
        switch (protection & 0xffu) {
            case PAGE_EXECUTE:
            case PAGE_EXECUTE_READ:
            case PAGE_EXECUTE_READWRITE:
            case PAGE_EXECUTE_WRITECOPY:
                return true;
            default:
                return false;
        }
    }

    bool QueryCommittedRegion(const void* address, MEMORY_BASIC_INFORMATION* region) noexcept {
        return VirtualQuery(address, region, sizeof(*region)) == sizeof(*region) && region->State == MEM_COMMIT && (region->Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0;
    }
} // namespace

namespace ReplayMemory {
    RegionScope::RegionScope() noexcept : owner_(t_regions == nullptr) {
        if (owner_) t_regions = &cache_;
    }

    RegionScope::~RegionScope() {
        if (owner_) t_regions = nullptr;
    }

    bool IsReadable(const void* address, const std::size_t size) noexcept {
        if (t_regions) return t_regions->IsReadable(address, size);
        ReadableMemory::RegionCache uncached;
        return uncached.IsReadable(address, size);
    }

    bool IsExecutable(const void* address) noexcept {
        if (!address) return false;

        MEMORY_BASIC_INFORMATION region{};
        return QueryCommittedRegion(address, &region) && IsExecutableProtection(region.Protect);
    }
} // namespace ReplayMemory
