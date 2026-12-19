#include "src/Replay/Compat/CameraOwnership.h"

#include <cstddef>
#include <cstdint>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::CameraOwnership {
    namespace {
        using CheckViewTargetFn = void (*)(SDK::ACamera*, SDK::FTViewTarget*);

        CheckViewTargetFn g_checkViewTarget = nullptr;

        struct ObjectIdentity {
            SDK::UObject* object = nullptr;
            SDK::UClass* type = nullptr;
            int index = -1;

            void Remember(SDK::UObject* value) {
                object = value;
                type = value->Class;
                index = value->ObjectInternalInteger;
            }

            template<typename T>
            bool Matches(T* value) const {
                return value == object && ReplayEngine::IsLiveObject(value) && value->Class == type && value->ObjectInternalInteger == index;
            }
        };

        // Class-chain validation runs only when identities or links change.
        struct OwnershipCache {
            ObjectIdentity camera;
            ObjectIdentity owner;
            ObjectIdentity world;
            std::uint64_t seekGeneration = 0;
            bool gameCamera = false;
        };

        thread_local OwnershipCache g_cachedOwnership;

        bool HasValidatedOwner(SDK::ACamera* camera) {
            const auto& cached = g_cachedOwnership;
            if (cached.seekGeneration != SeekGeneration() || !cached.camera.Matches(camera) || camera->bDeleteMe || (camera->ObjectFlags.A & 0x600) != 0) return false;
            auto* const owner = camera->PCOwner;
            auto* const world = camera->WorldInfo;
            if (!cached.owner.Matches(owner) || owner->bDeleteMe || owner->PlayerCamera != camera || owner->WorldInfo != world) return false;
            if (!cached.world.Matches(world) || world->bDeleteMe) return false;
            return !cached.gameCamera || static_cast<SDK::ATgPlayerCamera*>(camera)->PlayerOwner == owner;
        }

        bool IsOwner(SDK::APlayerController* owner, SDK::AWorldInfo* world) {
            return ReplayEngine::IsLiveInstance(owner, SDK::APlayerController::StaticClass()) && !owner->bDeleteMe && owner->WorldInfo == world;
        }

        SDK::APlayerController* FindOwner(SDK::ACamera* camera) {
            auto* const world = camera->WorldInfo;
            if (!ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) || world->bDeleteMe) return nullptr;
            if (IsOwner(camera->PCOwner, world) && camera->PCOwner->PlayerCamera == camera) return camera->PCOwner;

            if (ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass())) {
                auto* const playerOwner = static_cast<SDK::ATgPlayerCamera*>(camera)->PlayerOwner;
                if (IsOwner(playerOwner, world) && playerOwner->PlayerCamera == camera) return playerOwner;
            }

            auto* const actorOwner = static_cast<SDK::APlayerController*>(camera->Owner);
            if (IsOwner(actorOwner, world) && actorOwner->PlayerCamera == camera) return actorOwner;

            // Rewind clears transient owner links, but the controller may still
            // reference this exact camera. Never attach another player's camera.
            auto* controller = world->ControllerList;
            for (int count = 0; controller && count < 256; ++count) {
                if (!ReplayEngine::IsLiveInstance(controller, SDK::AController::StaticClass())) break;
                auto* const player = static_cast<SDK::APlayerController*>(controller);
                if (IsOwner(player, world) && player->PlayerCamera == camera) return player;
                controller = controller->NextController;
            }
            return nullptr;
        }

        void AssignOwner(SDK::ACamera* camera, SDK::APlayerController* owner) {
            const bool repaired = camera->PCOwner != owner;
            camera->PCOwner = owner;
            if (ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass()) && ReplayEngine::IsLiveInstance(owner, SDK::ATgPlayerController::StaticClass())) {
                static_cast<SDK::ATgPlayerCamera*>(camera)->PlayerOwner = static_cast<SDK::ATgPlayerController*>(owner);
            }
            if (repaired) DebugLog::Print("replay restored camera controller ownership: camera=%p controller=%p", camera, owner);
        }

        // An orphan camera yields no view target instead of faulting.
        void HookedCheckViewTarget(SDK::ACamera* camera, SDK::FTViewTarget* target) {
            if (!IsPlayingBack()) {
                // Cameras that checkpoint restores left behind outlive the
                // demo; the native check dereferences PCOwner unconditionally.
                if (ReplayEngine::IsLiveInstance(camera, SDK::ACamera::StaticClass()) && !camera->PCOwner) {
                    target->Target = nullptr;
                    target->PRI = nullptr;
                    return;
                }
            } else {
                // The engine passes the camera's own view targets; only a
                // foreign pointer needs a memory query.
                const auto* const begin = reinterpret_cast<const std::byte*>(camera);
                const auto* const at = reinterpret_cast<const std::byte*>(target);
                const bool insideCamera = ReplayEngine::IsLiveInstance(camera, SDK::ACamera::StaticClass()) && at >= begin && at + sizeof(*target) <= begin + sizeof(SDK::ACamera);
                if (!insideCamera && !ReplayMemory::IsReadable(target, sizeof(*target))) return;
                if (!Repair(camera)) {
                    if (ReplayEngine::IsLiveInstance(camera, SDK::ACamera::StaticClass()) && !camera->bDeleteMe) {
                        target->Target = nullptr;
                        target->PRI = nullptr;
                    }
                    return;
                }
            }
            g_checkViewTarget(camera, target);
        }

        bool Resolve() {
            void* const target = FindCode(kCheckCameraViewTargetPattern);
            if (!target) return false;
            g_checkViewTarget = reinterpret_cast<CheckViewTargetFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_checkViewTarget, HookedCheckViewTarget, "camera-controller-ownership"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay camera ownership", Resolve, BindAll};
        return group;
    }

    bool Repair(SDK::ACamera* camera) {
        if (!IsPlayingBack()) {
            g_cachedOwnership = {};
            return true;
        }
        const ReplayMemory::RegionScope regions;
        if (HasValidatedOwner(camera)) return true;
        g_cachedOwnership = {};
        if (!ReplayEngine::IsLiveInstance(camera, SDK::ACamera::StaticClass()) || camera->bDeleteMe || (camera->ObjectFlags.A & 0x600) != 0) return false;
        auto* const owner = FindOwner(camera);
        if (!owner) return false;
        if (ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass()) && !ReplayEngine::IsLiveInstance(owner, SDK::ATgPlayerController::StaticClass())) return false;
        AssignOwner(camera, owner);
        g_cachedOwnership.camera.Remember(camera);
        g_cachedOwnership.owner.Remember(owner);
        g_cachedOwnership.world.Remember(camera->WorldInfo);
        g_cachedOwnership.seekGeneration = SeekGeneration();
        g_cachedOwnership.gameCamera = ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass());
        return true;
    }

    bool BeforeScript(void* object, const SDK::UFunction* function) {
        if (!IsPlayingBack() || !object || !function) return true;
        static const SDK::FName tick("Tick");
        if (function->Name.Index != tick.Index || function->Outer != SDK::ATgPlayerCamera::StaticClass()) return true;
        // TgPlayerCamera.Tick reads PlayerOwner unchecked and spawns healing FX.
        return Repair(static_cast<SDK::ACamera*>(object));
    }
} // namespace ReplayCompat::CameraOwnership
