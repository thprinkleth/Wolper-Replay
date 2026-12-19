#include "src/Replay/Compat/CompatState.h"

#include <cstring>

#include <windows.h>

#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat {
    namespace {
        std::atomic_bool g_recordingActive{false};
        std::atomic_bool g_playbackActive{false};
        std::atomic_uint64_t g_recordingGeneration{0};
        std::atomic_uint64_t g_seekGeneration{0};
        std::atomic<void*> g_demoRecordingConnection{nullptr};
        std::atomic<void*> g_activeDemoWorld{nullptr};
        void** g_marshalOwnerGlobal = nullptr;
    } // namespace

    bool IsRecording() noexcept {
        return g_recordingActive.load(std::memory_order_acquire);
    }

    bool IsPlayingBack() noexcept {
        return g_playbackActive.load(std::memory_order_acquire);
    }

    std::uint64_t RecordingGeneration() noexcept {
        return g_recordingGeneration.load(std::memory_order_acquire);
    }

    bool ExchangeRecordingActive(const bool active) noexcept {
        return g_recordingActive.exchange(active, std::memory_order_acq_rel);
    }

    bool ExchangePlaybackActive(const bool active) noexcept {
        return g_playbackActive.exchange(active, std::memory_order_acq_rel);
    }

    void BeginRecordingGeneration() noexcept {
        g_recordingGeneration.fetch_add(1, std::memory_order_acq_rel);
    }

    std::uint64_t SeekGeneration() noexcept {
        return g_seekGeneration.load(std::memory_order_acquire);
    }

    void BeginSeekGeneration() noexcept {
        g_seekGeneration.fetch_add(1, std::memory_order_acq_rel);
    }

    EngineObjects& Objects() noexcept {
        static EngineObjects objects;
        return objects;
    }

    void RefreshEngineObjects() {
        EngineObjects& objects = Objects();
        objects.tgPawn.store(SDK::ATgPawn::StaticClass(), std::memory_order_release);
        objects.tgPlayerReplicationInfo.store(SDK::ATgRepInfo_Player::StaticClass(), std::memory_order_release);
        objects.blockingVolume.store(SDK::ABlockingVolume::StaticClass(), std::memory_order_release);
        objects.level.store(SDK::ULevel::StaticClass(), std::memory_order_release);
        objects.projectile.store(SDK::AProjectile::StaticClass(), std::memory_order_release);
        objects.tgProjectile.store(SDK::ATgProjectile::StaticClass(), std::memory_order_release);
        objects.tgProjSimulated.store(SDK::ATgProj_Simulated::StaticClass(), std::memory_order_release);
        objects.tgProjFreeGrenade.store(SDK::ATgProj_FreeGrenade::StaticClass(), std::memory_order_release);
        objects.timeWall.store(SDK::ATgDeploy_AtlasQ::StaticClass(), std::memory_order_release);
        objects.playerController.store(SDK::APlayerController::StaticClass(), std::memory_order_release);
        objects.tgPlayerController.store(SDK::ATgPlayerController::StaticClass(), std::memory_order_release);
        objects.demoSpectator.store(SDK::ATgDemoRecSpectator::StaticClass(), std::memory_order_release);
        objects.clientMessage.store(SDK::UObject::FindObject<SDK::UFunction>("Function Engine.PlayerController.ClientMessage"), std::memory_order_release);
        objects.projectileShutDown.store(SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgProj_Simulated.ShutDown"), std::memory_order_release);
        objects.projectileCleanUpExploded.store(SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgProjectile.CleanUpExploded"), std::memory_order_release);
        objects.flashCooldown.store(SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPawn.FlashCooldown"), std::memory_order_release);
        objects.flashCooldownDone.store(SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPawn.FlashCooldownDone"), std::memory_order_release);
        objects.flashedEventCooldown.store(SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPawn.FlashedEventCooldown"), std::memory_order_release);
    }

    void* DemoRecordingConnection() noexcept {
        return g_demoRecordingConnection.load(std::memory_order_acquire);
    }

    void SetDemoRecordingConnection(void* connection) noexcept {
        g_demoRecordingConnection.store(connection, std::memory_order_release);
    }

    void* ActiveDemoWorld() noexcept {
        return g_activeDemoWorld.load(std::memory_order_acquire);
    }

    void SetActiveDemoWorld(void* world) noexcept {
        g_activeDemoWorld.store(world, std::memory_order_release);
    }

    void SetMarshalOwnerGlobal(void** slot) noexcept {
        g_marshalOwnerGlobal = slot;
    }

    void** MarshalOwnerGlobal() noexcept {
        return g_marshalOwnerGlobal;
    }

    void** ResolveDemoDriverSlot() noexcept {
        if (!ReplayMemory::IsReadable(g_marshalOwnerGlobal, sizeof(void*))) return nullptr;

        void* const owner = *g_marshalOwnerGlobal;
        if (!ReplayMemory::HasField<void*>(owner, kDemoDriverOffset)) return nullptr;
        return ReplayMemory::FieldAt<void*>(owner, kDemoDriverOffset);
    }

    void SetDemoRecordRate(const int framesPerSecond) noexcept {
        void** const slot = ResolveDemoDriverSlot();
        void* const driver = slot ? *slot : nullptr;
        void* serverConnection = nullptr;
        if (!driver || !ReplayMemory::ReadField(driver, kNetDriverServerConnectionOffset, &serverConnection) || serverConnection) return;
        for (const std::ptrdiff_t offset : {kNetDriverMaxTickRateOffset, kNetDriverLanMaxTickRateOffset}) {
            if (ReplayMemory::HasField<int>(driver, offset)) *ReplayMemory::FieldAt<int>(driver, offset) = framesPerSecond;
        }
    }

    void* MaskDemoDriver(void*** outSlot) noexcept {
        void** const slot = ResolveDemoDriverSlot();
        *outSlot = slot;
        if (!slot) return nullptr;

        void* const saved = *slot;
        if (saved) *slot = nullptr;
        return saved;
    }

    void RestoreDemoDriver(void** slot, void* saved) noexcept {
        if (slot && saved) *slot = saved;
    }

    void* ResolveNativeThunk(SDK::UFunction* function) noexcept {
        if (!ReplayMemory::HasField<void*>(function, kUFunctionNativeThunkOffset)) return nullptr;

        void* target = nullptr;
        std::memcpy(&target, ReplayMemory::FieldAt<void*>(function, kUFunctionNativeThunkOffset), sizeof(target));
        return ReplayMemory::IsExecutable(target) ? target : nullptr;
    }

    const SDK::UFunction* ReadFrameNode(void* stack) noexcept {
#if defined(_MSC_VER)
        const SDK::UFunction* node = nullptr;
        __try {
            node = *ReplayMemory::FieldAt<SDK::UFunction*>(stack, kFFrameNodeOffset);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            node = nullptr;
        }
        return node;
#else
        return *ReplayMemory::FieldAt<SDK::UFunction*>(stack, kFFrameNodeOffset);
#endif
    }

    bool IsFrameExecuting(void* stack, const SDK::UFunction* function) noexcept {
        if (!stack || !function) return false;
        return ReadFrameNode(stack) == function;
    }

    bool IsFrameExecutingByName(void* stack, const SDK::UFunction* function) noexcept {
        if (!stack || !function) return false;
        const SDK::UFunction* const node = ReadFrameNode(stack);
        return node && node->Name.Index == function->Name.Index;
    }

    bool HasSameName(const void* function, const SDK::UFunction* other) noexcept {
        return function && other && static_cast<const SDK::UFunction*>(function)->Name.Index == other->Name.Index;
    }
} // namespace ReplayCompat
