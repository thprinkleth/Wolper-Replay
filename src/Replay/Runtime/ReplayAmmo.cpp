#include "src/Replay/Runtime/ReplayAmmo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "src/Replay/Runtime/ReplayDeviceSetup.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayAmmo {
    namespace {
        constexpr auto kInHandSlot = static_cast<std::size_t>(SDK::ETG_EQUIP_POINT::EQP_AUTO);
        constexpr int kMaximumAmmo = 10000;
        // Paladins 8.1 FlashStartFire (0x141218630) / FlashReload (0x1412183d0).
        constexpr std::uint32_t kFlashEventTypeMask = 0x00ff0000u;
        constexpr std::uint32_t kFlashStartFire = 0x00120000u;
        constexpr std::uint32_t kFlashReload = 0x00580000u;

        struct EventAmmo {
            SDK::ATgPawn* pawn = nullptr;
            SDK::ATgRepInfo_Player* playerInfo = nullptr;
            SDK::AWorldInfo* world = nullptr;
            int pawnId = 0;
            int deviceId = 0;
            int deviceInstanceId = 0;
            int processedIndex = -1;
            int replicatedAmmo = -1;
            unsigned char replicatedUpdate = 0;
            int current = -1;
            float worldTime = 0.0f;
        };
        EventAmmo g_eventAmmo;

        struct ObservedPeak {
            int playerId = 0;
            int profileId = 0;
            int deviceId = 0;
            int maximum = 0;
        };
        std::vector<ObservedPeak> g_observedPeaks;
        constexpr std::size_t kMaximumObservedPeaks = 512;

        bool MatchesPlayer(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo) {
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || !ReplayEngine::IsLiveInstance(playerInfo, SDK::ATgRepInfo_Player::StaticClass())) return false;
            const bool ownsPawn = playerInfo->r_PawnOwner == pawn || (pawn->r_nPawnId > 0 && (playerInfo->r_nPawnId == pawn->r_nPawnId || playerInfo->r_nControlledPawnId == pawn->r_nPawnId));
            const int deviceId = pawn->r_EquipDeviceInfo[kInHandSlot].nDeviceId;
            const int priDeviceId = playerInfo->r_PlayerDevices[kInHandSlot].CurrentDeviceId;
            // The device cache can be absent while ammo is replicated independently.
            return ownsPawn && deviceId > 0 && (priDeviceId <= 0 || priDeviceId == deviceId);
        }

        int ObservePeak(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo, const SDK::FEquipDeviceInfo& equip, const int current) {
            if (playerInfo->PlayerID < 0 || pawn->r_nProfileId <= 0) return 0;
            // PlayerID is the replicated match identity, not an account ID. Keep
            // mirror champions/loadouts separate; pawn/PRI pointers and device
            // instance IDs can change on respawn or checkpoint restoration.
            const auto found = std::find_if(g_observedPeaks.begin(), g_observedPeaks.end(), [&](const ObservedPeak& peak) { return peak.playerId == playerInfo->PlayerID && peak.profileId == pawn->r_nProfileId && peak.deviceId == equip.nDeviceId; });
            const int observed = current > 0 && current <= kMaximumAmmo ? current : 0;
            if (found != g_observedPeaks.end()) {
                found->maximum = (std::max)(found->maximum, observed);
                return found->maximum;
            }
            if (observed > 0 && g_observedPeaks.size() < kMaximumObservedPeaks) {
                g_observedPeaks.push_back({playerInfo->PlayerID, pawn->r_nProfileId, equip.nDeviceId, observed});
            }
            return observed;
        }

        int CurrentAmmo(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo, const SDK::FEquipDeviceInfo& equip) {
            const int replicated = playerInfo->r_PlayerDeviceAmmo[kInHandSlot];
            auto* const world = pawn->WorldInfo;
            if (!ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) || !std::isfinite(world->TimeSeconds)) {
                g_eventAmmo = {};
                return replicated;
            }

            const int queued = pawn->r_nFlashQueIndex;
            const int processed = pawn->c_nLastProcessedFlashEventIdx;
            const int firstValid = pawn->r_nFirstValidFlashEventIdx;
            const auto update = playerInfo->r_nFlashUpdateAmmo;
            auto& state = g_eventAmmo;
            const bool discontinuity = state.pawn != pawn || state.playerInfo != playerInfo || state.world != world || state.pawnId != pawn->r_nPawnId || state.deviceId != equip.nDeviceId || state.deviceInstanceId != equip.nDeviceInstanceId || world->TimeSeconds < state.worldTime || processed < state.processedIndex || processed < 0 || processed > queued || firstValid > processed;
            if (discontinuity) {
                // A checkpoint/target's old ring contents are history, not fresh shots.
                state = {pawn, playerInfo, world, pawn->r_nPawnId, equip.nDeviceId, equip.nDeviceInstanceId, processed, replicated, update, -1, world->TimeSeconds};
                return replicated;
            }

            // Reloads, ammo grants, and later authoritative updates supersede the event.
            if (replicated != state.replicatedAmmo || update != state.replicatedUpdate) state.current = -1;
            state.replicatedAmmo = replicated;
            state.replicatedUpdate = update;
            state.worldTime = world->TimeSeconds;

            constexpr int ringSize = 32;
            static_assert(sizeof(pawn->r_nFlashEvent) / sizeof(pawn->r_nFlashEvent[0]) == ringSize);
            std::int64_t begin = static_cast<std::int64_t>(state.processedIndex) + 1;
            if (begin < firstValid || begin < static_cast<std::int64_t>(queued) - ringSize + 1) {
                // Native storage no longer contains every unseen event; rebase on PRI.
                state.current = -1;
                state.processedIndex = processed;
                return replicated;
            }
            for (std::int64_t index = begin; index <= processed; ++index) {
                const auto event = static_cast<std::uint32_t>(pawn->r_nFlashEvent[index % ringSize]);
                const auto kind = event & kFlashEventTypeMask;
                if ((event & 0xffu) != kInHandSlot || (kind != kFlashStartFire && kind != kFlashReload)) continue;
                // FlashStartFire / FlashReload store GetCurrentAmmoAmount in the high
                // byte. The native producer clamps at 255, so that value is ambiguous.
                const int remaining = static_cast<int>(event >> 24);
                state.current = remaining < 255 ? remaining : -1;
                // Keep a refill peak even if another shot follows in this batch.
                if (remaining < 255) ObservePeak(pawn, playerInfo, equip, remaining);
            }
            state.processedIndex = processed;
            return state.current >= 0 ? state.current : replicated;
        }

        bool ReadBaseClipSize(const void* setup, const int modeIndex, float* clipSize) {
            return ReplayDeviceSetup::ReadFireModeProperty(setup, modeIndex, CONST_TGPID_AMMO_CLIP_SIZE, clipSize) && std::isfinite(*clipSize) && *clipSize >= 0.0f && *clipSize <= kMaximumAmmo;
        }

        int ExactMaximumAmmo(SDK::ATgPawn* pawn, const SDK::FEquipDeviceInfo& equip) {
            SDK::ATgDevice* const device = pawn->m_EquippedDevices[kInHandSlot];
            if (ReplayEngine::IsLiveInstance(device, SDK::ATgDevice::StaticClass()) && device->Instigator == pawn && device->r_nDeviceId == equip.nDeviceId) return device->r_nMaxAmmoClipCount;

            if (ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn_Character::StaticClass())) return static_cast<SDK::ATgPawn_Character*>(pawn)->r_nInHandMaxAmmo;
            return 0;
        }

        bool HasAmmoClip(SDK::ATgPawn* pawn, const SDK::FEquipDeviceInfo& equip) {
            SDK::UTgDeviceForm* const form = pawn->c_EquipForm[kInHandSlot];
            if (!ReplayEngine::IsLiveInstance(form, SDK::UTgDeviceForm::StaticClass()) || form->PawnOwner != pawn || form->c_EquipDeviceInfo.nDeviceId != equip.nDeviceId || form->c_EquipDeviceInfo.nDeviceInstanceId != equip.nDeviceInstanceId) return false;

            float baseClip = 0.0f;
            const void* setup = nullptr;
            if (!ReplayMemory::ReadField(&form->m_pAmSetup, 0, &setup)) return false;
            // Base data distinguishes an empty magazine from an ammo-free weapon. It
            // omits some server-side modifiers, so never display this as an exact maximum.
            return (ReadBaseClipSize(setup, equip.nMode, &baseClip) && baseClip > 0.0f) || (equip.nMode != 0 && ReadBaseClipSize(setup, 0, &baseClip) && baseClip > 0.0f);
        }
    } // namespace

    Snapshot Read(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo) {
        Snapshot result;
        if (!MatchesPlayer(pawn, playerInfo)) {
            ResetSampling();
            return result;
        }

        const auto& equip = pawn->r_EquipDeviceInfo[kInHandSlot];
        ObservePeak(pawn, playerInfo, equip, playerInfo->r_PlayerDeviceAmmo[kInHandSlot]);
        const int current = CurrentAmmo(pawn, playerInfo, equip);
        const int maximum = ExactMaximumAmmo(pawn, equip);
        const int observedMaximum = ObservePeak(pawn, playerInfo, equip, current);
        if (current < 0 || current > kMaximumAmmo || (current == 0 && maximum <= 0 && observedMaximum <= 0 && !HasAmmoClip(pawn, equip))) return result;
        result.current = current;
        result.maximum = maximum >= current && maximum > 0 && maximum <= kMaximumAmmo ? maximum : observedMaximum;
        result.available = true;
        return result;
    }

    void Observe(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerInfo) {
        if (!MatchesPlayer(pawn, playerInfo)) return;
        ObservePeak(pawn, playerInfo, pawn->r_EquipDeviceInfo[kInHandSlot], playerInfo->r_PlayerDeviceAmmo[kInHandSlot]);
    }

    void ResetSampling() noexcept {
        g_eventAmmo = {};
    }

    void Reset() noexcept {
        ResetSampling();
        g_observedPeaks.clear();
    }
} // namespace ReplayAmmo
