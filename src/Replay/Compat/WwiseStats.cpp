#include "src/Replay/Compat/WwiseStats.h"

#include <cstddef>
#include <vector>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::WwiseStats {
    namespace {
        // AK::MemoryMgr::PoolStats (Wwise 2016.2).
        struct PoolStats {
            std::uint32_t reserved = 0;
            std::uint32_t used = 0;
            std::uint32_t maximumFreeBlock = 0;
            std::uint32_t allocations = 0;
            std::uint32_t frees = 0;
            std::uint32_t peakUsed = 0;
        };

        struct PoolApi {
            int (*getStats)(int poolId, PoolStats* stats) = nullptr;
            const int* defaultPoolId = nullptr;
        };

        struct Registry {
            CRITICAL_SECTION* lock = nullptr;
            void* const* manager = nullptr;
        };

        class CriticalSectionLock {
        public:
            explicit CriticalSectionLock(CRITICAL_SECTION* section) : section_(section) {
                EnterCriticalSection(section_);
            }
            ~CriticalSectionLock() {
                LeaveCriticalSection(section_);
            }
            CriticalSectionLock(const CriticalSectionLock&) = delete;
            CriticalSectionLock& operator=(const CriticalSectionLock&) = delete;

        private:
            CRITICAL_SECTION* section_;
        };

        constexpr int kAkSuccess = 1;
        // Bounds for a map or array that does not have this build's layout.
        constexpr std::uint32_t kMaximumBuckets = 1u << 20;
        constexpr int kMaximumEmitters = 1 << 20;

        PoolApi ResolvePool() {
            const HMODULE game = GetModuleHandleW(L"Paladins.exe");
            PoolApi pool;
            if (!game) return pool;
            pool.getStats = reinterpret_cast<decltype(pool.getStats)>(GetProcAddress(game, kAudioPoolStatsExport));
            pool.defaultPoolId = reinterpret_cast<const int*>(GetProcAddress(game, kAudioDefaultPoolIdExport));
            if (!pool.getStats || !pool.defaultPoolId) {
                DebugLog::Print("replay audio pool check unavailable: Wwise export missing");
                return {};
            }
            return pool;
        }

        bool MatchesAt(const std::uint8_t* code, const char* pattern) {
            const std::vector<int> bytes = ModuleScanner::ParsePattern(pattern);
            if (bytes.empty() || !ReplayMemory::IsReadable(code, bytes.size())) return false;
            for (std::size_t index = 0; index < bytes.size(); ++index) {
                if (bytes[index] >= 0 && code[index] != bytes[index]) return false;
            }
            return true;
        }

        Registry ResolveRegistry() {
            const HMODULE game = GetModuleHandleW(L"Paladins.exe");
            const auto* const code = game ? reinterpret_cast<const std::uint8_t*>(GetProcAddress(game, kActiveAudioObjectsExport)) : nullptr;
            if (!code || !MatchesAt(code, kActiveAudioObjectsPrologue)) {
                DebugLog::Print("replay sound check: Wwise emitter registry unavailable");
                return {};
            }
            auto* const lock = RelativeAddress::ResolveRipRelativeTarget<CRITICAL_SECTION*>(code + kActiveAudioObjectsLockOffset);
            auto* const manager = RelativeAddress::ResolveRipRelativeTarget<void* const*>(code + kActiveAudioObjectsRegistryOffset);
            if (!ReplayMemory::IsReadable(lock, sizeof(CRITICAL_SECTION)) || !ReplayMemory::IsReadable(manager, sizeof(void*))) return {};
            return {lock, manager};
        }

        const Registry& EmitterRegistry() {
            static const Registry registry = ResolveRegistry();
            return registry;
        }

        struct Buckets {
            void* const* data = nullptr;
            std::uint32_t count = 0;
        };

        // Under the registry lock.
        bool ReadBuckets(const Registry& registry, Buckets& buckets) {
            const void* const manager = *registry.manager;
            if (!ReplayMemory::ReadField(manager, kAudioRegistryBucketsOffset, &buckets.data) || !ReplayMemory::ReadField(manager, kAudioRegistryBucketCountOffset, &buckets.count)) return false;
            return buckets.count <= kMaximumBuckets && (!buckets.count || ReplayMemory::IsReadable(buckets.data, buckets.count * sizeof(void*)));
        }

        // Under the registry lock. A node that cannot be read counts as a match.
        bool IsKnown(const Buckets& buckets, const std::uint64_t id) {
            if (!buckets.count) return false;
            const void* node = buckets.data[(id & 0xffffffffu) % buckets.count];
            for (int step = 0; node && step < kMaximumEmitters; ++step, node = *static_cast<const void* const*>(node)) {
                std::uint64_t nodeId = 0;
                if (!ReplayMemory::ReadField(node, kAudioRegistryNodeIdOffset, &nodeId) || nodeId == id) return true;
            }
            return false;
        }

        bool CountKnown(Emitters& emitters) {
            const Registry& registry = EmitterRegistry();
            if (!registry.lock) return false;

            ReplayMemory::RegionScope regions;
            const CriticalSectionLock lock(registry.lock);
            Buckets buckets;
            if (!ReadBuckets(registry, buckets)) return false;

            for (std::uint32_t bucket = 0; bucket < buckets.count; ++bucket) {
                for (const void* node = buckets.data[bucket]; node; node = *static_cast<const void* const*>(node)) {
                    const void* object = nullptr;
                    if (emitters.known >= kMaximumEmitters || !ReplayMemory::ReadField(node, kAudioRegistryNodeObjectOffset, &object)) return false;
                    ++emitters.known;
                    std::uint32_t references = 0;
                    if (ReplayMemory::ReadField(object, kAudioRegisteredObjectReferencesOffset, &references) && (references & kAudioRegisteredObjectReferenceMask) > 1) ++emitters.active;
                }
            }
            return true;
        }

        // Created with the engine and kept for the whole process.
        SDK::UAkAudioDevice* FindAudioDevice() {
            static SDK::UAkAudioDevice* device = nullptr;
            static bool searched = false;
            auto* const deviceClass = SDK::UAkAudioDevice::StaticClass();
            if (searched && (!device || ReplayEngine::IsLiveInstance(device, deviceClass))) return device;
            searched = true;
            device = nullptr;
            if (!deviceClass || !SDK::UObject::GObjects) return nullptr;

            auto& objects = SDK::UObject::GetGlobalObjects();
            const auto count = objects.Num();
            for (std::size_t index = 0; index < count; ++index) {
                auto* const object = objects.GetByIndex(index);
                if (!object || object->Class != deviceClass || object->GetName().starts_with("Default__")) continue;
                device = static_cast<SDK::UAkAudioDevice*>(object);
                break;
            }
            return device;
        }

        // Live components the engine counts as registered with Wwise.
        bool EngineRegistered(std::vector<SDK::UAkComponent*>& registered) {
            registered.clear();
            SDK::UAkAudioDevice* const device = FindAudioDevice();
            if (!device) return false;
            const auto& source = *ReplayMemory::FieldAt<SDK::TArray<SDK::UAkComponent*>>(device, kAkAudioDeviceComponentsOffset);
            ReplayEngine::ArrayView<SDK::UAkComponent*> components{};
            if (!ReplayEngine::SnapshotArray(source, &components, kMaximumEmitters)) return false;

            auto* const componentClass = SDK::UAkComponent::StaticClass();
            for (int index = 0; index < components.count; ++index) {
                SDK::UAkComponent* const component = components.data[index];
                if (ReplayEngine::IsLiveInstance(component, componentClass) && component->bRegisteredWithWwise) registered.push_back(component);
            }
            return true;
        }

        bool CountEngine(Emitters& emitters) {
            std::vector<SDK::UAkComponent*> registered;
            if (!EngineRegistered(registered)) return false;
            emitters.engine = static_cast<int>(registered.size());
            return true;
        }
    } // namespace

    bool DefaultPool(PoolUsage& usage) {
        static const PoolApi pool = ResolvePool();
        PoolStats stats;
        if (!pool.getStats || pool.getStats(*pool.defaultPoolId, &stats) != kAkSuccess) return false;
        usage = {stats.used, stats.reserved};
        return true;
    }

    bool CountEmitters(Emitters& emitters) {
        emitters = {};
        const bool engine = CountEngine(emitters);
        return CountKnown(emitters) && engine;
    }

    bool FindUnknownEmitters(std::vector<SDK::UAkComponent*>& unknown) {
        unknown.clear();
        const Registry& registry = EmitterRegistry();
        std::vector<SDK::UAkComponent*> registered;
        if (!registry.lock || !EngineRegistered(registered)) return false;

        ReplayMemory::RegionScope regions;
        const CriticalSectionLock lock(registry.lock);
        Buckets buckets;
        if (!ReadBuckets(registry, buckets)) return false;
        // The engine registers each component under its address.
        for (SDK::UAkComponent* const component : registered) {
            if (!IsKnown(buckets, reinterpret_cast<std::uint64_t>(component))) unknown.push_back(component);
        }
        return true;
    }
} // namespace ReplayCompat::WwiseStats
