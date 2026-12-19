#pragma once

#include "SDK.hpp"

// Plays recorded packets without their side effects. While a fast-forward is
// running, RPCs in actor bunches are dropped and ReplicatedEvent is deferred,
// then fired once per actor and property when it finishes: the world ends up
// as it was at the last packet, without the effects, sounds and notifications
// on the way there.
//
// A clip's frame 0 replays the history of every channel still open where the
// clip starts (ReplayClipFile), and a forward seek plays every packet up to
// its target in a few ticks (ReplayTransport).
namespace ReplayCompat::FastForward {
    // Before DEMOPLAY of a clip; ends by itself once the driver has played
    // frame 1. Installs the bunch hook on first use.
    void ArmForClip();
    // Until Finish or Disarm. False when the bunch hook is unavailable.
    bool Begin();
    // Fires the deferred events.
    void Finish();
    // Drops the deferred events.
    void Disarm();

    // Playback ProcessEvent filter; true when the call was consumed.
    bool BeforeScript(void* object, SDK::UFunction* function, const void* params);

    // Every game tick: finishes a clip's fast-forward after frame 1.
    void Update();
} // namespace ReplayCompat::FastForward
