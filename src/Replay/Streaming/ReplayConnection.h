#pragma once

#include <string>
#include <string_view>

namespace ReplayConnection {
    // The publishing connection: the server chosen in Publisher setup and a
    // remembered access key for it. Stream passwords and their temporary access
    // tokens remain in memory.
    bool Connected();
    bool HasSavedKey();

    // The full server URL for what the player typed: a bare host or IP gets
    // HTTPS and the relay path, a URL with a scheme is used as typed.
    std::string CompleteServer(std::string_view typed);
    // The publishing server's URL; empty until one is chosen.
    std::string Server();
    // Checks on a worker that a replay server answers at `typed`, then makes it
    // the publishing server and drops the key that belonged to the old one.
    void ChooseServer(std::string_view typed);
    // Checks `key`, or the remembered key when `key` is empty, with the
    // publishing server on a worker; connects and remembers it when accepted.
    void Connect(const std::string& key);

    struct CheckState {
        bool pending = false;
        // The last check's error, or empty.
        std::string error;
    };
    CheckState Check();

    // Drops the connection but keeps the remembered key.
    void Disconnect();
    // Drops the connection and the remembered key.
    void Forget();

    // Settings persistence. The key is a DPAPI blob bound to the current
    // Windows user; empty when no key is remembered.
    std::string SealedKey();
    void Restore(const std::string& server, const std::string& sealedKey, bool connect);

    // The server whose streams Live lists, separate from the publishing server.
    // Watching needs no key. Empty until one is chosen.
    std::string WatchServer();
    // Checks on a worker that a replay server answers at `typed`, then lists its
    // streams.
    void ChooseWatchServer(std::string_view typed);
    CheckState WatchCheck();
    void RestoreWatchServer(const std::string& server);
} // namespace ReplayConnection
