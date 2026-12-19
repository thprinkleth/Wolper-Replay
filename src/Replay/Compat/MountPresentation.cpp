#include "src/Replay/Compat/MountPresentation.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayPlaybackSession.h"

namespace ReplayCompat::MountPresentation {
    namespace {
        constexpr ULONGLONG kComponentAuditIntervalMs = 1000;
        constexpr auto kMountSlot = static_cast<std::size_t>(ETG_EQUIP_POINT::EQP_MOUNT);

        struct Tracked {
            std::uintptr_t pawn = 0;
            UTgDeviceForm* form = nullptr;
            UTgSkeletalMeshComponent* mesh = nullptr;
            int skinId = -1;
            int deviceId = 0;
            bool initialized = false;
            bool wasMounted = false;
            bool assetsReady = false;
            bool skinRefreshPending = false;
            bool seen = false;
            int componentCount = -1;
            ULONGLONG nextComponentAuditAt = 0;
        };

        std::vector<Tracked> g_tracked;
        bool g_fullInspectionRequested = true;

        bool IsAttachedMountMesh(ATgPawn* pawn, UActorComponent* component) {
            if (!ReplayEngine::IsLiveInstance(component, UTgSkeletalMeshComponent::StaticClass())) return false;
            auto* const mesh = static_cast<UTgSkeletalMeshComponent*>(component);
            if (!mesh->bAttached || mesh->Owner != pawn || mesh == pawn->Mesh) return false;
            if (mesh == pawn->m_MountMesh) return true;

            if (!ReplayEngine::IsLiveInstance(mesh->SkeletalMesh, USkeletalMesh::StaticClass())) return false;
            // Asset spelling is not uniformly lowercase (SKL_MT_Horse_Skin0_3p).
            const std::string name = mesh->SkeletalMesh->GetName();
            constexpr std::string_view prefix = "skl_mt_";
            return name.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), name.begin(), [](const unsigned char a, const unsigned char b) { return a == std::tolower(b); });
        }

        std::vector<UTgSkeletalMeshComponent*> AttachedMountMeshes(ATgPawn* pawn) {
            ReplayEngine::ArrayView<UActorComponent*> components;
            if (!ReplayEngine::SnapshotArray(pawn->AllComponents, &components, 1024)) return {};

            std::vector<UTgSkeletalMeshComponent*> mounts;
            if (IsAttachedMountMesh(pawn, pawn->m_MountMesh)) mounts.push_back(pawn->m_MountMesh);
            for (int i = 0; i < components.count; ++i) {
                auto* const component = components.data[i];
                if (IsAttachedMountMesh(pawn, component)) {
                    auto* const mesh = static_cast<UTgSkeletalMeshComponent*>(component);
                    if (std::find(mounts.begin(), mounts.end(), mesh) == mounts.end()) mounts.push_back(mesh);
                }
            }
            return mounts;
        }

        bool SameMountAsset(UTgSkeletalMeshComponent* left, UTgSkeletalMeshComponent* right) {
            if (!left || !right) return false;
            USkeletalMesh* const leftAsset = left->SkeletalMesh;
            USkeletalMesh* const rightAsset = right->SkeletalMesh;
            if (!ReplayEngine::IsLiveInstance(leftAsset, USkeletalMesh::StaticClass()) || !ReplayEngine::IsLiveInstance(rightAsset, USkeletalMesh::StaticClass())) return false;
            return leftAsset == rightAsset || leftAsset->GetName() == rightAsset->GetName();
        }

        // Adopts a surviving mount component after rewind and detaches
        // same-asset duplicates left by repeated checkpoint restores.
        bool RecoverMountedMesh(ATgPawn* pawn) {
            const std::vector<UTgSkeletalMeshComponent*> mounts = AttachedMountMeshes(pawn);
            if (mounts.empty()) return false;

            UTgSkeletalMeshComponent* active = IsAttachedMountMesh(pawn, pawn->m_MountMesh) ? pawn->m_MountMesh : nullptr;
            if (!active) {
                std::size_t largestGroup = 0;
                for (UTgSkeletalMeshComponent* const candidate : mounts) {
                    const auto groupSize = static_cast<std::size_t>(std::count_if(mounts.begin(), mounts.end(), [candidate](UTgSkeletalMeshComponent* const mesh) { return SameMountAsset(mesh, candidate); }));
                    if (groupSize >= largestGroup) {
                        largestGroup = groupSize;
                        active = candidate;
                    }
                }
            }
            if (pawn->m_MountMesh != active) {
                pawn->m_MountMesh = active;
                DebugLog::Print("replay recovered mounted presentation pointer: pawn=%p mesh=%p", pawn, active);
            }

            int detached = 0;
            for (UTgSkeletalMeshComponent* const mesh : mounts) {
                if (mesh == active || !IsAttachedMountMesh(pawn, mesh) || !SameMountAsset(mesh, active)) continue;
                mesh->DetachFromAny();
                ++detached;
            }
            if (detached) DebugLog::Print("replay detached duplicate mounted presentations: pawn=%p count=%d", pawn, detached);
            return true;
        }

        bool RemoveUnmountedMeshes(ATgPawn* pawn) {
            const std::vector<UTgSkeletalMeshComponent*> mounts = AttachedMountMeshes(pawn);
            bool removed = false;
            for (auto* const mesh : mounts) {
                if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass()) || pawn->r_bIsMounted) break;
                if (!IsAttachedMountMesh(pawn, mesh)) continue;
                pawn->m_MountMesh = mesh;
                pawn->StopMountingEffects();
                removed = true;
            }
            if (removed) DebugLog::Print("replay removed orphaned mount presentation: pawn=%p count=%zu", pawn, mounts.size());
            return removed;
        }

        // StopMountingEffects only pops the cached posture id, which rewinds
        // can point at a different posture; remove every mount posture instead.
        bool RemoveUnmountedPostures(ATgPawn* pawn) {
            pawn->m_nMountPostureId = -1;
            ReplayEngine::ArrayView<int> guids{};
            ReplayEngine::ArrayView<TEnumAsByte<ETG_POSTURE>> postures{};
            if (!ReplayEngine::SnapshotArray(pawn->m_PostureStack.GUIDs, &guids, 128) || !ReplayEngine::SnapshotArray(pawn->m_PostureStack.Postures, &postures, 128) || guids.count != postures.count) return false;

            constexpr auto mountPosture = ETG_POSTURE::TG_POSTURE_MOUNT;
            int mountCount = 0;
            for (int i = 0; i < postures.count; ++i) {
                if (postures.data[i] == mountPosture) ++mountCount;
            }

            bool repaired = false;
            if (mountCount == 0 && pawn->m_ePosture == mountPosture) {
                pawn->m_ePosture = postures.count > 0 ? postures.data[postures.count - 1] : TEnumAsByte<ETG_POSTURE>(ETG_POSTURE::TG_POSTURE_DEFAULT);
                pawn->OnPostureChange();
                repaired = true;
            }
            // PopPostureByType updates the native animation nodes; the array
            // view above must not be reused across these calls.
            for (int i = 0; i < mountCount; ++i) {
                if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass()) || pawn->r_bIsMounted || !pawn->PopPostureByType(mountPosture)) break;
                repaired = true;
            }
            if (repaired) DebugLog::Print("replay removed stale mount posture: pawn=%p count=%d", pawn, mountCount);
            return repaired;
        }

        Tracked& Track(const std::uintptr_t address) {
            const auto found = std::find_if(g_tracked.begin(), g_tracked.end(), [address](const Tracked& entry) { return entry.pawn == address; });
            if (found != g_tracked.end()) return *found;
            g_tracked.push_back({address});
            return g_tracked.back();
        }
    } // namespace

    void BeginRefresh() {
        for (Tracked& entry : g_tracked)
            entry.seen = false;
    }

    void Repair(ATgPawn* pawn, ATgRepInfo_Player* playerInfo) {
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return;

        if (pawn->r_nMountSkinId <= 0 && playerInfo && playerInfo->r_nMountSkinId > 0) pawn->r_nMountSkinId = playerInfo->r_nMountSkinId;

        Tracked& state = Track(reinterpret_cast<std::uintptr_t>(pawn));
        state.seen = true;

        const bool mounted = pawn->r_bIsMounted;
        UTgDeviceForm* const form = pawn->c_EquipForm[kMountSlot];
        const int deviceId = pawn->r_EquipDeviceInfo[kMountSlot].nDeviceId;
        const int skinId = pawn->r_nMountSkinId;

        const int componentCount = static_cast<int>(pawn->AllComponents.Num());
        const bool dismounted = state.initialized && state.wasMounted && !mounted;
        const bool mountedNow = state.initialized && !state.wasMounted && mounted;
        const bool skinChanged = state.initialized && state.skinId != skinId;
        const bool lostMesh = state.mesh && !pawn->m_MountMesh;
        const bool meshChanged = state.mesh != pawn->m_MountMesh;
        const bool componentsChanged = state.initialized && state.componentCount != componentCount;
        // The component count misses replacement, reattachment and late asset
        // loads, so audit periodically as well as on every lifecycle change.
        const ULONGLONG now = GetTickCount64();
        const bool inspectComponents = g_fullInspectionRequested || !state.initialized || mountedNow || dismounted || skinChanged || meshChanged || componentsChanged || now >= state.nextComponentAuditAt;
        if (inspectComponents) state.nextComponentAuditAt = now + kComponentAuditIntervalMs;
        if (mounted && inspectComponents) RecoverMountedMesh(pawn);

        bool assetsReady = false;
        if (mounted && ReplayEngine::IsLiveInstance(form, UTgDeviceForm_Mount::StaticClass())) {
            ReplayEngine::ArrayView<UAnimSet*> animSets{};
            assetsReady = ReplayPlayback::IsMountPrecached(deviceId, skinId) && ReplayEngine::SnapshotArray(static_cast<UTgDeviceForm_Mount*>(form)->m_LoadedAnimSets, &animSets, 128) && animSets.count > 0;
        }

        const bool presentationChanged = !state.initialized || mounted != state.wasMounted || skinChanged || form != state.form || deviceId != state.deviceId || assetsReady != state.assetsReady || lostMesh;
        state.skinRefreshPending = mounted && (state.skinRefreshPending || skinChanged);
        const bool refreshSkin = state.skinRefreshPending;
        state.initialized = true;
        state.wasMounted = mounted;
        state.form = form;
        state.skinId = skinId;
        state.deviceId = deviceId;
        state.assetsReady = assetsReady;

        if (!mounted) {
            if (dismounted || !pawn->m_bIsEnteringMount) pawn->m_bCreateMountMeshDeferred = false;
            const bool postureRepaired = RemoveUnmountedPostures(pawn);
            const bool removed = inspectComponents ? RemoveUnmountedMeshes(pawn) : false;
            if (!removed && (dismounted || pawn->m_MountMesh || postureRepaired)) pawn->StopMountingEffects();
        } else if (assetsReady && deviceId > 0 && presentationChanged && (!pawn->m_MountMesh || refreshSkin)) {
            state.skinRefreshPending = false;
            pawn->CreateMountMeshAndEffects();
            DebugLog::Print("replay mount presentation: skin=%d device=%d mesh=%p", skinId, deviceId, pawn->m_MountMesh);
        }
        state.mesh = pawn->m_MountMesh;
        state.componentCount = static_cast<int>(pawn->AllComponents.Num());
    }

    void EndRefresh() {
        std::erase_if(g_tracked, [](const Tracked& entry) { return !entry.seen; });
        g_fullInspectionRequested = false;
    }

    void RequestFullInspection() {
        g_fullInspectionRequested = true;
    }

    void Reset() {
        g_tracked.clear();
        g_fullInspectionRequested = true;
    }
} // namespace ReplayCompat::MountPresentation
