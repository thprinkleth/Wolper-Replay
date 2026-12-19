#include "src/Replay/Compat/LiveCombatFeedback.h"

#include <cstdint>

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::LiveCombatFeedback {
    namespace {
        ReceiveBunchFn g_receiveControlBunch = nullptr;
        SendCombatMessageFn g_sendCombatMessage = nullptr;
        ReceiveCombatHudMessageFn g_receiveCombatHudMessage = nullptr;

        int RepairCombatPlayerId(void* controller) {
            if (!ReplayMemory::HasField<int>(controller, kControllerPlayerIdOffset)) return 0;

            int* const controllerPlayerId = ReplayMemory::FieldAt<int>(controller, kControllerPlayerIdOffset);
            if (*controllerPlayerId != 0) return *controllerPlayerId;

            if (!ReplayMemory::HasField<void*>(controller, kControllerPlayerReplicationInfoOffset)) return 0;
            void* const playerReplicationInfo = *ReplayMemory::FieldAt<void*>(controller, kControllerPlayerReplicationInfoOffset);

            int livePlayerId = 0;
            if (!ReplayMemory::ReadField(playerReplicationInfo, kTgPlayerReplicationInfoPlayerIdOffset, &livePlayerId) || livePlayerId <= 0) return 0;

            *controllerPlayerId = livePlayerId;
            return livePlayerId;
        }

        void HookedReceiveControlBunch(void* channel, void* bunch) {
            if (!IsRecording()) {
                g_receiveControlBunch(channel, bunch);
                return;
            }
            WithDemoDriverMasked([&] { g_receiveControlBunch(channel, bunch); });
        }

        void HookedSendCombatMessage(void* controller, const SDK::FCombatMessageInfo* message) {
            if (!IsRecording()) {
                g_sendCombatMessage(controller, message);
                return;
            }
            RepairCombatPlayerId(controller);
            WithDemoDriverMasked([&] { g_sendCombatMessage(controller, message); });
        }

        // The receiver filters demo clients separately: damage and death recap
        // on one bit, healing on another, crits and headshots on a third. The
        // message keeps its type so the overlay creates the native number once.
        void HookedReceiveCombatHudMessage(void* combatHud, void* message) {
            const bool playback = IsPlayingBack();
            const bool liveRecording = !playback && IsRecording() && Recording::IsOnRecordingThread();
            void* settings = nullptr;
            if ((!playback && !liveRecording) || !ReplayMemory::ReadField(combatHud, kCombatHudSettingsOffset, &settings) || !ReplayMemory::HasField<std::uint32_t>(settings, kClientSettingsSpectatorFlagsOffset)) {
                g_receiveCombatHudMessage(combatHud, message);
                return;
            }

            const std::uint32_t mask = liveRecording ? kSpectateDamageMask | kSpectateCritsMask | kSpectateHealsMask : kSpectateHealsMask;
            auto* const flags = ReplayMemory::FieldAt<std::uint32_t>(settings, kClientSettingsSpectatorFlagsOffset);
            const std::uint32_t saved = *flags & mask;
            *flags |= mask;
#if defined(_MSC_VER)
            __try {
                g_receiveCombatHudMessage(combatHud, message);
            } __finally {
                *flags = (*flags & ~mask) | saved;
            }
#else
            g_receiveCombatHudMessage(combatHud, message);
            *flags = (*flags & ~mask) | saved;
#endif
        }

        void BindLive(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_receiveControlBunch, HookedReceiveControlBunch, "control-bunch"));
            bindings.push_back(Bind(g_sendCombatMessage, HookedSendCombatMessage, "combat-message"));
        }

        bool ResolveHud() {
            void* const target = FindCode(kReceiveCombatHudMessagePattern);
            if (!target) return false;
            g_receiveCombatHudMessage = reinterpret_cast<ReceiveCombatHudMessageFn>(target);
            return true;
        }

        void BindHud(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_receiveCombatHudMessage, HookedReceiveCombatHudMessage, "combat-hud-message"));
        }
    } // namespace

    bool ResolveTargets() {
        void* const controlBunch = FindCode(kReceiveControlBunchPattern);
        void* const combatMessage = FindCode(kSendCombatMessagePattern);
        if (!controlBunch || !combatMessage) return false;
        g_receiveControlBunch = reinterpret_cast<ReceiveBunchFn>(controlBunch);
        g_sendCombatMessage = reinterpret_cast<SendCombatMessageFn>(combatMessage);
        return true;
    }

    const HookGroup& Group() {
        static const HookGroup group{"Replay live combat feedback", nullptr, BindLive};
        return group;
    }

    const HookGroup& HudGroup() {
        static const HookGroup group{"Replay combat HUD filters", ResolveHud, BindHud};
        return group;
    }

    bool EnsureCombatPlayerId(void* playerController) {
        if (!playerController || !IsRecording()) return false;

        SDK::UClass* controllerClass = Objects().tgPlayerController.load(std::memory_order_acquire);
        if (!controllerClass) {
            controllerClass = SDK::ATgPlayerController::StaticClass();
            if (!controllerClass) return false;
            Objects().tgPlayerController.store(controllerClass, std::memory_order_release);
        }

        if (!static_cast<SDK::UObject*>(playerController)->IsA(controllerClass)) return false;
        return RepairCombatPlayerId(playerController) > 0;
    }
} // namespace ReplayCompat::LiveCombatFeedback
