#include "src/Replay/Streaming/RecordingStream.h"

#include <cstddef>
#include <intrin.h>

#include "src/Hooks/DetourTransaction.h"
#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/HookGroup.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::RecordingStream {
    namespace {
        using CreateFn = void* (*)(void* manager, const wchar_t* name, unsigned flags, void* error, unsigned maxSize);
        using FlushFn = void (*)(void* archive);

        constexpr ULONGLONG kFlushIntervalMs = 100;

        CreateFn g_create = nullptr;
        FlushFn g_flush = nullptr;
        void* g_serialize = nullptr;
        void* g_demoCreateReturn = nullptr;
        bool g_attempted = false;
        bool g_installed = false;
        thread_local bool g_armed = false;
        // Identity only until verified against the live driver.
        void* g_archive = nullptr;
        void* g_driver = nullptr;
        ULONGLONG g_nextFlush = 0;
        std::string g_message;

        bool SupportedArchive(void* archive) {
            void** table = nullptr;
            return ReplayMemory::ReadField(archive, 0, &table) && ReplayMemory::IsReadable(table, kArchiveFlushVirtualOffset + sizeof(void*)) && table[kArchiveSerializeVirtualIndex] == g_serialize && table[kArchiveFlushVirtualOffset / sizeof(void*)] == reinterpret_cast<void*>(g_flush);
        }

        // Only the archive DEMOREC creates while armed gets read sharing.
        void* HookedCreate(void* manager, const wchar_t* name, unsigned flags, void* error, unsigned maxSize) {
            const bool selected = g_armed && _ReturnAddress() == g_demoCreateReturn;
            void* const archive = g_create(manager, name, selected ? flags | kFileWriteAllowReadFlag : flags, error, maxSize);
            if (!selected) return archive;
            if (archive && SupportedArchive(archive)) {
                g_archive = archive;
            } else {
                g_message = "Recording started, but this archive cannot be shared live.";
            }
            return archive;
        }

        bool Install() {
            if (g_attempted) return g_installed;
            g_attempted = true;
            g_create = reinterpret_cast<CreateFn>(FindCode(kDemoArchiveCreatePattern));
            auto* const call = static_cast<std::byte*>(FindCode(kDemoArchiveCreateCallPattern));
            g_serialize = FindCode(kDemoArchiveSerializePattern);
            g_flush = reinterpret_cast<FlushFn>(FindCode(kDemoArchiveFlushPattern));
            if (!g_create || !call || !g_serialize || !g_flush) return false;
            g_demoCreateReturn = call + 3;
            // The engine can call the hooked factory after the overlay unloads.
            HMODULE module = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&HookedCreate), &module)) return false;
            DetourTransaction transaction("Replay streamable writer");
            transaction.Attach(&g_create, HookedCreate);
            g_installed = transaction.Commit();
            DebugLog::Print("replay streamable writer hook installed=%d", g_installed);
            return g_installed;
        }

        void* CurrentDriver() {
            void** const slot = ResolveDemoDriverSlot();
            return slot ? *slot : nullptr;
        }

        bool DriverOwnsArchive(void* driver) {
            void* archive = nullptr;
            return driver == g_driver && ReplayMemory::ReadField(driver, kDemoDriverArchiveOffset, &archive) && archive == g_archive;
        }
    } // namespace

    void Arm(const bool enabled) {
        Stop();
        g_message.clear();
        if (!enabled) return;
        g_armed = Install();
        if (!g_armed) g_message = "Live recording sharing is unavailable for this game build.";
    }

    void Finish() {
        const bool requested = g_armed;
        g_armed = false;
        if (!requested) return;
        void* const driver = CurrentDriver();
        void* archive = nullptr;
        if (!g_archive || !ReplayMemory::ReadField(driver, kDemoDriverArchiveOffset, &archive) || archive != g_archive) {
            g_archive = nullptr;
            if (g_message.empty()) g_message = "The game did not create a shareable recording. Stop and start a new recording.";
            return;
        }
        g_driver = driver;
        g_message = "Streamable recording active.";
        DebugLog::Print("replay streamable recording started: driver=%p archive=%p", driver, archive);
        Tick(GetTickCount64());
    }

    void Tick(const ULONGLONG now) {
        if (!Active() || now < g_nextFlush) return;
        g_nextFlush = now + kFlushIntervalMs;
        // Never invoke a cached archive after stop, map travel or driver replacement.
        if (!DriverOwnsArchive(CurrentDriver())) {
            Stop();
            return;
        }
        if (!ReplayMemory::HasField<CRITICAL_SECTION>(g_driver, kDemoDriverArchiveLockOffset)) return;
        auto* const lock = ReplayMemory::FieldAt<CRITICAL_SECTION>(g_driver, kDemoDriverArchiveLockOffset);
        // No lock wait on the game thread; the next tick retries.
        if (!TryEnterCriticalSection(lock)) return;
        // Flushes the engine's 4 KiB buffer through its ordinary WriteFile.
        if (SupportedArchive(g_archive)) g_flush(g_archive);
        LeaveCriticalSection(lock);
    }

    void Stop() {
        if (Active()) g_message = "Streamable recording ended.";
        g_armed = false;
        g_archive = nullptr;
        g_driver = nullptr;
        g_nextFlush = 0;
    }

    bool Active() {
        return g_archive && g_driver;
    }

    const std::string& Message() {
        return g_message;
    }
} // namespace ReplayCompat::RecordingStream
