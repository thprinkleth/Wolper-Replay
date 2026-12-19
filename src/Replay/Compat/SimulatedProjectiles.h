#pragma once

namespace SDK {
    class AWorldInfo;
    class UFunction;
} // namespace SDK

namespace ReplayCompat::SimulatedProjectiles {
    void OnRecordingStarted();

    // Recording only. Call before ProcessEvent dispatches a script event: the
    // recorder's controller receives every simulated projectile event the
    // server sends, and this mirrors each one into the demo first.
    void BeforeRecordingScript(void* object, const SDK::UFunction* function, const void* params);

    // Recording only. Playback rebuilds these local projectiles from the
    // mirrored events, so their actors stay out of the demo.
    bool IsMirrored(void* projectile);

    // Playback only. Applies a mirrored event to the recorded controller and
    // runs the client's own projectile handler; true when it consumed the call.
    bool ConsumeRecordedEvent(void* object, const void* function, const void* params);

    // Playback only. A projectile the client spawned from a mirrored event; it
    // behaves natively and needs none of the demo projectile repairs.
    bool IsClientSimulated(void* projectile);

    // Playback only. Their mirrored events precede the checkpoint, so nothing
    // would finish projectiles alive across a restore.
    void BeforeSeek(SDK::AWorldInfo* world);
} // namespace ReplayCompat::SimulatedProjectiles
