#include "src/Replay/Compat/PlaybackAbilityTimers.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "SDK.hpp"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayDeviceSetup.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::PlaybackAbilityTimers {
    namespace {
        using PawnTimerBarFn = bool (*)(SDK::ATgPawn* pawn, int slot, float* percent);
        using UpdateCastingBarFn = bool (*)(SDK::UUIHudSkills* skills, SDK::ATgPawn* pawn, int slot, SDK::FCastingInfo* bar);
        using SetTextFn = void (*)(SDK::UGFxObject* object, const SDK::FString& text, int uppercase);
        using TimerType = SDK::EDeviceTimerBarType;

        constexpr int kEquipSlots = 49;
        constexpr std::uint32_t kClassDefaultObjectFlag = 0x200;
        // Mounts, emotes and held toggles report far longer fires; TgDevice_ShieldFernando hides its bar beyond this too.
        constexpr float kLongestTimedFire = 100.0f;

        PawnTimerBarFn g_pawnTimerBar = nullptr;
        UpdateCastingBarFn g_updateCastingBar = nullptr;
        SetTextFn g_setBarLabel = nullptr;
        // Set by the pawn query when it rebuilt the bar the current row asked for.
        thread_local const wchar_t* g_rebuiltLabel = nullptr;

        struct DeviceTimer {
            const void* setup = nullptr;
            TimerType type = TimerType::DTBT_None;
            const wchar_t* label = nullptr;
        };
        std::vector<DeviceTimer> g_deviceTimers;
        std::unordered_map<std::string, TimerType> g_classTimerTypes;
        bool g_classesIndexed = false;

        void IndexDeviceClasses() {
            g_classesIndexed = true;
            auto* const deviceClass = SDK::ATgDevice::StaticClass();
            auto* const agilityClass = SDK::ATgDevice_NinjaF::StaticClass();
            if (!deviceClass || !SDK::UObject::GObjects) return;

            auto& objects = SDK::UObject::GetGlobalObjects();
            const auto count = objects.Num();
            for (std::size_t index = 0; index < count; ++index) {
                auto* const object = objects.GetByIndex(index);
                if (!object || (object->ObjectFlags.A & kClassDefaultObjectFlag) == 0 || !object->IsA(deviceClass) || !object->Class->Outer) continue;
                auto type = static_cast<SDK::ATgDevice*>(object)->m_DeviceTimerBarType.GetValue();
                // Koga's Agility overrides the timer query with its post-hit delay.
                if (agilityClass && object->IsA(agilityClass)) type = TimerType::DTBT_PostHit;
                if (type != TimerType::DTBT_None) g_classTimerTypes.emplace(object->Class->Outer->GetName() + "." + object->Class->GetName(), type);
            }
        }

        // The setup names the device class whose defaults choose the timer type.
        DeviceTimer FindDeviceTimer(const void* setup) {
            for (const auto& timer : g_deviceTimers) {
                if (timer.setup == setup) return timer;
            }
            if (!g_classesIndexed) IndexDeviceClasses();

            DeviceTimer timer{setup};
            SDK::FName className{};
            auto& names = SDK::FName::GetGlobalNames();
            if (ReplayMemory::ReadField(setup, kDeviceSetupClassNameOffset, &className) && className.Index > 0 && static_cast<std::size_t>(className.Index) < names.Num() && names[className.Index]) {
                const auto found = g_classTimerTypes.find(className.GetName());
                if (found != g_classTimerTypes.end()) timer.type = found->second;
            }
            if (!ReplayMemory::ReadField(setup, kDeviceSetupNameOffset, &timer.label) || !ReplayMemory::IsReadable(timer.label, sizeof(wchar_t))) timer.label = nullptr;
            g_deviceTimers.push_back(timer);
            return timer;
        }

        // The form still receives every fire event: when it fired and the
        // server's refire time, which spans the pre-hit and post-hit delays.
        bool RebuildTimer(SDK::ATgPawn* pawn, const int slot, float* percent, const wchar_t** label) {
            if (slot < 0 || slot >= kEquipSlots || !ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn_Character::StaticClass())) return false;
            // A device in the slot answered already, even when its timer is idle.
            if (ReplayEngine::IsLiveInstance(pawn->m_EquippedDevices[slot], SDK::ATgDevice::StaticClass())) return false;

            SDK::UTgDeviceForm* const form = pawn->c_EquipForm[slot];
            if (!ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm::StaticClass()) || form->PawnOwner != pawn) return false;
            // Leaving DeviceFiring also ends early detonations, cancels and deaths.
            static const SDK::FName firing("DeviceFiring");
            if (form->FormState.Index != firing.Index || form->FormState.Number != firing.Number) return false;
            auto* const world = pawn->WorldInfo;
            if (!ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass())) return false;
            const float elapsed = world->TimeSeconds - form->c_fLastFireTimestamp;
            const float refire = form->c_fLastReceivedRefireTime;
            if (!std::isfinite(elapsed) || !std::isfinite(refire) || elapsed < 0.0f || refire <= 0.0f || refire > kLongestTimedFire || elapsed >= refire) return false;

            const void* setup = nullptr;
            if (!ReplayMemory::ReadField(&form->m_pAmSetup, 0, &setup) || !setup) return false;
            const DeviceTimer timer = FindDeviceTimer(setup);
            float preHit = 0.0f;
            if (!ReplayDeviceSetup::ReadFireModeProperty(setup, form->c_nFireMode, CONST_TGPID_FIRE_PRE_HIT_DELAY, &preHit) || !std::isfinite(preHit) || preHit < 0.0f) preHit = 0.0f;

            float start = 0.0f;
            float duration = 0.0f;
            switch (timer.type) {
                case TimerType::DTBT_PreHit:
                    duration = preHit;
                    break;
                case TimerType::DTBT_PostHit:
                    // The refire time includes post-hit modifiers the base setup lacks.
                    start = preHit;
                    duration = refire - preHit;
                    break;
                case TimerType::DTBT_RefireTime:
                    duration = refire;
                    break;
                default:
                    return false;
            }
            const float running = elapsed - start;
            if (duration <= 0.0f || running < 0.0f || running >= duration) return false;
            *percent = (duration - running) / duration;
            *label = timer.label;
            return true;
        }

        bool HookedPawnTimerBar(SDK::ATgPawn* pawn, const int slot, float* percent) {
            if (g_pawnTimerBar(pawn, slot, percent)) return true;
            if (!IsPlayingBack() || !percent) return false;

            const ReplayMemory::RegionScope regions;
            const wchar_t* label = nullptr;
            if (!RebuildTimer(pawn, slot, percent, &label)) return false;
            g_rebuiltLabel = label;
            return true;
        }

        bool HookedUpdateCastingBar(SDK::UUIHudSkills* skills, SDK::ATgPawn* pawn, const int slot, SDK::FCastingInfo* bar) {
            g_rebuiltLabel = nullptr;
            const bool shown = g_updateCastingBar(skills, pawn, slot, bar);
            const wchar_t* const label = std::exchange(g_rebuiltLabel, nullptr);
            // The native row takes its label from the slot device, which a rebuilt bar lacks.
            if (shown && label && *label && bar && bar->pObj) g_setBarLabel(bar->pObj, SDK::FString(label), 1);
            return shown;
        }

        bool Resolve() {
            void* const pawnTimerBar = FindCode(kPawnDeviceTimerBarPattern);
            auto* const castingBar = static_cast<std::uint8_t*>(FindCode(kUpdateCastingBarPattern));
            if (!pawnTimerBar || !castingBar || castingBar[kCastingBarLabelCallOffset] != 0xE8) return false;
            void* const setLabel = RelativeAddress::ResolveCallTarget<void*>(castingBar + kCastingBarLabelCallOffset);
            if (!ReplayMemory::IsExecutable(setLabel)) return false;

            g_pawnTimerBar = reinterpret_cast<PawnTimerBarFn>(pawnTimerBar);
            g_updateCastingBar = reinterpret_cast<UpdateCastingBarFn>(castingBar);
            g_setBarLabel = reinterpret_cast<SetTextFn>(setLabel);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_pawnTimerBar, HookedPawnTimerBar, "playback-pawn-timer-bar"));
            bindings.push_back(Bind(g_updateCastingBar, HookedUpdateCastingBar, "playback-casting-bar"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay playback ability timers", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::PlaybackAbilityTimers
