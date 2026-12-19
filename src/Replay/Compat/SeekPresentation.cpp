#include "src/Replay/Compat/SeekPresentation.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <vector>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/CameraOwnership.h"
#include "src/Replay/Compat/DecalPools.h"
#include "src/Replay/Compat/SimulatedProjectiles.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::SeekPresentation {
    namespace {
        struct ObjectRef {
            SDK::UObject* object;
            int index;
            SDK::FName name;

            explicit ObjectRef(SDK::UObject* value) : object(value), index(value->ObjectInternalInteger), name(value->Name) {}

            template<typename T>
            T* Resolve(SDK::UClass* type) const {
                auto* const value = static_cast<T*>(object);
                if (!ReplayEngine::IsLiveInstance(value, type) || value->ObjectInternalInteger != index || value->Name.Index != name.Index || value->Name.Number != name.Number) return nullptr;
                return value;
            }
        };

        enum class Kind {
            Other,
            Drag,
            CameraEffect,
            Camera
        };

        struct Presentation {
            std::vector<ObjectRef> forms;
            std::vector<ObjectRef> effects;
            std::vector<ObjectRef> cameras;
        };

        Presentation Collect(SDK::AWorldInfo* world) {
            // Orphan forms and emitters are absent from the pawn/camera caches.
            // Scan once at a seek boundary, with no engine calls during the walk.
            const ReplayMemory::RegionScope regions;
            Presentation result;
            if (!ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) || world->bDeleteMe || !ReplayMemory::IsReadable(SDK::UObject::GObjects, sizeof(*SDK::UObject::GObjects))) return result;

            struct ObjectTable {
                void* data;
                int unused;
                int count;
            } table{};
            static_assert(sizeof(table) == sizeof(*SDK::UObject::GObjects));
            std::memcpy(&table, SDK::UObject::GObjects, sizeof(table));
            if (table.count < 0 || table.count > 2000000 || (table.count && !ReplayMemory::IsReadable(table.data, static_cast<std::size_t>(table.count) * sizeof(void*)))) return result;

            auto* const dragClass = SDK::UTgDeviceForm_Drag::StaticClass();
            auto* const effectClass = SDK::ATgEmitter_CameraEffect::StaticClass();
            auto* const cameraClass = SDK::ATgPlayerCamera::StaticClass();
            std::unordered_map<SDK::UClass*, Kind> kinds;
            auto& objects = SDK::UObject::GetGlobalObjects();
            for (int index = 0; index < table.count; ++index) {
                auto* const object = objects.GetByIndex(index);
                if (!ReplayMemory::IsReadable(object, sizeof(*object)) || object->ObjectInternalInteger != index) continue;
                const auto [entry, inserted] = kinds.try_emplace(object->Class, Kind::Other);
                if (inserted) {
                    auto* type = object->Class;
                    for (int depth = 0; type && depth < 128; ++depth) {
                        if (!ReplayMemory::IsReadable(type, sizeof(*type)) || !ReplayEngine::IsLiveObject(type)) break;
                        if (type == dragClass) {
                            entry->second = Kind::Drag;
                            break;
                        }
                        if (type == effectClass) {
                            entry->second = Kind::CameraEffect;
                            break;
                        }
                        if (type == cameraClass) {
                            entry->second = Kind::Camera;
                            break;
                        }
                        type = static_cast<SDK::UClass*>(type->SuperField);
                    }
                }
                if (entry->second == Kind::Drag) {
                    auto* const form = static_cast<SDK::UTgDeviceForm_Drag*>(object);
                    if (!ReplayMemory::IsReadable(form, sizeof(*form))) continue;
                    auto* const pawn = form->PawnOwner;
                    if (ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) && pawn->WorldInfo == world) result.forms.emplace_back(form);
                } else if (entry->second == Kind::CameraEffect || entry->second == Kind::Camera) {
                    auto* const actor = static_cast<SDK::AActor*>(object);
                    if (!ReplayMemory::IsReadable(actor, sizeof(*actor)) || actor->WorldInfo != world || actor->bDeleteMe) continue;
                    (entry->second == Kind::CameraEffect ? result.effects : result.cameras).emplace_back(actor);
                }
            }
            return result;
        }

        bool IsCameraOwner(SDK::ATgPlayerCamera* camera, SDK::AWorldInfo* world) {
            if (!ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass()) || camera->bDeleteMe || camera->WorldInfo != world) return false;
            return CameraOwnership::Repair(camera);
        }

        void ClearCameraEffects(SDK::AWorldInfo* world, const Presentation& presentation, bool beforeSeek) {
            for (const auto& ref : presentation.cameras) {
                auto* const camera = ref.Resolve<SDK::ATgPlayerCamera>(SDK::ATgPlayerCamera::StaticClass());
                if (!camera || camera->bDeleteMe || camera->WorldInfo != world) continue;
                auto* const effect = camera->m_LowHealthCameraEffect;
                const bool valid = ReplayEngine::IsLiveInstance(effect, SDK::ATgEmitter_CameraEffect_LowHealth::StaticClass()) && !effect->bDeleteMe && effect->WorldInfo == world && effect->Owner == camera && IsCameraOwner(camera, world);
                if (beforeSeek || !valid) {
                    camera->m_LowHealthCameraEffect = nullptr;
                    camera->m_bIsLowHealth = false;
                }
            }

            int removed = 0;
            for (const auto& ref : presentation.effects) {
                auto* effect = ref.Resolve<SDK::ATgEmitter_CameraEffect>(SDK::ATgEmitter_CameraEffect::StaticClass());
                if (!effect || effect->bDeleteMe || effect->WorldInfo != world) continue;
                const bool lowHealth = ReplayEngine::IsLiveInstance(effect, SDK::ATgEmitter_CameraEffect_LowHealth::StaticClass());
                if (beforeSeek && !lowHealth) continue;
                auto* const camera = static_cast<SDK::ATgPlayerCamera*>(effect->Owner);
                const bool owned = IsCameraOwner(camera, world);
                if (!beforeSeek && owned && (!lowHealth || camera->m_LowHealthCameraEffect == effect)) continue;

                if (ReplayEngine::IsLiveInstance(camera, SDK::ATgPlayerCamera::StaticClass()) && camera->WorldInfo == world) {
                    if (camera->m_LowHealthCameraEffect == effect) {
                        camera->m_LowHealthCameraEffect = nullptr;
                        camera->m_bIsLowHealth = false;
                    }
                    ReplayEngine::ArrayView<SDK::ATgEmitter_CameraEffect*> effects;
                    if (camera->bDeleteMe || !ReplayEngine::SnapshotArray(camera->m_CameraEffects, &effects, 256)) effect->Owner = nullptr;
                } else {
                    effect->Owner = nullptr;
                }

                auto* particles = effect->ParticleSystemComponent;
                if (!ReplayEngine::IsLiveInstance(particles, SDK::UParticleSystemComponent::StaticClass()) || particles->Owner != effect) {
                    effect->ParticleSystemComponent = nullptr;
                    particles = nullptr;
                }
                const std::optional<ObjectRef> particleRef = particles ? std::optional<ObjectRef>(ObjectRef(particles)) : std::nullopt;
                if (particles && particles->Owner == effect) {
                    // Deactivate alone leaves existing particles alive. Kill and
                    // detach them before the camera/world attachment is lost.
                    particles->KillParticlesForced();
                    particles = particleRef->Resolve<SDK::UParticleSystemComponent>(SDK::UParticleSystemComponent::StaticClass());
                    if (particles && particles->Owner == effect) particles->DetachFromAny();
                }
                effect = ref.Resolve<SDK::ATgEmitter_CameraEffect>(SDK::ATgEmitter_CameraEffect::StaticClass());
                if (effect && !effect->bDeleteMe) effect->Deactivate();
                effect = ref.Resolve<SDK::ATgEmitter_CameraEffect>(SDK::ATgEmitter_CameraEffect::StaticClass());
                if (effect && !effect->bDeleteMe) effect->Destroy();
                ++removed;
            }
            if (removed) DebugLog::Print("replay removed stale camera effects: count=%d before=%d", removed, beforeSeek ? 1 : 0);
        }

        void RetireOrphanCameras(SDK::AWorldInfo* world, const Presentation& presentation) {
            int removed = 0;
            for (const auto& ref : presentation.cameras) {
                auto* camera = ref.Resolve<SDK::ATgPlayerCamera>(SDK::ATgPlayerCamera::StaticClass());
                if (!camera || camera->bDeleteMe || camera->WorldInfo != world || IsCameraOwner(camera, world)) continue;
                // Effects are removed first. Disable native ticking as well so a
                // non-deletable camera cannot keep doing work after a restore.
                const bool wasDisabled = camera->bTickIsDisabled;
                camera->SetTickIsDisabled(true);
                camera = ref.Resolve<SDK::ATgPlayerCamera>(SDK::ATgPlayerCamera::StaticClass());
                if (!camera || camera->bDeleteMe || camera->WorldInfo != world) continue;
                if (IsCameraOwner(camera, world)) {
                    if (!wasDisabled) camera->SetTickIsDisabled(false);
                    continue;
                }
                camera->PCOwner = nullptr;
                camera->PlayerOwner = nullptr;
                camera->Owner = nullptr;
                // Camera.Destroyed dispatches Destroy on this cached actor.
                auto* const animationActor = camera->AnimCameraActor;
                if (!ReplayEngine::IsLiveInstance(animationActor, SDK::ADynamicCameraActor::StaticClass()) || animationActor->bDeleteMe || animationActor->WorldInfo != world || animationActor->Owner != camera) camera->AnimCameraActor = nullptr;
                camera->Destroy();
                ++removed;
            }
            if (removed) DebugLog::Print("replay retired orphan cameras: count=%d", removed);
        }

        SDK::UTgDeviceForm_Drag* FindChainUser(SDK::ATgPawn* pawn, SDK::UTgSkeletalMeshComponent* mesh) {
            for (auto* const equipped : pawn->c_EquipForm) {
                auto* const form = static_cast<SDK::UTgDeviceForm_Drag*>(equipped);
                if (ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm_Drag::StaticClass()) && form->PawnOwner == pawn && form->m_ChainMesh == mesh) return form;
            }
            return nullptr;
        }

        void RemoveOrphanChains(SDK::AWorldInfo* world, const Presentation& presentation) {
            int removed = 0;
            for (const auto& ref : presentation.forms) {
                auto* form = ref.Resolve<SDK::UTgDeviceForm_Drag>(SDK::UTgDeviceForm_Drag::StaticClass());
                if (!form) continue;
                auto* const pawn = form->PawnOwner;
                if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->WorldInfo != world) continue;
                auto* const mesh = form->m_ChainMesh;
                const bool validMesh = ReplayEngine::IsLiveInstance(mesh, SDK::UTgSkeletalMeshComponent::StaticClass()) && (!mesh->Owner || mesh->Owner == pawn);
                const bool equipped = !pawn->bDeleteMe && std::find(std::begin(pawn->c_EquipForm), std::end(pawn->c_EquipForm), form) != std::end(pawn->c_EquipForm);
                if (equipped) {
                    if (validMesh && form->m_DragState == SDK::EDragState::DRAG_Inactive && !mesh->HiddenGame) mesh->SetHidden(true);
                    continue;
                }

                auto* const current = validMesh ? FindChainUser(pawn, mesh) : nullptr;
                if (validMesh && !current) {
                    const ObjectRef meshRef(mesh);
                    mesh->SetHidden(true);
                    auto* const retainedMesh = meshRef.Resolve<SDK::UTgSkeletalMeshComponent>(SDK::UTgSkeletalMeshComponent::StaticClass());
                    if (retainedMesh && (!retainedMesh->Owner || retainedMesh->Owner == pawn)) retainedMesh->DetachFromAny();
                    ++removed;
                }
                form = ref.Resolve<SDK::UTgDeviceForm_Drag>(SDK::UTgDeviceForm_Drag::StaticClass());
                if (!form || form->m_ChainMesh != mesh || form->PawnOwner != pawn) continue;
                auto* const control = form->c_ChainSkelCon;
                if (validMesh && ReplayEngine::IsLiveInstance(control, SDK::UTgSkelCon_HookChain::StaticClass()) && control->m_DragDeviceForm == form && control->m_ChainComponent == mesh) {
                    control->m_DragDeviceForm = current;
                    if (!current) control->m_ChainComponent = nullptr;
                }
                form->m_ChainMesh = nullptr;
                form->c_ChainSkelCon = nullptr;
                form->m_BeamTarget = nullptr;
                form->m_DragState = SDK::EDragState::DRAG_Inactive;
            }
            if (removed) DebugLog::Print("replay detached orphan hook chains: count=%d", removed);
        }
    } // namespace

    void BeforeSeek(SDK::AWorldInfo* world) {
        if (!IsPlayingBack()) return;
        SimulatedProjectiles::BeforeSeek(world);
        const auto presentation = Collect(world);
        ClearCameraEffects(world, presentation, true);
    }

    void AfterSeek(SDK::AWorldInfo* world) {
        if (!IsPlayingBack()) return;
        if (ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) && !world->bDeleteMe) DecalPools::Repair(world->MyDecalManager);
        const auto presentation = Collect(world);
        RemoveOrphanChains(world, presentation);
        ClearCameraEffects(world, presentation, false);
        RetireOrphanCameras(world, presentation);
    }
} // namespace ReplayCompat::SeekPresentation
