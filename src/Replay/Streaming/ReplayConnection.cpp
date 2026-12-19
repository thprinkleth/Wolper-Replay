#include "src/Replay/Streaming/ReplayConnection.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <windows.h>
#include <wincrypt.h>

#include "ext/json.hpp"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamCatalog.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"

namespace ReplayConnection {
    namespace {
        // Optional DPAPI entropy: another process of the same user must also know it.
        constexpr char kEntropy[] = "Wolper.Replay.RelayKey.v1";
        constexpr std::size_t kSealedLimit = 4096;
        constexpr char kSecureScheme[] = "https://";
        constexpr char kRelayPath[] = "/replay-relay";

        std::mutex g_mutex;
        std::string g_server;
        std::string g_savedKey;
        CheckState g_check;
        // Advances whenever the connection changes, so an older check's result is dropped.
        std::uint64_t g_generation = 0;
        CheckState g_watchCheck;
        std::uint64_t g_watchGeneration = 0;

        struct Work {
            HMODULE module = nullptr;
            // An empty token checks only the server.
            ReplayRelay::Config relay;
            std::uint64_t generation = 0;
            ~Work() {
                if (!relay.token.empty()) SecureZeroMemory(relay.token.data(), relay.token.size());
            }
        };

        DATA_BLOB EntropyBlob() {
            return {static_cast<DWORD>(sizeof(kEntropy) - 1), reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy))};
        }

        // Both return an empty string on failure.
        std::string Protect(const std::string& token) {
            if (token.empty()) return {};
            DATA_BLOB input{static_cast<DWORD>(token.size()), reinterpret_cast<BYTE*>(const_cast<char*>(token.data()))};
            DATA_BLOB entropy = EntropyBlob();
            DATA_BLOB output{};
            if (!CryptProtectData(&input, L"Wolper replay relay key", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};

            std::string sealed;
            DWORD length = 0;
            constexpr DWORD kFormat = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
            if (CryptBinaryToStringA(output.pbData, output.cbData, kFormat, nullptr, &length) && length) {
                sealed.resize(length);
                if (CryptBinaryToStringA(output.pbData, output.cbData, kFormat, sealed.data(), &length)) {
                    sealed.resize(length);
                } else {
                    sealed.clear();
                }
            }
            LocalFree(output.pbData);
            return sealed.size() <= kSealedLimit ? sealed : std::string{};
        }

        std::string Unprotect(const std::string& sealed) {
            if (sealed.empty() || sealed.size() > kSealedLimit) return {};
            DWORD size = 0;
            if (!CryptStringToBinaryA(sealed.data(), static_cast<DWORD>(sealed.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr) || !size) return {};
            std::vector<BYTE> bytes(size);
            if (!CryptStringToBinaryA(sealed.data(), static_cast<DWORD>(sealed.size()), CRYPT_STRING_BASE64, bytes.data(), &size, nullptr, nullptr)) return {};

            DATA_BLOB input{size, bytes.data()};
            DATA_BLOB entropy = EntropyBlob();
            DATA_BLOB output{};
            if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};

            std::string token(reinterpret_cast<const char*>(output.pbData), output.cbData);
            SecureZeroMemory(output.pbData, output.cbData);
            LocalFree(output.pbData);
            const bool printable = !token.empty() && token.size() <= 256 && std::all_of(token.begin(), token.end(), [](const unsigned char c) { return c >= 33 && c <= 126; });
            return printable ? token : std::string{};
        }

        // An empty key disconnects.
        bool Apply(const std::string& server, const std::string& key, std::string& error) {
            if (!ReplayRelay::Configure({.url = server, .token = key}, error, ReplayRelay::Role::Share)) return false;
            // The last publication's outcome belonged to the previous key.
            ReplayPublisher::Reset();
            return true;
        }

        void CheckServer(const std::string& server) {
            ReplayRelay::Response response;
            try {
                response = ReplayRelay::Request({.url = server}, L"GET", "/streams");
            } catch (const std::exception&) {
                throw std::runtime_error("Can't reach this server.");
            }
            nlohmann::json document;
            try {
                if (response.status != 200) throw std::runtime_error("Unexpected status.");
                ReplayRelay::CheckJsonDepth(response.body);
                document = nlohmann::json::parse(response.body);
            } catch (const std::exception&) {
                throw std::runtime_error("This is not a replay server.");
            }
            const auto protocol = document.is_object() ? document.find("protocol") : document.end();
            if (protocol == document.end() || *protocol != ReplayStreamValidation::Protocol) throw std::runtime_error("This server runs another replay version.");
        }

        // The relay has no route that only checks a key. It checks the key of a
        // new stream before reading its description, so rejecting an empty
        // description proves the key without starting a stream.
        void CheckKey(const ReplayRelay::Config& relay) {
            constexpr std::string_view kEmptyDescription = "{}";
            unsigned status = 0;
            try {
                status = ReplayRelay::Request(relay, L"POST", "/v1/streams", {kEmptyDescription.begin(), kEmptyDescription.end()}).status;
            } catch (const std::exception&) {
                throw std::runtime_error("Can't reach this server.");
            }
            if (status == 401 || status == 403) throw std::runtime_error("The server did not accept this key.");
            if (status == 429) throw std::runtime_error("The server is busy. Try again in a moment.");
            if (status != 400) throw std::runtime_error("The server could not check this key.");
        }

        void CALLBACK RunCheck(PTP_CALLBACK_INSTANCE instance, void* context) {
            const std::unique_ptr<Work> work(static_cast<Work*>(context));
            FreeLibraryWhenCallbackReturns(instance, work->module);
            std::string error;
            try {
                CheckServer(work->relay.url);
                if (!work->relay.token.empty()) CheckKey(work->relay);
            } catch (const std::exception& e) {
                error = e.what();
            } catch (...) {
                error = "The check failed.";
            }

            std::scoped_lock lock(g_mutex);
            if (work->generation != g_generation) return;
            if (error.empty()) {
                if (work->relay.token.empty()) {
                    g_server = work->relay.url;
                    g_savedKey.clear();
                }
                if (Apply(g_server, work->relay.token, error)) g_savedKey = work->relay.token;
            }
            g_check = {false, error};
        }

        void CALLBACK RunWatchCheck(PTP_CALLBACK_INSTANCE instance, void* context) {
            const std::unique_ptr<Work> work(static_cast<Work*>(context));
            FreeLibraryWhenCallbackReturns(instance, work->module);
            std::string error;
            try {
                CheckServer(work->relay.url);
            } catch (const std::exception& e) {
                error = e.what();
            } catch (...) {
                error = "The check failed.";
            }

            std::scoped_lock lock(g_mutex);
            if (work->generation != g_watchGeneration) return;
            if (error.empty() && ReplayRelay::Configure(work->relay, error)) ReplayStreamCatalog::Restart();
            g_watchCheck = {false, error};
        }

        // The worker holds a module reference until it returns.
        bool Submit(std::unique_ptr<Work> work, const PTP_SIMPLE_CALLBACK callback) {
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(callback), &work->module)) return false;
            if (!TrySubmitThreadpoolCallback(callback, work.get(), nullptr)) {
                FreeLibrary(work->module);
                return false;
            }
            work.release();
            return true;
        }

        // Caller holds g_mutex.
        void StartCheck(ReplayRelay::Config relay) {
            auto work = std::make_unique<Work>();
            work->relay = std::move(relay);
            work->generation = ++g_generation;
            g_check = {true, {}};
            if (!Submit(std::move(work), RunCheck)) g_check = {false, "Cannot start the connection check."};
        }

        // Caller holds g_mutex.
        void Fail(const std::string& error) {
            ++g_generation;
            g_check = {false, error};
        }
    } // namespace

    bool Connected() {
        return !ReplayRelay::GetConfig(ReplayRelay::Role::Share).token.empty();
    }

    bool HasSavedKey() {
        std::scoped_lock lock(g_mutex);
        return !g_savedKey.empty();
    }

    std::string CompleteServer(std::string_view typed) {
        while (!typed.empty() && typed.front() == ' ')
            typed.remove_prefix(1);
        while (!typed.empty() && typed.back() == ' ')
            typed.remove_suffix(1);
        if (typed.empty() || typed.find("://") != std::string_view::npos) return std::string(typed);

        std::string server = kSecureScheme + std::string(typed);
        while (server.back() == '/')
            server.pop_back();
        if (server.find('/', sizeof(kSecureScheme) - 1) == std::string::npos) server += kRelayPath;
        return server;
    }

    std::string Server() {
        std::scoped_lock lock(g_mutex);
        return g_server;
    }

    void ChooseServer(const std::string_view typed) {
        const ReplayRelay::Config relay{.url = CompleteServer(typed)};
        std::string error;
        std::scoped_lock lock(g_mutex);
        if (relay.url.empty()) return Fail("Enter a server address.");
        if (!ReplayRelay::Validate(relay, error)) return Fail("This is not a valid server address.");
        StartCheck(relay);
    }

    void Connect(const std::string& key) {
        std::scoped_lock lock(g_mutex);
        const ReplayRelay::Config relay{.url = g_server, .token = key.empty() ? g_savedKey : key};
        std::string error;
        if (relay.url.empty()) return Fail("Choose a server first.");
        if (relay.token.empty()) return Fail("Enter a key.");
        if (!ReplayRelay::Validate(relay, error)) return Fail("This is not a valid key.");
        StartCheck(relay);
    }

    CheckState Check() {
        std::scoped_lock lock(g_mutex);
        return g_check;
    }

    void Disconnect() {
        std::scoped_lock lock(g_mutex);
        Fail({});
        std::string error;
        Apply(g_server, {}, error);
    }

    void Forget() {
        std::scoped_lock lock(g_mutex);
        Fail({});
        g_savedKey.clear();
        std::string error;
        Apply(g_server, {}, error);
    }

    std::string SealedKey() {
        std::scoped_lock lock(g_mutex);
        return Protect(g_savedKey);
    }

    void Restore(const std::string& server, const std::string& sealedKey, const bool connect) {
        std::string key = Unprotect(sealedKey);
        ReplayRelay::Config relay{.url = server};
        std::string error;
        // A key only works with its server, so it can't outlive a missing address.
        if (relay.url.empty() || !ReplayRelay::Validate(relay, error)) {
            relay.url.clear();
            key.clear();
        }

        std::scoped_lock lock(g_mutex);
        Fail({});
        g_server = relay.url;
        g_savedKey = key;
        if (!Apply(g_server, connect ? key : std::string{}, error)) Apply(g_server, {}, error);
    }

    std::string WatchServer() {
        return ReplayRelay::GetConfig(ReplayRelay::Role::Watch).url;
    }

    void ChooseWatchServer(const std::string_view typed) {
        auto work = std::make_unique<Work>();
        work->relay.url = CompleteServer(typed);
        std::string error;
        std::scoped_lock lock(g_mutex);
        work->generation = ++g_watchGeneration;
        if (work->relay.url.empty()) {
            g_watchCheck = {false, "Enter a server address."};
            return;
        }
        if (!ReplayRelay::Validate(work->relay, error)) {
            g_watchCheck = {false, "This is not a valid server address."};
            return;
        }
        g_watchCheck = {true, {}};
        if (!Submit(std::move(work), RunWatchCheck)) g_watchCheck = {false, "Cannot start the connection check."};
    }

    CheckState WatchCheck() {
        std::scoped_lock lock(g_mutex);
        return g_watchCheck;
    }

    void RestoreWatchServer(const std::string& server) {
        std::string error;
        if (!ReplayRelay::Configure({.url = server}, error)) ReplayRelay::Configure({}, error);
        ReplayStreamCatalog::Restart();
        std::scoped_lock lock(g_mutex);
        ++g_watchGeneration;
        g_watchCheck = {};
    }
} // namespace ReplayConnection
