#pragma once

#include <string>

// Uploads a growing recording to the relay from a thread-pool worker. The
// worker owns its file handle and HTTP state; the game thread only starts,
// stops and reads the status.
namespace ReplayPublisher {
    // Viewers trail the match by about delaySeconds; longer delays upload
    // longer chunks.
    void Begin(const std::wstring& path, const std::string& name, const std::string& password, int delaySeconds);
    void ChangePassword(const std::string& password);
    // The worker then has 15 seconds to publish the finalized tail.
    void Stop();
    bool Active();
    // The active publication's delay, or zero.
    int DelaySeconds();
    std::string Status();
    // True after a publication ended because the relay refused the publisher key.
    bool KeyRejected();
    // Forgets the outcome of the last publication, for example when the key changes.
    void Reset();
} // namespace ReplayPublisher
