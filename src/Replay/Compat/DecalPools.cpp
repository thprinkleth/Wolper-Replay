#include "src/Replay/Compat/DecalPools.h"

#include <cstring>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::DecalPools {
    static_assert(sizeof(SDK::FActiveDecalInfo) == 12);

    namespace {
        using GetPooledFn = SDK::UDecalComponent* (*)(SDK::ADecalManager*);

        constexpr int kMaximumDecals = 16384;

        GetPooledFn g_getPooled = nullptr;

        bool IsDecal(SDK::UDecalComponent* decal) {
            // Native ResetToDefaults also excludes archetypes/default objects.
            return ReplayEngine::IsLiveInstance(decal, SDK::UDecalComponent::StaticClass()) && (decal->ObjectFlags.A & 0x600) == 0;
        }

        SDK::UDecalComponent* Component(SDK::UDecalComponent* decal) {
            return decal;
        }
        SDK::UDecalComponent* Component(const SDK::FActiveDecalInfo& entry) {
            return entry.Decal;
        }

        // Keeps live entries, lifetimes, order and storage; returns the removed count.
        template<typename Entry>
        int Compact(SDK::TArray<Entry>& source) {
            ReplayEngine::ArrayView<Entry> entries;
            if (!ReplayEngine::SnapshotArray(source, &entries, kMaximumDecals)) {
                // Unknown storage cannot be freed through the engine allocator;
                // an empty header lets native allocation rebuild this cache.
                const ReplayEngine::ArrayView<Entry> empty{};
                std::memcpy(&source, &empty, sizeof(source));
                return 1;
            }

            int kept = 0;
            for (int index = 0; index < entries.count; ++index) {
                if (IsDecal(Component(entries.data[index]))) entries.data[kept++] = entries.data[index];
            }
            const int removed = entries.count - kept;
            if (!removed) return 0;
            for (int index = kept; index < entries.count; ++index)
                entries.data[index] = {};
            entries.count = kept;
            std::memcpy(&source, &entries, sizeof(source));
            return removed;
        }

        // The native spawn caller requires a component, so native reuse or
        // allocation still runs after the repair.
        SDK::UDecalComponent* HookedGetPooled(SDK::ADecalManager* manager) {
            Repair(manager);
            return g_getPooled(manager);
        }

        bool Resolve() {
            void* const target = FindCode(kGetPooledDecalPattern);
            if (!target) return false;
            g_getPooled = reinterpret_cast<GetPooledFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_getPooled, HookedGetPooled, "decal-pool-safety"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay decal pools", Resolve, BindAll};
        return group;
    }

    void Repair(SDK::ADecalManager* manager) {
        if (!IsPlayingBack()) return;
        const ReplayMemory::RegionScope regions;
        if (!ReplayEngine::IsLiveInstance(manager, SDK::ADecalManager::StaticClass()) || manager->bDeleteMe || (manager->ObjectFlags.A & 0x600) != 0) return;

        int removed = Compact(manager->ActiveDecals);
        removed += Compact(manager->PoolDecals);
        if (manager->DecalTemplate && !ReplayEngine::IsLiveInstance(manager->DecalTemplate, SDK::UDecalComponent::StaticClass())) {
            manager->DecalTemplate = nullptr;
            ++removed;
        }
        if (removed) {
            static thread_local unsigned int reports = 0;
            if (reports++ < 16) DebugLog::Print("replay repaired decal pool references: manager=%p count=%d", manager, removed);
        }
    }
} // namespace ReplayCompat::DecalPools
