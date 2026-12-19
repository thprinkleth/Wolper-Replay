#pragma once

#include <memory>

#include <windows.h>

#include "SDK.hpp"
#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/Runtime/ReplayLibrary.h"

// Pause, speed and seeking on a validated demo spectator. A seek restores the
// engine's latest full-world rewind point (checkpoint) before its target when
// it has to go back, then plays the packets up to the target in one tick
// with the world paused and the recorded effects filtered (FastForward).
namespace ReplayTransport {
    struct Context {
        AWorldInfo* world = nullptr;
        ATgDemoRecSpectator* controller = nullptr;
    };

    // `timeline` maps frames to seconds for the status; streams pass none and
    // cannot seek.
    void BeginPlayback(std::shared_ptr<const ReplayLibrary::Timeline> timeline, bool seekable);
    void EndPlayback();

    // Game-thread tick: keeps the local playback driver on one-second
    // checkpoints with room for a whole match, and restores its settings when
    // playback ends.
    void Update(bool localPlaybackActive);

    // Jumps to a point on the timeline, 0 to 1. True when a checkpoint
    // restore replaced the world.
    bool Seek(const Context& context, float fraction);
    // Jumps `seconds` back or ahead of the playhead, or of a running jump's
    // target. True when a checkpoint restore replaced the world.
    bool SeekBy(const Context& context, float seconds);
    // Every game tick: plays the next step of a forward seek.
    void UpdateSeek();
    bool TogglePause(const Context& context);
    bool SetPaused(const Context& context, bool paused);
    bool SetSpeed(const Context& context, float speed);
    // Remembers the current speed before a pause that must restore it.
    void RememberSpeed(const Context& context);

    void FillStatus(ReplayRuntime::Snapshot& snapshot, const Context& context, ULONGLONG now);
} // namespace ReplayTransport
