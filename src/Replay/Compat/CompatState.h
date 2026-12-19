#pragma once

#include <atomic>
#include <cstdint>

#include "SDK.hpp"
#include "src/Replay/Compat/GameBuildLayout.h"

namespace ReplayCompat {
    bool IsRecording() noexcept;
    bool IsPlayingBack() noexcept;

    std::uint64_t RecordingGeneration() noexcept;

    // Bumped whenever a native demo restore is about to replace the world. A
    // hook that captures this before calling a trampoline can tell that every
    // object it was holding was freed while the dispatch was running.
    std::uint64_t SeekGeneration() noexcept;
    void BeginSeekGeneration() noexcept;

    bool ExchangeRecordingActive(bool active) noexcept;
    bool ExchangePlaybackActive(bool active) noexcept;
    void BeginRecordingGeneration() noexcept;

    // Classes and functions the hot hook paths compare against. Refreshed at
    // each session start because world travel can reload script packages.
    struct EngineObjects {
        std::atomic<SDK::UClass*> tgPawn{nullptr};
        std::atomic<SDK::UClass*> tgPlayerReplicationInfo{nullptr};
        std::atomic<SDK::UClass*> projectile{nullptr};
        std::atomic<SDK::UClass*> blockingVolume{nullptr};
        std::atomic<SDK::UClass*> level{nullptr};
        std::atomic<SDK::UClass*> tgProjectile{nullptr};
        std::atomic<SDK::UClass*> tgProjSimulated{nullptr};
        std::atomic<SDK::UClass*> tgProjFreeGrenade{nullptr};
        std::atomic<SDK::UClass*> timeWall{nullptr};
        std::atomic<SDK::UClass*> playerController{nullptr};
        std::atomic<SDK::UClass*> tgPlayerController{nullptr};
        std::atomic<SDK::UClass*> demoSpectator{nullptr};

        std::atomic<SDK::UFunction*> projectileShutDown{nullptr};
        std::atomic<SDK::UFunction*> projectileCleanUpExploded{nullptr};
        std::atomic<SDK::UFunction*> flashCooldown{nullptr};
        std::atomic<SDK::UFunction*> flashCooldownDone{nullptr};
        std::atomic<SDK::UFunction*> flashedEventCooldown{nullptr};
        std::atomic<SDK::UFunction*> clientMessage{nullptr};

        SDK::UFunction* explodeOnTarget = nullptr;
    };

    EngineObjects& Objects() noexcept;
    void RefreshEngineObjects();

    void* DemoRecordingConnection() noexcept;
    void SetDemoRecordingConnection(void* connection) noexcept;

    void* ActiveDemoWorld() noexcept;
    void SetActiveDemoWorld(void* world) noexcept;

    void** ResolveDemoDriverSlot() noexcept;
    // Sets how many frames a second the recording demo driver records; the
    // game's own config allows 27. Does nothing while a demo plays.
    void SetDemoRecordRate(int framesPerSecond) noexcept;
    void SetMarshalOwnerGlobal(void** slot) noexcept;
    void** MarshalOwnerGlobal() noexcept;

    // Paired calls avoid RAII in MSVC SEH call sites.
    void* MaskDemoDriver(void*** outSlot) noexcept;
    void RestoreDemoDriver(void** slot, void* saved) noexcept;

    // Runs `call` while the engine sees no demo driver, so native code takes
    // its ordinary live-client path. The callable is passed by reference so
    // this frame holds no object that SEH would have to unwind.
    template<typename Call>
    void WithDemoDriverMasked(const Call& call) {
        void** slot = nullptr;
        void* const saved = MaskDemoDriver(&slot);
#if defined(_MSC_VER)
        __try {
            call();
        } __finally {
            RestoreDemoDriver(slot, saved);
        }
#else
        call();
        RestoreDemoDriver(slot, saved);
#endif
    }

    void* ResolveNativeThunk(SDK::UFunction* function) noexcept;

    bool IsFrameExecuting(void* stack, const SDK::UFunction* function) noexcept;
    const SDK::UFunction* ReadFrameNode(void* stack) noexcept;

    bool IsFrameExecutingByName(void* stack, const SDK::UFunction* function) noexcept;
    bool HasSameName(const void* function, const SDK::UFunction* other) noexcept;
} // namespace ReplayCompat
