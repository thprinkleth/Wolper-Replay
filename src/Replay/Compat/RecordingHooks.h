#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::Recording {
    // Scans the recording targets; part of the mandatory signature set.
    bool ResolveTargets();

    // Mandatory before DEMOREC: the marshal must never resolve its connection
    // through the demo driver's ClientConnections[0]. Stays active while the
    // engine still holds a demo driver after the recording flag cleared.
    const HookGroup& MarshalGroup();
    // Client-to-demo recording: actor admission, role repair, synthetic
    // spectator state, projectile tear-off and inbound RPC mirroring.
    const HookGroup& Group();

    bool IsOnRecordingThread();
    void OnActorSpawned(void* actor);
    bool IsTrackedProjectile(void* projectile);
    void ArmProjectileTearOff(void* projectile);
    void MirrorAcceptedInboundRpc(void* object, void* function, const void* params);
    // Writes an RPC into the actor's demo channel only.
    bool SendReplayRpc(void* actor, void* function, const void* params);

    void OnRecordingStarted();
    void OnRecordingStopped();
} // namespace ReplayCompat::Recording
