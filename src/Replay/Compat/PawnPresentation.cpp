#include "src/Replay/Compat/PawnPresentation.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <unordered_map>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayPlaybackSession.h"

namespace ReplayCompat::PawnPresentation {
    namespace {
        UpdatePawnDevicesFn g_updatePawnDevices = nullptr;
        // A weapon the game rebuilds without meshes is not rebuilt in a loop.
        constexpr ULONGLONG kWeaponRebuildRetryMs = 5000;
        std::unordered_map<const void*, ULONGLONG> g_weaponRebuiltAt;

        void ClearStaleCameraCallbacks(SDK::ATgPawn* pawn) {
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass())) return;
            ReplayEngine::ArrayView<SDK::FScriptDelegate> callbacks;
            if (!ReplayEngine::SnapshotArray(pawn->m_SingleUseOn3pTransitionDelegates, &callbacks, 256)) return;

            struct Binding {
                SDK::UObject* object;
                SDK::FName function;
            };
            static_assert(sizeof(Binding) == sizeof(SDK::FScriptDelegate));
            static_assert(offsetof(Binding, function) == sizeof(void*));
            static const SDK::FName endCameraAnim("EndCameraAnim");
            int cleared = 0;
            for (int i = 0; i < callbacks.count; ++i) {
                Binding binding{};
                std::memcpy(&binding, &callbacks.data[i], sizeof(binding));
                if (binding.function.Index != endCameraAnim.Index || binding.function.Number != endCameraAnim.Number) continue;
                if (ReplayEngine::IsLiveInstance(binding.object, SDK::UTgAnimNodeTriggerCameraAnim::StaticClass())) continue;
                callbacks.data[i] = {};
                ++cleared;
            }
            if (cleared) DebugLog::Print("replay cleared stale camera transition callbacks: pawn=%p count=%d", pawn, cleared);
        }

        SDK::UFunction* FindScriptFunction(SDK::UObject* object, const SDK::FName& name) {
            auto* objectClass = object->Class;
            for (int depth = 0; objectClass && depth < 128; ++depth) {
                if (!ReplayMemory::IsReadable(objectClass, sizeof(SDK::UClass)) || !ReplayEngine::IsLiveObject(objectClass)) return nullptr;
                auto* field = objectClass->Children;
                int count = 0;
                for (; field && count < 8192; ++count) {
                    if (!ReplayMemory::IsReadable(field, sizeof(SDK::UField)) || !ReplayEngine::IsLiveObject(field)) return nullptr;
                    if (field->Name.Index == name.Index) {
                        auto* function = static_cast<SDK::UFunction*>(field);
                        return ReplayEngine::IsLiveInstance(function, SDK::UFunction::StaticClass()) ? function : nullptr;
                    }
                    field = field->Next;
                }
                if (field) return nullptr;
                objectClass = static_cast<SDK::UClass*>(objectClass->SuperField);
            }
            return nullptr;
        }

        template<typename Entry, typename Keep>
        int RemoveCachedEntries(SDK::TArray<Entry*>& source, Keep keep) {
            ReplayEngine::ArrayView<Entry*> entries;
            if (!ReplayEngine::SnapshotArray(source, &entries, 256)) return 0;

            int kept = 0;
            for (int i = 0; i < entries.count; ++i) {
                auto* const entry = entries.data[i];
                if (!ReplayEngine::IsLiveInstance(entry, Entry::StaticClass()) || !keep(entry)) continue;
                entries.data[kept++] = entry;
            }
            const int removed = entries.count - kept;
            if (!removed) return 0;
            for (int i = kept; i < entries.count; ++i)
                entries.data[i] = nullptr;
            entries.count = kept;
            std::memcpy(&source, &entries, sizeof(source));
            return removed;
        }

        // Garbage collection clears a node's SkelComponent once its mesh is gone,
        // while cached node lists keep the node. The blend natives dereference it.
        template<typename Node>
        int RemoveDetachedAnimNodes(SDK::TArray<Node*>& source) {
            return RemoveCachedEntries(source, [](Node* node) { return ReplayEngine::IsLiveInstance(node->SkelComponent, SDK::USkeletalMeshComponent::StaticClass()); });
        }

        void RepairFormAnimCaches(SDK::UTgDeviceForm* form) {
            if (!ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm::StaticClass())) return;
            int removed = RemoveDetachedAnimNodes(form->m_ChannelFireBlendList1P);
            removed += RemoveDetachedAnimNodes(form->m_ChannelFireBlendList3P);
            removed += RemoveDetachedAnimNodes(form->m_ToggleTransitionNodes1P);
            removed += RemoveDetachedAnimNodes(form->m_ToggleTransitionNodes3P);
            if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_LillithMovement::StaticClass())) {
                auto* const movement = static_cast<SDK::UTgDeviceForm_LillithMovement*>(form);
                removed += RemoveDetachedAnimNodes(movement->m_VampMoveNodes1p);
                removed += RemoveDetachedAnimNodes(movement->m_VampMoveNodes3p);
            } else if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_CorvusDagger::StaticClass())) {
                auto* const dagger = static_cast<SDK::UTgDeviceForm_CorvusDagger*>(form);
                removed += RemoveDetachedAnimNodes(dagger->m_CorvusNodes1p);
                removed += RemoveDetachedAnimNodes(dagger->m_CorvusNodes3p);
            } else if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_CounterAttack::StaticClass())) {
                auto* const counter = static_cast<SDK::UTgDeviceForm_CounterAttack*>(form);
                removed += RemoveDetachedAnimNodes(counter->m_DarklordNodes1p);
                removed += RemoveDetachedAnimNodes(counter->m_DarklordNodes3p);
            } else if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_DemonTeleport::StaticClass())) {
                auto* const teleport = static_cast<SDK::UTgDeviceForm_DemonTeleport*>(form);
                removed += RemoveDetachedAnimNodes(teleport->m_DemonNodes1p);
                removed += RemoveDetachedAnimNodes(teleport->m_DemonNodes3p);
            } else if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_Spite::StaticClass())) {
                auto* const spite = static_cast<SDK::UTgDeviceForm_Spite*>(form);
                removed += RemoveDetachedAnimNodes(spite->m_SpiteNodes1p);
                removed += RemoveDetachedAnimNodes(spite->m_SpiteNodes3p);
                removed += RemoveDetachedAnimNodes(spite->m_DarklordNodes1p);
            }
            if (removed) DebugLog::Print("replay removed detached form animation references: form=%p count=%d", form, removed);
        }

        void RepairWeaponAnimCaches(SDK::ATgWeaponMeshActor* weapon) {
            if (!ReplayEngine::IsLiveInstance(weapon, SDK::ATgWeaponMeshActor::StaticClass())) return;
            const int removed = RemoveDetachedAnimNodes(weapon->m_PaladinsCharacterNodes) + RemoveDetachedAnimNodes(weapon->m_PawnMeshPaladinsCharacterNodes);
            if (removed) DebugLog::Print("replay removed detached weapon animation references: weapon=%p count=%d", weapon, removed);
        }

        // The same collection nulls cached hit-reaction controls, and the
        // PlayHitReaction native writes through every entry.
        void RepairHitReactionControls(SDK::AActor* viewer) {
            if (!ReplayEngine::IsLiveInstance(viewer, SDK::ATgPawn::StaticClass())) return;
            auto* const weapon = static_cast<SDK::ATgPawn*>(viewer)->m_WeaponMesh;
            if (!ReplayEngine::IsLiveInstance(weapon, SDK::ATgWeaponMeshActor::StaticClass())) return;
            const int removed = RemoveCachedEntries(weapon->m_HitReactionSkelControls, [](SDK::UTgSkelCon_HitReaction*) { return true; });
            if (removed) DebugLog::Print("replay removed dead hit-reaction controls: weapon=%p count=%d", weapon, removed);
        }

        // TgPlayerCamera.TakeHit calls PlayHitReaction on the viewed pawn's weapon.
        void RepairCameraHitReactions(SDK::ATgPlayerCamera* camera) {
            if (!ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass())) return;
            RepairHitReactionControls(camera->ViewTarget.Target);
            if (ReplayEngine::IsLiveInstance(camera->PCOwner, SDK::APlayerController::StaticClass())) RepairHitReactionControls(camera->PCOwner->Pawn);
        }

        // TgWeaponMeshActor scripts that call the blend natives on cached node lists.
        bool UsesWeaponAnimCaches(const SDK::UFunction* function) {
            static const SDK::FName names[] = {
                SDK::FName("StopFireEffects"), SDK::FName("PlayFireAnimation"),       SDK::FName("PlayDeviceFiredEffects"), SDK::FName("PlayTargetingEffects"), SDK::FName("PlayBuildupEffects"),   SDK::FName("PlayReload"),      SDK::FName("PlayPutaway"),
                SDK::FName("PlayRetrieve"),    SDK::FName("PlayWeaponQuickRetrieve"), SDK::FName("PlayFlourish"),           SDK::FName("BlockFlourish"),        SDK::FName("PlayCharSpecificAnim"), SDK::FName("ToggleWallClimb"),
            };
            return std::any_of(std::begin(names), std::end(names), [function](const SDK::FName& name) { return function->Name.Index == name.Index; });
        }

        bool UsesFormAnimCaches(const SDK::UFunction* function) {
            static const SDK::FName names[] = {
                SDK::FName("StartFire"), SDK::FName("StopFire"), SDK::FName("DoInterrupt"), SDK::FName("DisableChannelFireBlendNodes"), SDK::FName("Generic1"), SDK::FName("Generic2"), SDK::FName("Generic4"),
            };
            return std::any_of(std::begin(names), std::end(names), [function](const SDK::FName& name) { return function->Name.Index == name.Index; });
        }

        // Clears each form's first-person nodes through virtual script dispatch,
        // so champion overrides clean their own nodes before they are rebuilt.
        bool ClearFirstPersonAnimNodes(SDK::ATgPawn* pawn, bool requireAllForms = true) {
            static const SDK::FName clearAnimNodes("ClearAnimNodes");
            std::array<SDK::UFunction*, std::extent_v<decltype(pawn->c_EquipForm)>> functions{};
            for (std::size_t i = 0; i < functions.size(); ++i) {
                auto* const form = pawn->c_EquipForm[i];
                if (!form) continue;
                auto* const function = ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm::StaticClass()) ? FindScriptFunction(form, clearAnimNodes) : nullptr;
                if (!function || function->NumParms != 1 || function->ParmsSize != sizeof(std::uint32_t)) {
                    if (requireAllForms) return false;
                    continue;
                }
                functions[i] = function;
            }
            for (std::size_t i = 0; i < functions.size(); ++i) {
                if (!functions[i]) continue;
                std::uint32_t thirdPerson = 0;
                pawn->c_EquipForm[i]->ProcessEvent(functions[i], &thirdPerson);
            }
            return true;
        }

        void RestoreFirstPersonAttachment(SDK::ATgWeaponMeshActor* weapon) {
            if (!ReplayEngine::IsLiveInstance(weapon, SDK::ATgWeaponMeshActor::StaticClass()) || weapon->bDeleteMe) return;
            auto* const pawn = weapon->m_OwningPawn;
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->bDeleteMe || pawn->m_WeaponMesh != weapon || weapon->Owner != pawn) return;

            SDK::USkeletalMeshComponent* const meshes[] = {weapon->m_WeaponMesh1P, weapon->m_HandsMesh, weapon->m_HeadMesh1P};
            bool detached = false;
            for (auto* const mesh : meshes) {
                if (!mesh) continue;
                if (!ReplayEngine::IsLiveInstance(mesh, SDK::USkeletalMeshComponent::StaticClass())) return;
                if (mesh->Owner && mesh->Owner != weapon) return;
                detached |= !mesh->bAttached;
            }
            if (!detached) return;

            weapon->Current1pAttachState = SDK::EFirstPersonWeaponAttachState::FPAS_NeedsUpdate;
            weapon->Set1PAttachState(SDK::EFirstPersonWeaponAttachState::FPAS_Attached);
            DebugLog::Print("replay restored first-person mesh attachment: pawn=%p weapon=%p", pawn, weapon);
        }

        // A toggle form (Kinessa's scope) turns its transition nodes on when it
        // fires and off with a later event. A rewind restores the form state
        // without either, so the arms could stay in the scoped pose, out of view.
        void SyncToggleAnimations(SDK::ATgPawn* pawn) {
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->bDeleteMe) return;
            static const SDK::FName deviceFiring("DeviceFiring");
            for (std::size_t i = 1; i < std::size(pawn->c_EquipForm); ++i) {
                auto* const form = pawn->c_EquipForm[i];
                if (!ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_ToggleWithLockout::StaticClass())) continue;
                RepairFormAnimCaches(form);
                // PostDemoRewind moves the form to this state after this hook.
                const SDK::FName& state = pawn->c_EquipFormState[i];
                form->SetToggleState(state.Index == deviceFiring.Index && state.Number == deviceFiring.Number);
            }
        }

        // A destroyed weapon actor is not revived; its stale reference is
        // dropped so the game's own spawn path rebuilds it. A checkpoint
        // restore can also leave a pawn on a live weapon actor whose mesh
        // components it tore down (the collector then nulls both); that
        // actor is destroyed and rebuilt the same way. A missing or destroyed
        // weapon is only rebuilt when `replaceMissing`: on other pawns the game
        // may be about to spawn it, and two spawns attach two weapons.
        void RebuildMissingOrDestroyedWeapon(SDK::ATgPawn* pawn, const bool replaceMissing) {
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->bDeleteMe || pawn->r_DeathInfo.bDead || !pawn->c_bUpdatesWeaponMesh) return;
            auto* const weapon = pawn->m_WeaponMesh;
            const bool owned = weapon && ReplayEngine::IsLiveInstance(weapon, SDK::ATgWeaponMeshActor::StaticClass()) && weapon->m_OwningPawn == pawn && weapon->Owner == pawn;
            const bool emptied = owned && !weapon->bDeleteMe && !weapon->m_WeaponMesh1P && !weapon->m_WeaponMesh3P && weapon->m_MeshAsmId3P > 0;
            if (!emptied && (!replaceMissing || (weapon && !(owned && weapon->bDeleteMe)))) return;
            auto* const inhand = pawn->c_EquipForm[1];
            if (!ReplayEngine::IsLiveInstance(inhand, SDK::UTgDeviceForm::StaticClass()) || inhand->c_EquipDeviceInfo.nDeviceId <= 0) return;

            const ULONGLONG now = GetTickCount64();
            if (const auto found = g_weaponRebuiltAt.find(pawn); found != g_weaponRebuiltAt.end() && now - found->second < kWeaponRebuildRetryMs) return;

            static const SDK::FName updateWeaponMesh("UpdateWeaponMesh");
            auto* const rebuild = FindScriptFunction(pawn, updateWeaponMesh);
            if (!rebuild || rebuild->NumParms != 0 || rebuild->ParmsSize != 0) return;
            if (!ClearFirstPersonAnimNodes(pawn)) return;

            if (g_weaponRebuiltAt.size() > 64) g_weaponRebuiltAt.clear();
            g_weaponRebuiltAt[pawn] = now;
            if (emptied) weapon->Destroy();
            pawn->m_WeaponMesh = nullptr;
            pawn->ProcessEvent(rebuild, nullptr);
            DebugLog::Print("replay rebuilt %s weapon: pawn=%p old=%p new=%p", emptied ? "emptied" : "destroyed", pawn, weapon, pawn->m_WeaponMesh);
        }

        void HookedUpdatePawnDevices(SDK::ATgPawn* pawn, int force) {
            if (IsPlayingBack()) ReplayPlayback::PrecachePawn(pawn);
            g_updatePawnDevices(pawn, force);
        }

        bool Resolve() {
            void* const target = FindCode(kUpdatePawnDevicesPattern);
            if (!target) return false;
            g_updatePawnDevices = reinterpret_cast<UpdatePawnDevicesFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_updatePawnDevices, HookedUpdatePawnDevices, "pawn-device-assets"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay pawn presentation", Resolve, BindAll};
        return group;
    }

    void MaintainFirstPersonWeapon(SDK::ATgPawn* pawn) {
        if (!IsPlayingBack() || !ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass())) return;
        RestoreFirstPersonAttachment(pawn->m_WeaponMesh);
        RebuildMissingOrDestroyedWeapon(pawn, true);
    }

    void MaintainWeapon(SDK::ATgPawn* pawn) {
        if (!IsPlayingBack()) return;
        RebuildMissingOrDestroyedWeapon(pawn, false);
    }

    void BeforeScript(void* object, const SDK::UFunction* function) {
        if (!IsPlayingBack() || !object || !function) return;
        static const SDK::FName invoke3pTransitionDelegates("Invoke3pTransitionDelegates");
        if (function->Name.Index == invoke3pTransitionDelegates.Index) {
            ClearStaleCameraCallbacks(static_cast<SDK::ATgPawn*>(object));
            return;
        }
        static const SDK::FName postDemoRewind("PostDemoRewind");
        if (function->Name.Index == postDemoRewind.Index) {
            auto* const pawn = static_cast<SDK::ATgPawn*>(object);
            MaintainFirstPersonWeapon(pawn);
            SyncToggleAnimations(pawn);
            return;
        }
        if (UsesFormAnimCaches(function)) {
            RepairFormAnimCaches(static_cast<SDK::UTgDeviceForm*>(object));
            return;
        }
        if (UsesWeaponAnimCaches(function)) {
            RepairWeaponAnimCaches(static_cast<SDK::ATgWeaponMeshActor*>(object));
            return;
        }
        static const SDK::FName takeHit("TakeHit");
        if (function->Name.Index == takeHit.Index) {
            RepairCameraHitReactions(static_cast<SDK::ATgPlayerCamera*>(object));
            return;
        }
        static const SDK::FName clearEquipPoint("ClearEquipPoint");
        if (function->Name.Index != clearEquipPoint.Index) return;

        auto* const weapon = static_cast<SDK::ATgWeaponMeshActor*>(object);
        if (!ReplayEngine::IsLiveInstance(weapon, SDK::ATgWeaponMeshActor::StaticClass()) || !weapon->m_WeaponMesh1P) return;
        auto* const pawn = static_cast<SDK::ATgPawn*>(weapon->Instigator);
        if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->m_WeaponMesh != weapon) return;

        ClearFirstPersonAnimNodes(pawn, false);
        DebugLog::Print("replay cleared first-person animation references before weapon detach: pawn=%p weapon=%p", pawn, weapon);
    }
} // namespace ReplayCompat::PawnPresentation
