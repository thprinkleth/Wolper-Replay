#pragma once

#include <string>

#include <windows.h>

#include "SDK.hpp"
#include "src/Replay/ReplayRuntime.h"

// While a replay or stream plays: does the game make sound, and if not,
// where is it lost (Wwise, the game's settings, or Windows). Game thread.
namespace ReplaySoundCheck {
    struct Playback {
        ATgDemoRecSpectator* spectator = nullptr;
        std::string name;
        bool streaming = false;
        // Paused, buffering or seeking, when silence is expected.
        bool held = false;
    };

    void Update(const Playback& playback, ULONGLONG now);
    void Stop();

    ReplayRuntime::SoundVerdict Verdict();
    const std::string& Report();
    const char* Describe(ReplayRuntime::SoundVerdict verdict);
} // namespace ReplaySoundCheck
