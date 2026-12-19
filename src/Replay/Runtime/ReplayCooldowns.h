#pragma once

#include <array>
#include <cstddef>

#include "SDK.hpp"

// Device cooldown timers are not replicated, so remote replay pawns have no
// local devices to ask. The cooldowns are rebuilt from the pawn's replicated
// flash-event ring and from the cooldown script events playback dispatches.
namespace ReplayCooldowns {
    struct AbilitySlot {
        ETG_EQUIP_POINT point;
        const char* binding;
    };
    inline constexpr std::array<AbilitySlot, 3> kAbilitySlots{{
        {ETG_EQUIP_POINT::EQP_OFFHAND01, "Q"},
        {ETG_EQUIP_POINT::EQP_OFFHAND02, "F"},
        {ETG_EQUIP_POINT::EQP_ALT_FIRE, "RMB"},
    }};

    struct Observed {
        float expiresAt = 0.0f;
        float totalSeconds = 0.0f;
    };

    bool IsAbilitySlot(std::size_t slot);
    // The pawn's world time, or NaN when the world is gone.
    float Clock(ATgPawn* pawn);

    // Clamps a processed-event cursor that a seek left past the ring head.
    void RepairFlashQueue(ATgPawn* pawn);
    // Reads the cooldown events appended to the ring since the last call.
    void ObserveFlashQueue(ATgPawn* pawn);
    // FlashCooldown and FlashCooldownDone script events; zero ends a cooldown.
    void ObserveDeviceEvent(ATgPawn* pawn, int deviceInstanceId, float durationSeconds);
    // FlashedEventCooldown script event; `index` is a slot or a device instance.
    void ObserveFlashedEvent(ATgPawn* pawn, int index, int mode, float durationSeconds);

    bool HasObservedQueue(ATgPawn* pawn);
    const Observed* Find(ATgPawn* pawn, std::size_t slot);
    void Clear();
} // namespace ReplayCooldowns
