#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "src/Replay/Streaming/ReplayRelay.h"

namespace ReplayStreamCatalog {
    struct Match {
        ReplayRelay::Config relay;
        int id = 0;
        std::string name;
        std::string publisherName;
        std::string status;
        std::string error;
        double seconds = 0;
        int chunks = 0;
        // How far the relay holds the stream behind the live match.
        int delaySeconds = 0;
        bool ready = false;
        bool finished = false;
        bool passwordRequired = false;
        bool unlocked = false;
    };

    struct Catalog {
        // The connection this result was fetched with.
        ReplayRelay::Config relay;
        std::vector<Match> matches;
        std::string error;
        std::uint64_t updatedAt = 0;
        bool loading = false;
    };

    struct UnlockState {
        int id = 0;
        bool pending = false;
        bool succeeded = false;
        std::string error;
    };

    // Passwords are submitted once and never persisted with Replay settings.
    void Unlock(int id, const std::string& password);
    UnlockState GetUnlockState();
    void ForgetUnlock(int id);

    // Only owned HTTP/JSON data crosses the thread-pool callback boundary.
    void Refresh();
    // Drops the current result and lets the next Refresh fetch immediately.
    void Restart();
    Catalog GetCatalog();
    bool FindReady(int id, Match& match);
} // namespace ReplayStreamCatalog
