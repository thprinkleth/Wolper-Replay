#include "src/Replay/Compat/RecordingAbilityTimers.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::RecordingAbilityTimers {
    namespace {
        using UpdateCastingBarsFn = void (*)(SDK::UUIHudSkills*);

        constexpr int kDeviceCount = 49;
        using TimerSlots = std::array<int, kDeviceCount * 2>;

        UpdateCastingBarsFn g_updateCastingBars = nullptr;

        SDK::ATgPawn* ResolveLocalRecordingPawn(SDK::UUIHudSkills* skills) {
            if (!IsRecording() || IsPlayingBack() || !Recording::IsOnRecordingThread()) return nullptr;
            if (!ReplayEngine::IsLiveInstance(skills, SDK::UUIHudSkills::StaticClass()) || skills->m_bDead || skills->m_bHasBeenUninitialized || skills->m_nSpectatorMode != 0) return nullptr;
            if (!ReplayEngine::IsLiveInstance(skills->m_pMovie, SDK::UUIGameMoviePlayer::StaticClass())) return nullptr;

            const auto context = ReplayEngine::ResolveGameThreadContext();
            if (!context.controller || ReplayEngine::AsDemoController(context.controller) || skills->m_pMovie->GetPlayerOwner() != context.controller) return nullptr;
            auto* const pawn = static_cast<SDK::ATgPawn*>(context.controller->Pawn);
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn_Character::StaticClass()) || pawn->bDeleteMe) return nullptr;
            return pawn;
        }

        // Returns the slot count, or -1 when the native list is already complete.
        int CollectTimerSlots(SDK::ATgPawn* pawn, TimerSlots& slots) {
            const ReplayMemory::RegionScope regions;
            ReplayEngine::ArrayView<int> registered;
            if (!ReplayEngine::SnapshotArray(pawn->m_nExtraTimerBarEqpSlots, &registered, kDeviceCount)) return -1;
            int count = registered.count;
            if (count != 0) std::copy_n(registered.data, count, slots.data());
            for (int slot = 0; slot < kDeviceCount; ++slot) {
                // The native writer already queries these five primary slots.
                if (slot == 1 || slot == 2 || slot == 3 || slot == 4 || slot == 16) continue;
                if (std::find(slots.begin(), slots.begin() + count, slot) != slots.begin() + count) continue;
                auto* const device = pawn->m_EquippedDevices[slot];
                if (!ReplayEngine::IsLiveInstance(device, SDK::ATgDevice::StaticClass()) || device->bDeleteMe || device->Owner != pawn || static_cast<int>(device->r_eEquippedAt.GetValue()) != slot) continue;
                const auto type = device->m_DeviceTimerBarType.GetValue();
                if (type == SDK::EDeviceTimerBarType::DTBT_None || type >= SDK::EDeviceTimerBarType::DTBT_MAX) continue;
                slots[count++] = slot;
            }
            return count == registered.count ? -1 : count;
        }

        void HookedUpdateCastingBars(SDK::UUIHudSkills* skills) {
            auto* const pawn = ResolveLocalRecordingPawn(skills);
            TimerSlots slots{};
            const int count = pawn ? CollectTimerSlots(pawn, slots) : -1;
            if (count < 0) {
                g_updateCastingBars(skills);
                return;
            }

            // Lend the writer a read-only slot view without relinking gameplay.
            const auto saved = pawn->m_nExtraTimerBarEqpSlots;
            const ReplayEngine::ArrayView<int> view{slots.data(), count, static_cast<int>(slots.size())};
            std::memcpy(&pawn->m_nExtraTimerBarEqpSlots, &view, sizeof(view));
#if defined(_MSC_VER)
            __try {
                g_updateCastingBars(skills);
            } __finally {
                pawn->m_nExtraTimerBarEqpSlots = saved;
            }
#else
            try {
                g_updateCastingBars(skills);
            } catch (...) {
                pawn->m_nExtraTimerBarEqpSlots = saved;
                throw;
            }
            pawn->m_nExtraTimerBarEqpSlots = saved;
#endif
        }

        bool Resolve() {
            void* const target = FindCode(kUpdateCastingBarsPattern);
            if (!target) return false;
            g_updateCastingBars = reinterpret_cast<UpdateCastingBarsFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_updateCastingBars, HookedUpdateCastingBars, "recording-ability-timers"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay recording ability timers", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::RecordingAbilityTimers
