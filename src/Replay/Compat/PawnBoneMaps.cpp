#include "src/Replay/Compat/PawnBoneMaps.h"

#include <cstddef>
#include <cstring>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::PawnBoneMaps {
    namespace {
        using GatherBonesFn = void (*)(void*, SDK::USkeletalMeshComponent*, void*, int);
        using UpdateBoneMapFn = void (*)(SDK::USkeletalMeshComponent*);

        GatherBonesFn g_gather = nullptr;
        UpdateBoneMapFn g_updateBoneMap = nullptr;

        // RefSkeleton is exposed as TArray<int> by the SDK, but its native
        // elements are 80-byte FMeshBones.
        bool ReadSkeleton(SDK::USkeletalMesh* mesh, int& count) {
            if (!ReplayEngine::IsLiveInstance(mesh, SDK::USkeletalMesh::StaticClass())) return false;
            ReplayEngine::ArrayView<std::byte> skeleton;
            static_assert(sizeof(skeleton) == sizeof(mesh->RefSkeleton));
            std::memcpy(&skeleton, &mesh->RefSkeleton, sizeof(skeleton));
            if (skeleton.count <= 0 || skeleton.count > 65536 || skeleton.capacity < skeleton.count || !ReplayMemory::IsReadable(skeleton.data, static_cast<std::size_t>(skeleton.count) * 80)) return false;
            count = skeleton.count;
            return true;
        }

        // Matches the native consumer, which walks Owner->Components and so sees
        // children that have not yet entered AllComponents during reattach.
        void RepairChildMaps(SDK::USkeletalMeshComponent* parent) {
            if (!ReplayEngine::IsLiveInstance(parent, SDK::USkeletalMeshComponent::StaticClass())) return;
            auto* const owner = parent->Owner;
            int parentBones = 0;
            if (!ReplayEngine::IsLiveInstance(owner, SDK::AActor::StaticClass()) || !ReadSkeleton(parent->SkeletalMesh, parentBones)) return;

            ReplayEngine::ArrayView<SDK::UActorComponent*> components;
            if (!ReplayEngine::SnapshotArray(owner->Components, &components, 4096)) return;
            for (int i = 0; i < components.count; ++i) {
                auto* const child = static_cast<SDK::USkeletalMeshComponent*>(components.data[i]);
                if (!ReplayEngine::IsLiveInstance(child, SDK::USkeletalMeshComponent::StaticClass()) || child->ParentAnimComponent != parent) continue;

                int childBones = 0;
                if (!ReadSkeleton(child->SkeletalMesh, childBones)) continue;
                ReplayEngine::ArrayView<int> map;
                if (!ReplayEngine::SnapshotArray(child->ParentBoneMap, &map, 65536)) continue;
                if (map.count == childBones) continue;

                g_updateBoneMap(child);
                DebugLog::Print("replay rebuilt parent bone map before animation: child=%p parent=%p old=%d bones=%d", child, parent, map.count, childBones);
            }
        }

        void HookedGather(void* requiredBones, SDK::USkeletalMeshComponent* parent, void* bones, const int lod) {
            if (IsPlayingBack()) RepairChildMaps(parent);
            g_gather(requiredBones, parent, bones, lod);
        }

        bool Resolve() {
            void* const gather = FindCode(kGatherRequiredBonesPattern);
            void* const update = FindCode(kUpdateParentBoneMapPattern);
            if (!gather || !update) return false;
            g_gather = reinterpret_cast<GatherBonesFn>(gather);
            g_updateBoneMap = reinterpret_cast<UpdateBoneMapFn>(update);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_gather, HookedGather, "parent-bone-map-safety"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay pawn bone maps", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::PawnBoneMaps
