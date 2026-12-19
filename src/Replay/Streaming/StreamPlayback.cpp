#include "src/Replay/Streaming/StreamPlayback.h"

#include <atomic>
#include <cstddef>
#include <iterator>
#include <memory>
#include <mutex>
#include <string_view>

#include <windows.h>

#include "src/Game/GameContext.h"
#include "src/Hooks/DetourTransaction.h"
#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/HookGroup.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamCatalog.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::StreamPlayback {
    namespace {
        // A placeholder the native driver stores; the fetch hook substitutes the relay.
        constexpr wchar_t kLocalEndpoint[] = L"http://127.0.0.1:18777";
        constexpr std::wstring_view kLocalEndpointPrefix = L"http://127.0.0.1:18777/";
        constexpr ULONGLONG kChunkWaitMs = 10000;
        constexpr int kMaximumStreamId = 2000000000;

        struct NativeBytes {
            const std::uint8_t* data;
            int count;
            int capacity;
        };
        using InitFn = void (*)(void* driver);
        using CleanFn = void (*)(void* driver, void* directory);
        using CancelFn = void (*)();
        using AbortFn = bool (*)(void* state);
        using FetchFn = bool (*)(void* context, const NativeString* url, void* output, AbortFn abort, void* state);
        using CopyBytesFn = void* (*)(void* array, const NativeBytes* value);

        InitFn g_init = nullptr;
        CleanFn g_clean = nullptr;
        CancelFn g_cancel = nullptr;
        AssignNativeStringFn g_assign = nullptr;
        FetchFn g_fetch = nullptr;
        CopyBytesFn g_copyBytes = nullptr;
        void** g_client = nullptr;
        bool g_attempted = false;
        bool g_installed = false;

        thread_local bool g_armed = false;
        std::atomic<void*> g_driver{nullptr};
        std::atomic<std::shared_ptr<const ReplayRelay::Config>> g_relay;
        HANDLE g_thread = nullptr;
        bool g_threadUnknown = false;
        // One integrated viewer per Windows logon session avoids cache collisions.
        HANDLE g_viewerLease = nullptr;
        std::wstring g_cachePath;
        DWORD g_cacheDeleteError = ERROR_SUCCESS;

        std::mutex g_validationMutex;
        ReplayStreamValidation::Validator g_validator;
        std::string g_validationError;
        std::atomic_bool g_validationFailed{false};

        template<typename T>
        T Read(void* base, const std::ptrdiff_t offset) {
            T result{};
            ReplayMemory::ReadField(base, offset, &result);
            return result;
        }

        void* Owner() {
            void** const slot = MarshalOwnerGlobal();
            return ReplayMemory::IsReadable(slot, sizeof(void*)) ? *slot : nullptr;
        }

        void* PendingLevel() {
            auto** const engineSlot = reinterpret_cast<void**>(GameContext::UEngineAddr);
            void* const engine = ReplayMemory::IsReadable(engineSlot, sizeof(void*)) ? *engineSlot : nullptr;
            return Read<void*>(engine, kEnginePendingLevelOffset);
        }

        bool OwnsDriver(void* driver) {
            if (!driver) return false;
            void* const owner = Owner();
            return Read<void*>(owner, kPendingStreamDriverOffset) == driver || Read<void*>(owner, kDemoDriverOffset) == driver || Read<void*>(PendingLevel(), kPendingLevelDemoDriverOffset) == driver;
        }

        void Fail(std::string message) {
            std::scoped_lock lock(g_validationMutex);
            g_validationError = std::move(message);
            g_validationFailed.store(true, std::memory_order_release);
        }

        void HookedInit(void* driver) {
            g_init(driver);
            if (!g_armed) return;
            // Deep copy through the engine allocator: the driver never owns module memory.
            const NativeString source{kLocalEndpoint, static_cast<int>(std::size(kLocalEndpoint)), static_cast<int>(std::size(kLocalEndpoint))};
            g_assign(static_cast<std::byte*>(driver) + kStreamDriverEndpointOffset, &source);
            *ReplayMemory::FieldAt<unsigned char>(driver, kStreamDriverLanFlagOffset) = 0;
            *ReplayMemory::FieldAt<unsigned char>(driver, kStreamDriverLanAltFlagOffset) = 0;
            g_driver.store(driver, std::memory_order_release);
            DebugLog::Print("replay stream source set to localhost: driver=%p", driver);
        }

        // Native cleanup deletes every stream*.demo; keep unrelated caches.
        void HookedClean(void* driver, void* directory) {
            if (driver != g_driver.load(std::memory_order_acquire)) g_clean(driver, directory);
        }

        bool IsRoutePath(const std::wstring_view value) {
            for (const wchar_t c : value) {
                if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || c == L'_' || c == L'.' || c == L'/')) return false;
            }
            return true;
        }

        // Fetches one chunk from the relay, validates its envelope and copies it
        // into the engine's output array. Returning true resumes the native
        // consumer, which appends the bytes to its cache file.
        bool FetchFromRelay(const ReplayRelay::Config& relay, const std::string& path, void* output, const AbortFn abort, void* state) {
            ReplayStreamValidation::Route route;
            try {
                route = ReplayStreamValidation::ParseRoute(path);
            } catch (...) {
                Fail("Stream stopped: invalid replay request path.");
                return false;
            }
            const auto cancelled = [&] { return abort && abort(state); };
            // The relay holds a missing-next-chunk request briefly; retry here
            // instead of entering the native transport's slow backoff.
            const ULONGLONG deadline = GetTickCount64() + kChunkWaitMs;
            while (!cancelled() && GetTickCount64() < deadline) {
                const std::size_t limit = route.kind == ReplayStreamValidation::Kind::Data ? ReplayStreamValidation::MaxChunk : std::size_t(20);
                const auto response = ReplayRelay::Request(relay, L"GET", path + "?wait=1", {}, limit, cancelled);
                if (response.status == 404 || response.status == 429) {
                    Sleep(response.status == 429 ? 250 : 25);
                    continue;
                }
                if (response.status == 401 || response.status == 403) {
                    if (relay.streamId) ReplayStreamCatalog::ForgetUnlock(relay.streamId);
                    throw ReplayRelay::ProtocolError("Stream access expired or its password changed. Select Watch and enter the password again.");
                }
                if (response.status == 410) throw ReplayRelay::ProtocolError("Publication stopped.");
                if (response.status != 200 || cancelled()) return false;
                {
                    // The last check before bytes reach Paladins: demo envelopes
                    // only, not the channel, property or RPC payloads.
                    std::scoped_lock lock(g_validationMutex);
                    try {
                        g_validator.Accept(route, response.body);
                    } catch (const std::exception& e) {
                        g_validationError = std::string("Stream rejected before native playback: ") + e.what();
                        g_validationFailed.store(true, std::memory_order_release);
                        return false;
                    }
                }
                const NativeBytes bytes{response.body.data(), static_cast<int>(response.body.size()), static_cast<int>(response.body.size())};
                g_copyBytes(output, &bytes);
                return true;
            }
            return false;
        }

        // Runs on the engine's downloader thread for the managed driver only.
        bool HookedFetch(void* context, const NativeString* url, void* output, AbortFn abort, void* state) {
            void* const managed = g_driver.load(std::memory_order_acquire);
            if (!managed || Read<void*>(context, 0) != managed) return g_fetch(context, url, output, abort, state);
            if (!Error().empty()) return false;
            try {
                const auto relay = g_relay.load();
                if (!relay || !url || !url->data || url->count < 2 || url->count > 512) return false;
                const std::wstring_view value(url->data, url->count - 1);
                if (!value.starts_with(kLocalEndpointPrefix)) return false;
                const std::wstring_view route = value.substr(kLocalEndpointPrefix.size());
                if (!IsRoutePath(route)) return false;
                std::string path = "/";
                for (const wchar_t c : route)
                    path += static_cast<char>(c);
                return FetchFromRelay(*relay, path, output, abort, state);
            } catch (const ReplayRelay::ProtocolError& e) {
                Fail(std::string("Stream rejected: ") + e.what());
            } catch (...) {
                // The native consumer owns transient transport failures.
            }
            return false;
        }

        bool Install() {
            if (g_attempted) return g_installed;
            g_attempted = true;
            g_init = reinterpret_cast<InitFn>(FindCode(kStreamDriverInitPattern));
            g_clean = reinterpret_cast<CleanFn>(FindCode(kStreamCacheCleanPattern));
            g_cancel = reinterpret_cast<CancelFn>(FindCode(kStreamCancelPattern));
            g_assign = reinterpret_cast<AssignNativeStringFn>(FindCode(kNativeStringAssignPattern));
            g_fetch = reinterpret_cast<FetchFn>(FindCode(kStreamFetchPattern));
            g_copyBytes = reinterpret_cast<CopyBytesFn>(FindCode(kNativeBytesCopyPattern));
            const PBYTE clientSite = ModuleScanner::FindPattern(kStreamClientSitePattern, L"Paladins.exe");
            if (!g_init || !g_clean || !g_cancel || !g_assign || !g_fetch || !g_copyBytes || !clientSite) return false;
            // The native consumer can call these hooks after the overlay unloads.
            HMODULE module = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&HookedInit), &module)) return false;
            g_client = RelativeAddress::ResolveRipRelativeTarget<void**>(clientSite);
            DetourTransaction transaction("Replay stream playback");
            transaction.Attach(&g_init, HookedInit);
            transaction.Attach(&g_clean, HookedClean);
            transaction.Attach(&g_fetch, HookedFetch);
            g_installed = transaction.Commit();
            DebugLog::Print("replay stream native hooks installed=%d", g_installed);
            return g_installed;
        }

        void ReleaseViewerLease() {
            if (g_viewerLease) CloseHandle(g_viewerLease);
            g_viewerLease = nullptr;
        }
    } // namespace

    bool Prepare(std::string& error, const int streamId, const ReplayRelay::Config& relay) {
        if (Active()) {
            error = "The previous stream is still stopping.";
            return false;
        }
        if (streamId < 1 || streamId > kMaximumStreamId) {
            error = "Invalid stream identifier.";
            return false;
        }
        const std::wstring directory = ReplayLibrary::Directory();
        if (directory.empty()) {
            error = "Cannot locate the replay cache directory.";
            return false;
        }
        const std::wstring cachePath = directory + L"\\stream" + std::to_wstring(streamId) + L".demo";
        if (!Install()) {
            error = "Streaming is unavailable for this game build.";
            return false;
        }
        void* const client = ReplayMemory::IsReadable(g_client, sizeof(void*)) ? *g_client : nullptr;
        unsigned char encoding = 0;
        unsigned char alternate = 0;
        if (!ReplayMemory::ReadField(client, kStreamClientEncodingOffset, &encoding) || !ReplayMemory::ReadField(client, kStreamClientAltEncodingOffset, &alternate) || encoding || alternate) {
            error = "This client is using an incompatible native stream transport.";
            return false;
        }
        if (!Owner() || Read<void*>(Owner(), kPendingStreamDriverOffset) || Read<void*>(Owner(), kDemoDriverOffset) || PendingLevel()) {
            error = "Another native demo is already active.";
            return false;
        }
        g_viewerLease = CreateMutexW(nullptr, FALSE, L"Local\\WolperReplayStreamViewer");
        if (!g_viewerLease || GetLastError() == ERROR_ALREADY_EXISTS) {
            ReleaseViewerLease();
            error = "Another client on this PC is already viewing a stream.";
            return false;
        }
        // Never overwrite or later delete a replay that predates this session.
        const DWORD attributes = GetFileAttributesW(cachePath.c_str());
        const DWORD pathError = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        if (attributes != INVALID_FILE_ATTRIBUTES || (pathError != ERROR_FILE_NOT_FOUND && pathError != ERROR_PATH_NOT_FOUND)) {
            ReleaseViewerLease();
            error = attributes != INVALID_FILE_ATTRIBUTES ? "A replay named stream" + std::to_string(streamId) + ".demo already exists. Rename or remove it before watching this stream." : "Cannot access the replay cache directory.";
            return false;
        }
        g_cachePath = cachePath;
        g_cacheDeleteError = ERROR_SUCCESS;
        g_threadUnknown = false;
        {
            std::scoped_lock lock(g_validationMutex);
            g_validator = {};
            g_validationError.clear();
            g_validationFailed.store(false, std::memory_order_release);
        }
        g_relay.store(std::make_shared<const ReplayRelay::Config>(relay));
        return true;
    }

    void Arm() {
        g_armed = true;
    }

    bool FinishDispatch(std::string& error) {
        g_armed = false;
        void* const driver = g_driver.load(std::memory_order_acquire);
        if (!driver) {
            error = "The game did not create a stream driver.";
            Release();
            return false;
        }
        // Duplicate the worker handle while the driver is owned; teardown is
        // then awaited through the handle, never through the driver.
        const HANDLE thread = OwnsDriver(driver) ? Read<HANDLE>(driver, kStreamDriverWorkerHandleOffset) : nullptr;
        if (!thread || !DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &g_thread, SYNCHRONIZE, FALSE, 0)) {
            g_threadUnknown = true;
            error = "Could not track the stream worker. Restart this client before joining again.";
            Cancel();
            return false;
        }
        return true;
    }

    bool Active() {
        return g_driver.load(std::memory_order_acquire) != nullptr;
    }

    std::string Error() {
        if (!g_validationFailed.load(std::memory_order_acquire)) return {};
        std::scoped_lock lock(g_validationMutex);
        return g_validationError;
    }

    bool Pending() {
        return Active() && Read<void*>(Owner(), kPendingStreamDriverOffset) == g_driver.load(std::memory_order_acquire);
    }

    bool Buffering() {
        void* const driver = g_driver.load(std::memory_order_acquire);
        return OwnsDriver(driver) && Read<int>(driver, kStreamDriverBufferingOffset) != 0;
    }

    bool Complete() {
        void* const driver = g_driver.load(std::memory_order_acquire);
        return OwnsDriver(driver) && Read<int>(driver, kStreamDriverCompleteOffset) != 0;
    }

    // Matches native cancellation precedence, including an unrelated pending demo.
    void Cancel() {
        void* const driver = g_driver.load(std::memory_order_acquire);
        void* candidate = Read<void*>(Owner(), kPendingStreamDriverOffset);
        if (!candidate) {
            candidate = Read<void*>(Owner(), kDemoDriverOffset);
            if (!candidate || Read<unsigned char>(candidate, kDemoDriverCancelSkipFlagOffset)) candidate = Read<void*>(PendingLevel(), kPendingLevelDemoDriverOffset);
        }
        if (g_cancel && driver && candidate == driver) {
            DebugLog::Print("replay cancelling native stream: driver=%p", driver);
            g_cancel();
        }
    }

    bool Release() {
        // Download completion is not playback completion: the engine may still own the reader.
        if (OwnsDriver(g_driver.load(std::memory_order_acquire))) return false;
        if (g_threadUnknown || (g_thread && WaitForSingleObject(g_thread, 0) != WAIT_OBJECT_0)) return false;
        // Both native file users must be gone before the cache is removed; a
        // remaining lock keeps the session and lease for a retry.
        if (Active() && !g_cachePath.empty() && !DeleteFileW(g_cachePath.c_str())) {
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
                if (g_cacheDeleteError != error) DebugLog::Print("replay stream cache deletion failed (error=%lu)", static_cast<unsigned long>(error));
                g_cacheDeleteError = error;
                return false;
            }
        }
        g_cachePath.clear();
        g_cacheDeleteError = ERROR_SUCCESS;
        if (g_thread) CloseHandle(g_thread);
        g_thread = nullptr;
        g_driver.store(nullptr, std::memory_order_release);
        g_relay.store({});
        ReleaseViewerLease();
        return true;
    }
} // namespace ReplayCompat::StreamPlayback
