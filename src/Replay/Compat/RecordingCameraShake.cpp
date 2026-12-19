#include "src/Replay/Compat/RecordingCameraShake.h"

#include <cstdint>
#include <intrin.h>

#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::RecordingCameraShake {
    namespace {
        using FirstControllerFn = void* (*)(void* world);

        FirstControllerFn g_firstController = nullptr;
        const void* g_ceaseRelevantCaller = nullptr;
        const void* g_tickAnimCaller = nullptr;

        // PlayTgCameraAnim starts on GamePlayers[0]; TickAnim and OnCeaseRelevant
        // would otherwise see the spectator, clear m_TgPawn and orphan the shake.
        void* HookedFirstController(void* world) {
            const void* const caller = _ReturnAddress();
            void* const first = g_firstController(world);
            if (!first || (caller != g_ceaseRelevantCaller && caller != g_tickAnimCaller) || !IsRecording() || IsPlayingBack() || !Recording::IsOnRecordingThread()) return first;

            const auto objects = ReplayEngine::ResolveGameThreadContext();
            auto* const controller = objects.controller;
            auto* const controllerClass = Objects().tgPlayerController.load(std::memory_order_acquire);
            auto* const demoClass = Objects().demoSpectator.load(std::memory_order_acquire);
            if (!controller || !controllerClass || !demoClass || controller->bDeleteMe || !controller->IsA(controllerClass) || controller->IsA(demoClass)) return first;
            if (!objects.world || objects.world != static_cast<SDK::AController*>(first)->WorldInfo) return first;
            return controller;
        }

        bool Resolve() {
            const auto* const cease = static_cast<const std::uint8_t*>(FindCode(kCameraShakeCeaseRelevantPattern));
            const auto* const tick = static_cast<const std::uint8_t*>(FindCode(kCameraShakeTickAnimPattern));
            if (!cease || !tick) return false;

            const auto* const ceaseCall = cease + kCameraShakeFirstControllerCallOffset;
            const auto* const tickCall = tick + kCameraShakeFirstControllerCallOffset;
            void* const target = RelativeAddress::ResolveCallTarget<void*>(ceaseCall);
            if (!ReplayMemory::IsExecutable(target) || target != RelativeAddress::ResolveCallTarget<void*>(tickCall)) return false;

            g_firstController = reinterpret_cast<FirstControllerFn>(target);
            g_ceaseRelevantCaller = ceaseCall + 5;
            g_tickAnimCaller = tickCall + 5;
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_firstController, HookedFirstController, "recording-camera-shake-controller"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay recording camera shake", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::RecordingCameraShake
