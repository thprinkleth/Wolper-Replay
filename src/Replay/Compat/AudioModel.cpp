#include "src/Replay/Compat/AudioModel.h"

#include <cstdint>

#include "SDK.hpp"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::Audio {
    namespace {
        struct FunctionNames {
            std::int32_t clientPlaySound = SDK::FName("ClientPlaySound").Index;
            std::int32_t clientPlaySoundBase = SDK::FName("ClientPlaySoundBase").Index;
            std::int32_t playNotifySound = SDK::FName("PlayNotifySound").Index;
            std::int32_t wwiseClientHearSound = SDK::FName("WwiseClientHearSound").Index;
            std::int32_t clientHearSound = SDK::FName("ClientHearSound").Index;
        };

        struct RecordingFunctions {
            SDK::UFunction* wwiseClientHearSound = nullptr;
            SDK::UFunction* clientHearSound = nullptr;
            SDK::UFunction* actorPlaySoundBase = nullptr;
            SDK::UFunction* actorPlayAkEvent = nullptr;
            SDK::UFunction* actorPlaySound = nullptr;
            SDK::UFunction* actorPostAkEvent = nullptr;
            SDK::UFunction* actorPostAkEventOnBone = nullptr;
            SDK::UFunction* pawnPostAkEvent = nullptr;
            SDK::UFunction* deployablePostAkEvent = nullptr;
            SDK::UFunction* projectilePostAkEvent = nullptr;
        };

        RecordingFunctions g_recordingFunctions;

        const FunctionNames& Names() {
            static const FunctionNames names;
            return names;
        }

        bool Matches(const std::int32_t actual, const std::int32_t expected) {
            return expected != 0 && actual == expected;
        }

        SDK::FVector ResolveLocation(const SDK::AActor* actor, const SDK::FVector* requested = nullptr) {
            if (requested && (requested->X != 0.0f || requested->Y != 0.0f || requested->Z != 0.0f)) {
                return *requested;
            }
            return actor->Location;
        }

        bool IsOrigin(const SDK::FVector& location) {
            return location.X == 0.0f && location.Y == 0.0f && location.Z == 0.0f;
        }

        // The server sends an actor-positioned sound with a zero location.
        // Recording stores the actor's location so playback can find the source
        // again when the demo cannot reference the actor.
        SDK::FVector SourceLocation(SDK::AActor* source, const SDK::FVector& location) {
            if (!IsOrigin(location)) return location;
            return ReplayEngine::IsLiveInstance(source, SDK::AActor::StaticClass()) ? source->Location : location;
        }

        // Covers about one frame of a dash between the recorded location and
        // the pawn's replicated position.
        constexpr float kSourceSearchRadius = 128.0f;
        constexpr int kMaximumPawnWalk = 512;

        SDK::APawn* NearestPawn(SDK::AWorldInfo* world, const SDK::FVector& location) {
            if (IsOrigin(location)) return nullptr;

            SDK::APawn* nearest = nullptr;
            float nearestDistanceSquared = kSourceSearchRadius * kSourceSearchRadius;
            SDK::APawn* pawn = world->PawnList;
            for (int guard = 0; guard < kMaximumPawnWalk && pawn; ++guard) {
                if (!ReplayEngine::IsLiveInstance(pawn, SDK::APawn::StaticClass())) break;
                const float dx = pawn->Location.X - location.X;
                const float dy = pawn->Location.Y - location.Y;
                const float dz = pawn->Location.Z - location.Z;
                const float distanceSquared = dx * dx + dy * dy + dz * dz;
                if (!pawn->bDeleteMe && distanceSquared <= nearestDistanceSquared) {
                    nearest = pawn;
                    nearestDistanceSquared = distanceSquared;
                }
                pawn = pawn->NextPawn;
            }
            return nearest;
        }

        // WwiseClientHearSound posts on SourceActor and drops a sound without
        // one. Demos recorded before 2026-10-09 store only the location.
        SDK::AActor* PlaybackSource(SDK::AActor* recorded, const SDK::FVector& location, SDK::APlayerController* listener) {
            SDK::AWorldInfo* const world = listener->WorldInfo;
            if (ReplayEngine::IsLiveInstance(recorded, SDK::AActor::StaticClass()) && !recorded->bDeleteMe && recorded->WorldInfo == world) {
                return recorded->IsA(SDK::APlayerController::StaticClass()) ? listener : recorded;
            }
            return NearestPawn(world, location);
        }

        template<typename SoundParams>
        const void* PrepareSound(const void* params, SDK::APlayerController* listener, SoundParams* storage) {
            *storage = *static_cast<const SoundParams*>(params);
            storage->SourceLocation = SourceLocation(storage->SourceActor, storage->SourceLocation);
            storage->bStopWhenOwnerDestroyed = false;
            if (listener) storage->SourceActor = PlaybackSource(storage->SourceActor, storage->SourceLocation, listener);
            return storage;
        }

        const void* PrepareControllerParams(const void* function, const void* params, SDK::APlayerController* listener, ControllerPlaybackParams* storage) {
            if (!function || !params || !storage || !SDK::FName::GNames) return nullptr;

            const auto* const typedFunction = static_cast<const SDK::UFunction*>(function);
            if ((typedFunction->FunctionFlags & kFunctionNet) == 0) return nullptr;

            const std::int32_t name = typedFunction->Name.Index;
            const FunctionNames& names = Names();
            if (Matches(name, names.clientPlaySound) || Matches(name, names.clientPlaySoundBase) || Matches(name, names.playNotifySound)) {
                return params;
            }
            if (Matches(name, names.wwiseClientHearSound)) return PrepareSound(params, listener, &storage->wwise);
            if (Matches(name, names.clientHearSound)) return PrepareSound(params, listener, &storage->soundCue);
            return nullptr;
        }

        bool SetAkEvent(SDK::UAkEvent* sound, const SDK::FVector& location, LocalPlaybackRpc* out) {
            if (!sound || !g_recordingFunctions.wwiseClientHearSound) return false;

            out->kind = LocalPlaybackRpc::Kind::Wwise;
            out->function = g_recordingFunctions.wwiseClientHearSound;
            out->params.wwise.ASound = sound;
            out->params.wwise.SourceActor = nullptr;
            out->params.wwise.SourceLocation = location;
            out->params.wwise.bStopWhenOwnerDestroyed = false;
            out->params.wwise.bIsOccluded = false;
            return true;
        }

        bool SetSoundCue(SDK::USoundCue* sound, const SDK::FVector& location, LocalPlaybackRpc* out) {
            if (!sound || !g_recordingFunctions.clientHearSound) return false;

            out->kind = LocalPlaybackRpc::Kind::SoundCue;
            out->function = g_recordingFunctions.clientHearSound;
            out->params.soundCue.ASound = sound;
            out->params.soundCue.SourceActor = nullptr;
            out->params.soundCue.SourceLocation = location;
            out->params.soundCue.bStopWhenOwnerDestroyed = false;
            out->params.soundCue.bIsOccluded = false;
            return true;
        }

        bool SetBaseSound(SDK::UAkBaseSoundObject* sound, const SDK::FVector& location, LocalPlaybackRpc* out) {
            if (!sound) return false;
            if (SDK::UClass* const akEventClass = SDK::UAkEvent::StaticClass(); akEventClass && sound->IsA(akEventClass)) {
                return SetAkEvent(static_cast<SDK::UAkEvent*>(sound), location, out);
            }
            if (SDK::UClass* const soundCueClass = SDK::USoundCue::StaticClass(); soundCueClass && sound->IsA(soundCueClass)) {
                return SetSoundCue(static_cast<SDK::USoundCue*>(sound), location, out);
            }
            return false;
        }
    } // namespace

    void RefreshRecordingFunctions() {
        g_recordingFunctions = {
            .wwiseClientHearSound = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.PlayerController.WwiseClientHearSound"),
            .clientHearSound = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.PlayerController.ClientHearSound"),
            .actorPlaySoundBase = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.Actor.PlaySoundBase"),
            .actorPlayAkEvent = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.Actor.PlayAkEvent"),
            .actorPlaySound = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.Actor.PlaySound"),
            .actorPostAkEvent = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.Actor.PostAkEvent"),
            .actorPostAkEventOnBone = SDK::UObject::FindObject<SDK::UFunction>("Function Engine.Actor.PostAkEventOnBone"),
            .pawnPostAkEvent = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPawn.PostAkEvent"),
            .deployablePostAkEvent = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgDeployable.PostAkEvent"),
            .projectilePostAkEvent = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgProjectile.PostAkEvent"),
        };
    }

    bool IsSafeControllerPlaybackRpc(const void* function) {
        if (!function || !SDK::FName::GNames) return false;

        const auto* const typedFunction = static_cast<const SDK::UFunction*>(function);
        if ((typedFunction->FunctionFlags & kFunctionNet) == 0) return false;

        const std::int32_t name = typedFunction->Name.Index;
        const FunctionNames& names = Names();
        return Matches(name, names.clientPlaySound) || Matches(name, names.clientPlaySoundBase) || Matches(name, names.playNotifySound) || Matches(name, names.wwiseClientHearSound) || Matches(name, names.clientHearSound);
    }

    const void* PrepareControllerRecordingParams(const void* function, const void* params, ControllerPlaybackParams* storage) {
        return PrepareControllerParams(function, params, nullptr, storage);
    }

    const void* PrepareControllerPlaybackParams(const void* function, const void* params, SDK::APlayerController* listener, ControllerPlaybackParams* storage) {
        if (!ReplayEngine::IsLiveInstance(listener, SDK::APlayerController::StaticClass())) return nullptr;
        return PrepareControllerParams(function, params, listener, storage);
    }

    bool BuildLocalPlaybackRpc(void* object, const void* function, const void* params, LocalPlaybackRpc* out) {
        if (!object || !function || !params || !out) return false;

        SDK::UClass* const actorClass = SDK::AActor::StaticClass();
        auto* const typedObject = static_cast<SDK::UObject*>(object);
        if (!actorClass || !typedObject->IsA(actorClass)) return false;

        SDK::UClass* const controllerClass = SDK::APlayerController::StaticClass();
        if (controllerClass && typedObject->IsA(controllerClass)) return false;

        auto* const actor = static_cast<SDK::AActor*>(typedObject);
        const RecordingFunctions& functions = g_recordingFunctions;
        *out = {};

        if (function == functions.actorPlaySoundBase) {
            const auto* const sound = static_cast<const SDK::AActor_PlaySoundBase_Params*>(params);
            return SetBaseSound(sound->InSoundCue, ResolveLocation(actor, &sound->SoundLocation), out);
        }
        if (function == functions.actorPlayAkEvent) {
            const auto* const sound = static_cast<const SDK::AActor_PlayAkEvent_Params*>(params);
            return SetAkEvent(sound->InSoundCue, ResolveLocation(actor, &sound->SoundLocation), out);
        }
        if (function == functions.actorPlaySound) {
            const auto* const sound = static_cast<const SDK::AActor_PlaySound_Params*>(params);
            return SetSoundCue(sound->InSoundCue, ResolveLocation(actor, &sound->SoundLocation), out);
        }
        if (function == functions.actorPostAkEventOnBone) {
            const auto* const sound = static_cast<const SDK::AActor_PostAkEventOnBone_Params*>(params);
            return SetAkEvent(sound->InAkEvent, ResolveLocation(actor), out);
        }
        if (function == functions.actorPostAkEvent) {
            const auto* const sound = static_cast<const SDK::AActor_PostAkEvent_Params*>(params);
            return SetAkEvent(sound->InAkEvent, ResolveLocation(actor), out);
        }
        if (function == functions.pawnPostAkEvent) {
            const auto* const sound = static_cast<const SDK::ATgPawn_PostAkEvent_Params*>(params);
            return SetAkEvent(sound->InAkEvent, ResolveLocation(actor), out);
        }
        if (function == functions.deployablePostAkEvent) {
            const auto* const sound = static_cast<const SDK::ATgDeployable_PostAkEvent_Params*>(params);
            return SetAkEvent(sound->InAkEvent, ResolveLocation(actor), out);
        }
        if (function == functions.projectilePostAkEvent) {
            const auto* const sound = static_cast<const SDK::ATgProjectile_PostAkEvent_Params*>(params);
            return SetAkEvent(sound->InAkEvent, ResolveLocation(actor), out);
        }
        return false;
    }
} // namespace ReplayCompat::Audio
