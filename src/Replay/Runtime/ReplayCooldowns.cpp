#include "src/Replay/Runtime/ReplayCooldowns.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <vector>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCooldowns {
    namespace {
        constexpr std::uint32_t kFlashEventTypeMask = 0x00FF0000u;
        constexpr std::uint32_t kFlashEventCooldown = 0x00050000u;
        constexpr std::uint32_t kFlashEventCooldownComplete = 0x00060000u;
        constexpr std::uint32_t kFlashEventEquipPointMask = 0x000000FFu;
        constexpr std::uint32_t kFlashEventExtraShift = 24u;
        constexpr float kFlashEventCooldownRangeSeconds = 30.0f;
        constexpr float kFlashEventByteMaximum = 255.0f;
        constexpr int kFlashEventRingSize = 32;

        struct Cooldown {
            std::uintptr_t pawn = 0;
            std::size_t slot = 0;
            int deviceInstanceId = 0;
            Observed observed;
        };
        struct FlashQueue {
            std::uintptr_t pawn = 0;
            int processedIndex = -1;
        };

        std::vector<Cooldown> g_cooldowns;
        std::vector<FlashQueue> g_queues;
        int g_unmatchedEventLogs = 0;

        int SlotForDeviceInstance(ATgPawn* pawn, const int instanceId) {
            if (!pawn || instanceId <= 0) return -1;
            for (const AbilitySlot& ability : kAbilitySlots) {
                const auto slot = static_cast<std::size_t>(ability.point);
                if (pawn->r_EquipDeviceInfo[slot].nDeviceInstanceId == instanceId) return static_cast<int>(slot);
            }
            return -1;
        }

        void Store(ATgPawn* pawn, const std::size_t slot, const float durationSeconds) {
            if (!pawn || !IsAbilitySlot(slot) || !std::isfinite(durationSeconds)) return;
            const float now = Clock(pawn);
            if (!std::isfinite(now)) return;

            const float duration = (std::max)(0.0f, durationSeconds);
            const auto address = reinterpret_cast<std::uintptr_t>(pawn);
            const int deviceInstanceId = pawn->r_EquipDeviceInfo[slot].nDeviceInstanceId;
            const auto existing = std::find_if(g_cooldowns.begin(), g_cooldowns.end(), [address, slot](const Cooldown& cooldown) { return cooldown.pawn == address && cooldown.slot == slot; });
            if (existing != g_cooldowns.end()) {
                existing->deviceInstanceId = deviceInstanceId;
                existing->observed = {now + duration, duration};
                return;
            }
            g_cooldowns.push_back({address, slot, deviceInstanceId, {now + duration, duration}});
        }

        void ForgetPawn(const std::uintptr_t address) {
            std::erase_if(g_cooldowns, [address](const Cooldown& cooldown) { return cooldown.pawn == address; });
        }

        FlashQueue* FindQueue(ATgPawn* pawn) {
            if (!pawn) return nullptr;
            const auto address = reinterpret_cast<std::uintptr_t>(pawn);
            const auto found = std::find_if(g_queues.begin(), g_queues.end(), [address](const FlashQueue& queue) { return queue.pawn == address; });
            return found == g_queues.end() ? nullptr : &*found;
        }
    } // namespace

    bool IsAbilitySlot(const std::size_t slot) {
        return std::any_of(kAbilitySlots.begin(), kAbilitySlots.end(), [slot](const AbilitySlot& ability) { return static_cast<std::size_t>(ability.point) == slot; });
    }

    float Clock(ATgPawn* pawn) {
        AWorldInfo* const world = pawn ? pawn->WorldInfo : nullptr;
        if (!ReplayEngine::IsLiveInstance(world, AWorldInfo::StaticClass())) return std::numeric_limits<float>::quiet_NaN();
        return world->TimeSeconds;
    }

    void RepairFlashQueue(ATgPawn* pawn) {
        if (pawn->c_nLastProcessedFlashEventIdx > pawn->r_nFlashQueIndex) pawn->c_nLastProcessedFlashEventIdx = pawn->r_nFlashQueIndex;
    }

    void ObserveFlashQueue(ATgPawn* pawn) {
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return;
        static_assert(std::extent_v<decltype(pawn->r_nFlashEvent)> == kFlashEventRingSize);

        const auto address = reinterpret_cast<std::uintptr_t>(pawn);
        const int queueIndex = pawn->r_nFlashQueIndex;
        FlashQueue* queue = FindQueue(pawn);
        if (!queue) {
            g_queues.push_back({address, -1});
            queue = &g_queues.back();
        }

        if (queueIndex < 0) {
            if (queue->processedIndex != queueIndex) ForgetPawn(address);
            queue->processedIndex = queueIndex;
            return;
        }

        const int firstValid = (std::max)(0, pawn->r_nFirstValidFlashEventIdx);
        if (firstValid > queueIndex) {
            queue->processedIndex = queueIndex;
            return;
        }

        // A counter rewind (seek, respawn) invalidates everything observed so far.
        const int beforeFirstValid = firstValid - 1;
        if (queue->processedIndex > queueIndex || queue->processedIndex < beforeFirstValid) {
            ForgetPawn(address);
            queue->processedIndex = beforeFirstValid;
        }
        if (static_cast<std::int64_t>(queueIndex) - queue->processedIndex > kFlashEventRingSize) queue->processedIndex = queueIndex - kFlashEventRingSize;

        while (queue->processedIndex < queueIndex) {
            ++queue->processedIndex;
            int ringIndex = queue->processedIndex % kFlashEventRingSize;
            if (ringIndex < 0) ringIndex += kFlashEventRingSize;

            const auto event = static_cast<std::uint32_t>(pawn->r_nFlashEvent[ringIndex]);
            const std::size_t slot = event & kFlashEventEquipPointMask;
            if (!IsAbilitySlot(slot)) continue;

            const std::uint32_t eventType = event & kFlashEventTypeMask;
            if (eventType == kFlashEventCooldown) {
                Store(pawn, slot, static_cast<float>(event >> kFlashEventExtraShift) * (kFlashEventCooldownRangeSeconds / kFlashEventByteMaximum));
            } else if (eventType == kFlashEventCooldownComplete) {
                Store(pawn, slot, 0.0f);
            }
        }
    }

    void ObserveDeviceEvent(ATgPawn* pawn, const int deviceInstanceId, const float durationSeconds) {
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return;
        const int slot = SlotForDeviceInstance(pawn, deviceInstanceId);
        if (slot >= 0) Store(pawn, static_cast<std::size_t>(slot), durationSeconds);
    }

    void ObserveFlashedEvent(ATgPawn* pawn, const int index, const int mode, const float durationSeconds) {
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return;

        int slot = -1;
        if (index >= 0 && index < static_cast<int>(std::size(pawn->r_EquipDeviceInfo)) && IsAbilitySlot(static_cast<std::size_t>(index))) {
            slot = index;
        } else {
            slot = SlotForDeviceInstance(pawn, index);
        }

        if (slot >= 0) {
            Store(pawn, static_cast<std::size_t>(slot), durationSeconds);
        } else if (g_unmatchedEventLogs < 8) {
            ++g_unmatchedEventLogs;
            DebugLog::Print("replay cooldown event unmatched: pawn=%p index=%d mode=%d duration=%.3f", pawn, index, mode, durationSeconds);
        }
    }

    bool HasObservedQueue(ATgPawn* pawn) {
        return FindQueue(pawn) != nullptr;
    }

    const Observed* Find(ATgPawn* pawn, const std::size_t slot) {
        const auto address = reinterpret_cast<std::uintptr_t>(pawn);
        const int deviceInstanceId = pawn->r_EquipDeviceInfo[slot].nDeviceInstanceId;
        const auto found = std::find_if(g_cooldowns.begin(), g_cooldowns.end(), [address, slot, deviceInstanceId](const Cooldown& cooldown) { return cooldown.pawn == address && cooldown.slot == slot && cooldown.deviceInstanceId == deviceInstanceId; });
        return found == g_cooldowns.end() ? nullptr : &found->observed;
    }

    void Clear() {
        g_cooldowns.clear();
        g_queues.clear();
        g_unmatchedEventLogs = 0;
    }
} // namespace ReplayCooldowns
