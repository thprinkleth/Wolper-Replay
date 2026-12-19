#pragma once

#include <string>

#include "src/Replay/Streaming/ReplayRelay.h"

// Watches a relayed stream through the game's own stream consumer: DEMOPLAY
// stream<ID> creates a native driver, and the hooks here point only that
// driver's chunk fetches at the relay. Game-thread API; the fetch hook runs
// on the engine's downloader thread.
namespace ReplayCompat::StreamPlayback {
    bool Prepare(std::string& error, int streamId, const ReplayRelay::Config& relay = ReplayRelay::GetConfig());
    // Arm immediately before the DEMOPLAY dispatch; FinishDispatch confirms
    // the driver and starts tracking its worker.
    void Arm();
    bool FinishDispatch(std::string& error);
    bool Active();
    // Set when the relay or the validator rejected the stream.
    std::string Error();
    bool Pending();
    bool Buffering();
    bool Complete();
    void Cancel();
    // Waits for native playback and the worker to end, then deletes this
    // session's cache file. False while either is still alive.
    bool Release();
} // namespace ReplayCompat::StreamPlayback
