#include "src/Replay/Compat/SpectatorState.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::SpectatorState {
    namespace {
        struct Snapshot {
            void* pawn = nullptr;
            int current = 0;
            int maximum = 0;
        };

        std::unordered_map<void*, Snapshot> g_snapshots;

        struct Samples {
            int replicatedCurrent = 0;
            int replicatedMaximum = 0;
            float propertyCurrent = 0.0f;
            float propertyMaximum = 0.0f;
            float cachedMaximum = 0.0f;
            float hudPercent = 0.0f;
            bool terminal = false;
        };

        Samples Collect(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerReplicationInfo) {
            Samples samples;
            if (playerReplicationInfo) {
                samples.replicatedCurrent = playerReplicationInfo->r_nHealthCurrent;
                samples.replicatedMaximum = playerReplicationInfo->r_nHealthMaximum;
            }
            if (!pawn) return samples;

            samples.propertyCurrent = pawn->r_CurrentPropValues[static_cast<int>(SDK::ETG_PAWN_PROPERTIES::TGPIDX_HEALTH)];
            samples.propertyMaximum = pawn->r_CurrentPropValues[static_cast<int>(SDK::ETG_PAWN_PROPERTIES::TGPIDX_HEALTH_MAX)];
            samples.cachedMaximum = pawn->r_fCachedMaxHealth;
            samples.hudPercent = pawn->c_fHUDHealthPercent;

            const std::uint32_t actorFlags = *ReplayMemory::FieldAt<std::uint32_t>(pawn, kActorFlagsOffset);
            const std::uint32_t pawnFlags = *ReplayMemory::FieldAt<std::uint32_t>(pawn, kPawnReplicationFlagsOffset);
            samples.terminal = (actorFlags & (kActorDeleteMeMask | kActorTearOffMask)) != 0 || (pawnFlags & kPawnPlayedDeathMask) != 0;
            return samples;
        }

        bool ResolveMaximum(const Samples& samples, SDK::ATgPawn* pawn, const Snapshot* cached, float* resolved) {
            if (samples.replicatedMaximum >= 1) {
                *resolved = static_cast<float>(samples.replicatedMaximum);
            } else if (std::isfinite(samples.propertyMaximum) && samples.propertyMaximum >= 1.0f) {
                *resolved = samples.propertyMaximum;
            } else if (std::isfinite(samples.cachedMaximum) && samples.cachedMaximum >= 1.0f) {
                *resolved = samples.cachedMaximum;
            } else if (pawn && pawn->HealthMax >= 1) {
                *resolved = static_cast<float>(pawn->HealthMax);
            } else if (cached && (!pawn || cached->pawn == pawn) && cached->maximum >= 1) {
                *resolved = static_cast<float>(cached->maximum);
            } else {
                return false;
            }
            return std::isfinite(*resolved) && *resolved <= static_cast<float>((std::numeric_limits<int>::max)());
        }

        bool IsPlausible(const std::int64_t value, const int maximum) {
            return value > 0 && value <= static_cast<std::int64_t>(maximum) * 3 / 2;
        }

        bool ResolveCurrent(const Samples& samples, SDK::ATgPawn* pawn, const Snapshot* cached, const int maximum, const float maximumAsFloat, int* resolved) {
            if (samples.terminal) {
                *resolved = 0;
            } else if (IsPlausible(samples.replicatedCurrent, maximum)) {
                *resolved = samples.replicatedCurrent;
            } else if (std::isfinite(samples.hudPercent) && samples.hudPercent > 0.0f && samples.hudPercent <= 1.001f) {
                *resolved = (std::max)(1, static_cast<int>(std::lround(samples.hudPercent * maximumAsFloat)));
            } else if (std::isfinite(samples.propertyCurrent) && samples.propertyCurrent > 0.0f && samples.propertyCurrent <= maximumAsFloat * 1.5f) {
                *resolved = (std::max)(1, static_cast<int>(std::lround(samples.propertyCurrent)));
            } else if (pawn && IsPlausible(pawn->Health, maximum)) {
                *resolved = pawn->Health;
            } else if (cached && (!pawn || cached->pawn == pawn) && cached->current > 0) {
                *resolved = cached->current;
            } else {
                return false;
            }
            return true;
        }
    } // namespace

    bool ResolveHealth(SDK::ATgPawn* pawn, SDK::ATgRepInfo_Player* playerReplicationInfo, int* health, int* healthMax) {
        if ((!pawn && !playerReplicationInfo) || !health || !healthMax) return false;

        Snapshot cached{};
        bool hasCached = false;
        if (playerReplicationInfo) {
            if (const auto entry = g_snapshots.find(playerReplicationInfo); entry != g_snapshots.end()) {
                cached = entry->second;
                hasCached = true;
            }
        }
        const Snapshot* const cachedOrNull = hasCached ? &cached : nullptr;

        const Samples samples = Collect(pawn, playerReplicationInfo);
        float maximumAsFloat = 0.0f;
        if (!ResolveMaximum(samples, pawn, cachedOrNull, &maximumAsFloat)) return false;

        const int maximum = (std::max)(1, static_cast<int>(std::lround(maximumAsFloat)));
        int current = 0;
        if (!ResolveCurrent(samples, pawn, cachedOrNull, maximum, maximumAsFloat, &current)) return false;

        *health = std::clamp(current, 0, maximum);
        *healthMax = maximum;
        if (playerReplicationInfo) {
            g_snapshots[playerReplicationInfo] = {pawn, *health, maximum};
        }
        return true;
    }

    ViewRotation ResolveViewRotation(void* pawn) {
        ViewRotation rotation;
        if (!pawn) return rotation;

        void* const controller = *ReplayMemory::FieldAt<void*>(pawn, kPawnControllerOffset);
        if (ReplayMemory::HasBytesThrough<std::int32_t>(controller, kActorYawOffset)) {
            rotation.pitch = *ReplayMemory::FieldAt<std::int32_t>(controller, kActorRotationOffset);
            rotation.yaw = *ReplayMemory::FieldAt<std::int32_t>(controller, kActorYawOffset);
            return rotation;
        }

        const auto flags = *ReplayMemory::FieldAt<std::uint32_t>(pawn, kTgPawnFlagsOffset);
        rotation.pitch = *ReplayMemory::FieldAt<std::int32_t>(pawn, kTgPawnUnpackedRemoteViewPitchOffset);
        rotation.yaw = *ReplayMemory::FieldAt<std::int32_t>(pawn, kActorYawOffset);
        if ((flags & kUseSmoothNetReceiveRotationMask) != 0 && *ReplayMemory::FieldAt<std::int32_t>(pawn, kTgPawnNetRotationCountOffset) > 0) {
            rotation.yaw = *ReplayMemory::FieldAt<std::int32_t>(pawn, kTgPawnTargetNetRotationOffset + sizeof(std::int32_t));
        }

        if ((flags & kRotationLockedForSpectateMask) != 0) {
            rotation.yaw = *ReplayMemory::FieldAt<std::int32_t>(pawn, kTgPawnViewYawWhenLockedOffset);
        }
        return rotation;
    }

    void ClearSnapshots() {
        g_snapshots.clear();
        g_snapshots.reserve(64);
    }
} // namespace ReplayCompat::SpectatorState
