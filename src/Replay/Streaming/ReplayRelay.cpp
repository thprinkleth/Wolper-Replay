#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"
#include <array>
#include <algorithm>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <windows.h>
#include <winhttp.h>

namespace ReplayRelay {
    namespace {
        std::mutex mutex;
        Config configs[2];
        Config& Slot(const Role role) {
            return configs[role == Role::Share ? 1 : 0];
        }
        std::wstring Wide(const std::string& value) {
            const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
            if (!count && !value.empty()) throw std::runtime_error("Invalid relay text.");
            std::wstring result(count, 0);
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), count);
            return result;
        }
        struct Address {
            std::wstring host, prefix;
            INTERNET_PORT port;
            bool secure;
        };
        Address Parse(const Config& value) {
            if (value.url.empty() || value.url.size() > 512 || value.token.size() > 256 || std::any_of(value.url.begin(), value.url.end(), [](unsigned char c) { return c <= 32 || c == 127; }) || std::any_of(value.token.begin(), value.token.end(), [](unsigned char c) { return c < 33 || c > 126; })) throw std::runtime_error("Invalid relay address or room key.");
            const auto url = Wide(value.url);
            URL_COMPONENTS parts{};
            parts.dwStructSize = sizeof(parts);
            parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
            if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts) || !parts.dwHostNameLength || parts.dwExtraInfoLength || parts.dwUserNameLength || parts.dwPasswordLength || (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) throw std::runtime_error("Enter an HTTP(S) relay address without credentials or a query.");
            Address result{{parts.lpszHostName, parts.dwHostNameLength}, {parts.lpszUrlPath, parts.dwUrlPathLength}, parts.nPort, parts.nScheme == INTERNET_SCHEME_HTTPS};
            if (!result.secure && result.host != L"127.0.0.1" && result.host != L"[::1]" && result.host != L"::1") throw std::runtime_error("Remote relays require HTTPS. HTTP is supported on localhost only.");
            while (!result.prefix.empty() && result.prefix.back() == L'/')
                result.prefix.pop_back();
            return result;
        }
        struct Handle {
            HINTERNET value = nullptr;
            ~Handle() {
                if (value) WinHttpCloseHandle(value);
            }
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
            explicit Handle(HINTERNET handle = nullptr) : value(handle) {}
        };
        struct Transport {
            Config config;
            Handle session;
            Handle connection;
            Transport(const Config& value, const Address& address) : config(value), session(WinHttpOpen(L"Wolper Replay Relay/1", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)) {
                if (!session.value) throw std::runtime_error("Cannot open the replay relay connection.");
                if (!WinHttpSetTimeouts(session.value, 1500, 1500, 1500, 1500)) throw ProtocolError("Cannot apply relay timeouts.");
                connection.value = WinHttpConnect(session.value, address.host.c_str(), address.port, 0);
                if (!connection.value) throw std::runtime_error("Cannot connect to the replay relay.");
            }
        };
        std::mutex transportMutex;
        std::vector<std::shared_ptr<Transport>> transports;
        std::shared_ptr<Transport> GetTransport(const Config& config, const Address& address) {
            std::scoped_lock lock(transportMutex);
            const auto found = std::find_if(transports.begin(), transports.end(), [&](const auto& candidate) { return candidate->config == config; });
            if (found != transports.end()) return *found;
            auto result = std::make_shared<Transport>(config, address);
            if (transports.size() == 4) transports.erase(transports.begin());
            transports.push_back(result);
            return result;
        }
    } // namespace
    Config GetConfig(const Role role) {
        std::scoped_lock lock(mutex);
        return Slot(role);
    }
    bool Validate(const Config& value, std::string& error) {
        try {
            Parse(value);
            error.clear();
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
    bool Configure(const Config& value, std::string& error, const Role role) {
        try {
            if (!value.url.empty()) Parse(value);
            std::scoped_lock lock(mutex, transportMutex);
            const auto previous = Slot(role);
            Slot(role) = value;
            if (role == Role::Watch) {
                Slot(role).token.clear();
                Slot(role).streamId = 0;
            }
            if (previous != Slot(role)) std::erase_if(transports, [&](const auto& transport) { return transport->config == previous; });
            error.clear();
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
    Response Request(const Config& value, const wchar_t* method, const std::string& path, const std::vector<std::uint8_t>& body, std::size_t limit, const std::function<bool()>& cancelled, const std::string& uploadKey) {
        const auto address = Parse(value);
        if (value.streamId) {
            // A stream password never authorizes the catalog or another stream.
            if (value.streamId < 1 || value.streamId > 2000000000 || value.token.empty() || std::wstring_view(method) != L"GET" || !uploadKey.empty() || !body.empty()) throw ProtocolError("Invalid stream access request.");
            const auto query = path.find('?');
            if (query != std::string::npos && path.substr(query) != "?wait=1") throw ProtocolError("Invalid stream access route.");
            try {
                if (ReplayStreamValidation::ParseRoute(std::string_view(path).substr(0, query)).id != value.streamId) throw ProtocolError("Stream access belongs to another stream.");
            } catch (const std::exception&) {
                throw ProtocolError("Stream access belongs to another route.");
            }
        }
        if (!uploadKey.empty() && (uploadKey.size() != 64 || uploadKey.find_first_not_of("0123456789abcdef") != std::string::npos)) throw ProtocolError("Invalid upload credential.");
        if (path.empty() || path.front() != '/' || path.size() > 512 || body.size() > 4 * 1024 * 1024 + 20 || std::any_of(path.begin(), path.end(), [](unsigned char c) { return c <= 32 || c >= 127; })) throw ProtocolError("Invalid relay request.");
        const auto check = [&] {
            if (cancelled && cancelled()) throw std::runtime_error("Stream request cancelled.");
        };
        check();
        // Workers own separate request handles; this reference protects their parent
        // session and connection even if configuration changes during a request.
        const auto transport = GetTransport(value, address);
        const auto route = address.prefix + Wide(path);
        Handle request{WinHttpOpenRequest(transport->connection.value, method, route.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, address.secure ? WINHTTP_FLAG_SECURE : 0)};
        if (!request.value) throw std::runtime_error("Cannot create the replay request.");
        const bool passwordRequest = (std::wstring_view(method) == L"POST" && (path == "/v1/streams" || (path.starts_with("/v1/streams/") && path.ends_with("/watch")))) || (std::wstring_view(method) == L"PATCH" && path.starts_with("/v1/streams/") && path.ends_with("/password"));
        // Password hashing can take longer on the CPU-limited relay. Override only
        // this request; playback requests retain their short session timeouts.
        if (passwordRequest && !WinHttpSetTimeouts(request.value, 1500, 1500, 1500, 5000)) throw ProtocolError("Cannot apply password request timeouts.");
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES;
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) || !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) throw ProtocolError("Cannot apply relay security settings.");
        const bool jsonBody = std::wstring_view(method) == L"POST" || std::wstring_view(method) == L"PATCH";
        std::wstring headers = jsonBody ? L"Content-Type: application/json\r\n" : L"Content-Type: application/octet-stream\r\n";
        if (!value.token.empty()) headers += L"Authorization: Bearer " + Wide(value.token) + L"\r\n";
        if (!uploadKey.empty()) headers += L"X-Replay-Upload-Key: " + Wide(uploadKey) + L"\r\n";
        check();
        if (!WinHttpSendRequest(request.value, headers.c_str(), static_cast<DWORD>(headers.size()), body.empty() ? nullptr : const_cast<std::uint8_t*>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) || !WinHttpReceiveResponse(request.value, nullptr)) throw std::runtime_error("Replay relay is unreachable or the request timed out.");
        Response result;
        DWORD size = sizeof(result.status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &size, WINHTTP_NO_HEADER_INDEX)) throw std::runtime_error("Invalid relay response.");
        // Error messages can be larger than a 12/20-byte replay header. Preserve
        // their status for access revocation and bounded rate-limit retries.
        const std::size_t responseLimit = result.status >= 200 && result.status < 300 ? limit : 4096;
        const auto deadline = GetTickCount64() + 10000;
        std::array<std::uint8_t, 65536> buffer{};
        for (;;) {
            check();
            DWORD count = 0;
            if (GetTickCount64() >= deadline || !WinHttpReadData(request.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count)) throw std::runtime_error("Reading replay data timed out.");
            if (!count) break;
            if (result.body.size() + count > responseLimit) throw ProtocolError("Relay response exceeds the size limit.");
            result.body.insert(result.body.end(), buffer.begin(), buffer.begin() + count);
        }
        check();
        return result;
    }
    void CheckJsonDepth(const std::vector<std::uint8_t>& body) {
        int depth = 0;
        bool quoted = false, escape = false;
        for (const auto c : body) {
            if (quoted) {
                if (escape)
                    escape = false;
                else if (c == '\\')
                    escape = true;
                else if (c == '"')
                    quoted = false;
            } else if (c == '"')
                quoted = true;
            else if (c == '[' || c == '{') {
                if (++depth > 16) throw ProtocolError("Relay JSON nesting exceeds the limit.");
            } else if (c == ']' || c == '}') {
                if (--depth < 0) throw ProtocolError("Invalid relay JSON nesting.");
            }
        }
        if (depth || quoted) throw ProtocolError("Incomplete relay JSON.");
    }
} // namespace ReplayRelay
