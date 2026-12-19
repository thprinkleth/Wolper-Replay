#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <stdexcept>
#include <vector>

namespace ReplayRelay {
    struct ProtocolError : std::runtime_error {
        using std::runtime_error::runtime_error;
    };
    struct Config {
        // Empty until the player chooses a server.
        std::string url;
        std::string token;
        // Nonzero only for a temporary token authorized for this stream.
        int streamId = 0;
        bool operator==(const Config&) const = default;
    };
    struct Response {
        unsigned status = 0;
        std::vector<std::uint8_t> body;
    };
    // Public watching is anonymous; publishing has its own credential/config.
    enum class Role {
        Watch,
        Share
    };
    Config GetConfig(Role role = Role::Watch);
    // Checks an address and key without applying them.
    bool Validate(const Config& config, std::string& error);
    bool Configure(const Config& config, std::string& error, Role role = Role::Watch);
    // Worker threads only. HTTPS is required except for explicit loopback hosts.
    Response Request(const Config&, const wchar_t* method, const std::string& path, const std::vector<std::uint8_t>& body = {}, std::size_t limit = 65536, const std::function<bool()>& cancelled = {}, const std::string& uploadKey = {});
    void CheckJsonDepth(const std::vector<std::uint8_t>& body);
} // namespace ReplayRelay
