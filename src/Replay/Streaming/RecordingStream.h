#pragma once

#include <string>

#include <windows.h>

// Makes one DEMOREC write a recording the publisher can read while it grows:
// the archive is created with read sharing and flushed every 100 ms. Game
// thread only.
namespace ReplayCompat::RecordingStream {
    // Arm immediately before Wolper's DEMOREC dispatch and Finish right after.
    void Arm(bool enabled);
    void Finish();
    void Tick(ULONGLONG now);
    void Stop();
    bool Active();
    const std::string& Message();
} // namespace ReplayCompat::RecordingStream
