#pragma once

#include <string>
#include <vector>

// What Windows receives from this process: each of its audio sessions, the
// session's volume in the Windows mixer, its device, and its output level.
namespace SoundOutputMeter {
    struct Session {
        std::string device;
        bool defaultDevice = false;
        // Percentages.
        int deviceVolume = 0;
        bool deviceMuted = false;
        int volume = 0;
        bool muted = false;
        bool active = false;
        // Loudest sample of the last kWindowMs, 0 to 1.
        float peak = 0.0f;
    };

    constexpr unsigned kWindowMs = 5000;

    struct Reading {
        // A first scan of the devices finished.
        bool ready = false;
        std::string problem;
        std::vector<Session> sessions;
    };

    // Samples on a worker thread until Stop, which does not wait for it.
    void Start();
    void Stop();
    Reading Latest();
} // namespace SoundOutputMeter
