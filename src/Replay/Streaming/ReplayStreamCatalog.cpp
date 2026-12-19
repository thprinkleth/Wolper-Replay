#include "src/Replay/Streaming/ReplayStreamCatalog.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <windows.h>

#include "ext/json.hpp"
#include "src/Replay/Streaming/ReplayStreamValidation.h"

namespace ReplayStreamCatalog {
    namespace {
        std::mutex g_mutex;
        Catalog g_catalog;
        ULONGLONG g_lastRequest = 0;
        std::uint64_t g_generation = 0;
        UnlockState g_unlock;
        struct Access {
            Match match;
            std::int64_t expiresAt;
        };
        std::vector<Access> g_access;
        struct Work {
            HMODULE module = nullptr;
            ReplayRelay::Config relay;
            std::uint64_t generation = 0;
            int id = 0;
            std::string password;
            ~Work() {
                if (!password.empty()) SecureZeroMemory(password.data(), password.size());
            }
        };

        std::int64_t EpochMilliseconds() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        Match ParseMatch(const nlohmann::json& row, const ReplayRelay::Config& relay, const bool unlocked = false) {
            Match match;
            match.relay = relay;
            if (!row.at("id").is_number_integer() || !row.at("chunks").is_number_integer() || !row.at("delaySeconds").is_number_integer()) throw std::runtime_error("Invalid numeric match details.");
            const auto id = row.at("id").get<std::int64_t>();
            const auto chunks = row.at("chunks").get<std::int64_t>();
            const auto delay = row.at("delaySeconds").get<std::int64_t>();
            if (id < 1 || id > 2000000000 || chunks < 0 || chunks > 32768) throw std::runtime_error("Invalid stream identifier or chunk count.");
            if (delay < ReplayStreamValidation::MinDelaySeconds || delay > ReplayStreamValidation::MaxDelaySeconds) throw std::runtime_error("Invalid stream delay.");
            match.id = static_cast<int>(id);
            match.chunks = static_cast<int>(chunks);
            match.delaySeconds = static_cast<int>(delay);
            match.name = row.at("name").get<std::string>();
            match.publisherName = row.value("publisherName", std::string{});
            if (match.publisherName.size() > 320 || std::any_of(match.publisherName.begin(), match.publisherName.end(), [](unsigned char c) { return c < 32 || c == 127; })) throw std::runtime_error("Invalid publisher name.");
            match.status = row.at("status").get<std::string>();
            match.error = row.at("error").get<std::string>();
            match.seconds = row.at("seconds").get<double>();
            match.ready = row.at("ready").get<bool>();
            match.finished = row.at("finished").get<bool>();
            match.passwordRequired = row.at("passwordRequired").get<bool>();
            match.unlocked = unlocked;
            if (match.name.size() > 512 || match.status.size() > 128 || match.error.size() > 1024 || !std::isfinite(match.seconds) || match.seconds < 0 || match.seconds > 2100) throw std::runtime_error("Invalid match details.");
            if (match.passwordRequired && !unlocked) {
                // Keep the public publisher name, but hide protected match details.
                match.name = "Password-protected stream";
                match.chunks = 0;
                match.seconds = 0;
            } else {
                match.ready = match.ready && match.chunks >= 2;
            }
            match.ready = match.ready && match.error.empty();
            return match;
        }

        Catalog Fetch(const ReplayRelay::Config& relay) {
            Catalog result;
            result.relay = relay;
            const auto response = ReplayRelay::Request(relay, L"GET", "/streams");
            if (response.status != 200) throw std::runtime_error("The replay relay did not return a match list.");
            ReplayRelay::CheckJsonDepth(response.body);
            const auto document = nlohmann::json::parse(response.body);
            if (document.at("protocol") != ReplayStreamValidation::Protocol || document.at("build") != nlohmann::json::array({10897, 1532151})) throw std::runtime_error("The relay uses an incompatible replay version.");
            const auto& matches = document.at("streams");
            if (!matches.is_array() || matches.size() > 16) throw std::runtime_error("Invalid match list.");
            for (const auto& row : matches) {
                auto match = ParseMatch(row, relay);
                if (std::any_of(result.matches.begin(), result.matches.end(), [&](const Match& prior) { return prior.id == match.id; })) throw std::runtime_error("Duplicate stream identifier.");
                result.matches.push_back(std::move(match));
            }
            result.updatedAt = GetTickCount64();
            return result;
        }

        void CALLBACK Load(PTP_CALLBACK_INSTANCE instance, void* context) {
            const std::unique_ptr<Work> work(static_cast<Work*>(context));
            FreeLibraryWhenCallbackReturns(instance, work->module);
            Catalog result;
            result.relay = work->relay;
            try {
                result = Fetch(work->relay);
            } catch (const std::exception& error) {
                result.error = error.what();
            } catch (...) {
                result.error = "Unable to read streamable matches.";
            }
            std::scoped_lock lock(g_mutex);
            if (work->generation != g_generation || work->relay != ReplayRelay::GetConfig()) return;
            g_catalog = std::move(result);
        }

        void CALLBACK UnlockWorker(PTP_CALLBACK_INSTANCE instance, void* context) {
            const std::unique_ptr<Work> work(static_cast<Work*>(context));
            FreeLibraryWhenCallbackReturns(instance, work->module);
            Access access;
            std::string error;
            try {
                auto text = nlohmann::json({{"password", work->password}}).dump();
                const auto response = ReplayRelay::Request(work->relay, L"POST", "/v1/streams/" + std::to_string(work->id) + "/watch", {text.begin(), text.end()});
                SecureZeroMemory(text.data(), text.size());
                if (response.status == 401 || response.status == 403) throw std::runtime_error("Incorrect stream password.");
                if (response.status == 429) throw std::runtime_error("Too many password attempts. Wait before trying again.");
                if (response.status != 200) throw std::runtime_error("This stream is unavailable or could not be unlocked.");
                ReplayRelay::CheckJsonDepth(response.body);
                const auto document = nlohmann::json::parse(response.body);
                if (document.at("protocol") != ReplayStreamValidation::Protocol || !document.at("expiresAt").is_number_integer()) throw std::runtime_error("Invalid stream access response.");
                access.expiresAt = document.at("expiresAt").get<std::int64_t>();
                const auto now = EpochMilliseconds();
                const auto token = document.at("token").get<std::string>();
                if (access.expiresAt <= now || access.expiresAt > now + 40ll * 60 * 1000 || token.empty() || token.size() > 256 || std::any_of(token.begin(), token.end(), [](unsigned char c) { return c < 33 || c > 126; })) throw std::runtime_error("Invalid stream access credential.");
                access.match = ParseMatch(document.at("stream"), work->relay, true);
                if (access.match.id != work->id || !access.match.passwordRequired) throw std::runtime_error("Stream access identity changed.");
                access.match.relay.token = token;
                access.match.relay.streamId = work->id;
            } catch (const std::exception& e) {
                error = e.what();
            } catch (...) {
                error = "Unable to unlock this stream.";
            }
            std::scoped_lock lock(g_mutex);
            if (work->generation != g_generation || work->relay != ReplayRelay::GetConfig()) return;
            g_unlock = {work->id, false, error.empty(), error};
            if (!error.empty()) return;
            std::erase_if(g_access, [&](const Access& prior) { return prior.match.id == work->id || prior.expiresAt <= EpochMilliseconds(); });
            if (g_access.size() >= 16) g_access.erase(g_access.begin());
            g_access.push_back(std::move(access));
        }

        bool Submit(std::unique_ptr<Work> work, PTP_SIMPLE_CALLBACK callback) {
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(callback), &work->module)) return false;
            if (!TrySubmitThreadpoolCallback(callback, work.get(), nullptr)) {
                FreeLibrary(work->module);
                return false;
            }
            work.release();
            return true;
        }

        auto FindAccess(const int id) {
            return std::find_if(g_access.begin(), g_access.end(), [&](const Access& access) { return access.match.id == id && access.expiresAt > EpochMilliseconds() && access.match.relay.url == g_catalog.relay.url; });
        }
    } // namespace

    void Refresh() {
        std::scoped_lock lock(g_mutex);
        ReplayRelay::Config relay = ReplayRelay::GetConfig();
        if (relay.url.empty()) return;
        const auto now = GetTickCount64();
        if (g_catalog.loading || now - g_lastRequest < 3000) return;
        g_lastRequest = now;
        auto work = std::make_unique<Work>();
        work->relay = std::move(relay);
        work->generation = g_generation;
        g_catalog.loading = true;
        if (!Submit(std::move(work), Load)) {
            g_catalog.loading = false;
            g_catalog.error = "Cannot refresh streamable matches.";
        }
    }

    void Restart() {
        std::scoped_lock lock(g_mutex);
        ++g_generation;
        g_catalog = {};
        g_unlock = {};
        g_access.clear();
        g_lastRequest = 0;
    }

    Catalog GetCatalog() {
        std::scoped_lock lock(g_mutex);
        auto catalog = g_catalog;
        for (auto& row : catalog.matches) {
            if (!row.passwordRequired) continue;
            const auto access = FindAccess(row.id);
            if (access == g_access.end()) continue;
            row.unlocked = true;
            row.name = access->match.name;
            row.chunks = access->match.chunks;
            row.seconds = access->match.seconds;
        }
        return catalog;
    }

    bool FindReady(const int id, Match& match) {
        std::scoped_lock lock(g_mutex);
        if (!g_catalog.error.empty() || !g_catalog.updatedAt || GetTickCount64() - g_catalog.updatedAt > 10000 || g_catalog.relay != ReplayRelay::GetConfig()) return false;
        for (const auto& candidate : g_catalog.matches) {
            if (candidate.id != id || !candidate.ready) continue;
            if (!candidate.passwordRequired) {
                match = candidate;
                return true;
            }
            const auto access = FindAccess(id);
            if (access == g_access.end()) return false;
            match = access->match;
            match.ready = candidate.ready;
            return true;
        }
        return false;
    }

    void Unlock(const int id, const std::string& password) {
        std::scoped_lock lock(g_mutex);
        if (g_unlock.pending) return;
        g_unlock = {id, false, false, {}};
        const auto candidate = std::find_if(g_catalog.matches.begin(), g_catalog.matches.end(), [&](const Match& match) { return match.id == id && match.passwordRequired; });
        if (candidate == g_catalog.matches.end() || g_catalog.relay != ReplayRelay::GetConfig() || !g_catalog.error.empty() || GetTickCount64() - g_catalog.updatedAt > 10000) {
            g_unlock.error = "Refresh the match list before unlocking this stream.";
            return;
        }
        if (password.empty() || password.size() > 128) {
            g_unlock.error = "Enter a stream password of up to 128 bytes.";
            return;
        }
        std::erase_if(g_access, [&](const Access& access) { return access.match.id == id; });
        auto work = std::make_unique<Work>();
        work->relay = g_catalog.relay;
        work->generation = g_generation;
        work->id = id;
        work->password = password;
        g_unlock.pending = true;
        if (!Submit(std::move(work), UnlockWorker)) {
            g_unlock.pending = false;
            g_unlock.error = "Cannot start stream access request.";
        }
    }

    UnlockState GetUnlockState() {
        std::scoped_lock lock(g_mutex);
        return g_unlock;
    }

    void ForgetUnlock(const int id) {
        std::scoped_lock lock(g_mutex);
        std::erase_if(g_access, [&](const Access& access) { return access.match.id == id; });
        if (g_unlock.id == id && !g_unlock.pending) g_unlock = {};
    }
} // namespace ReplayStreamCatalog
