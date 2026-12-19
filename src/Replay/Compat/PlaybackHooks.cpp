#include "src/Replay/Compat/PlaybackHooks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <windows.h>

#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/ControllerRpcs.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/SharedHooks.h"
#include "src/Replay/Compat/SimulatedProjectiles.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::Playback {
    namespace {
        enum ProjectileFlags : std::uint8_t {
            kSawHitWall = 1u << 0,
            kSawTouch = 1u << 1,
            kCleanUpRepairAttempted = 1u << 2,
            kShutDownRepairAttempted = 1u << 3,
        };

        constexpr int kMaximumTimeWallProjectiles = 64;
        constexpr std::uint64_t kInsertRejected = 2;

        SwitchLocalPlayerControllerFn g_switchLocalPlayerController = nullptr;
        InsertAudioPositionFn g_insertAudioPosition = nullptr;
        RebuildAudioPositionIndexFn g_rebuildAudioPositionIndex = nullptr;
        RemoveAudioPositionFn g_removeAudioPosition = nullptr;
        UpdateAudioPositionFn g_updateAudioPosition = nullptr;
        const std::byte* g_searchAudioPositionIndex = nullptr;

        std::mutex g_projectileEventsMutex;
        std::unordered_map<void*, std::uint8_t> g_projectileEvents;

        std::atomic<void*> g_activeDemoController{nullptr};
        std::atomic<void*> g_recordedPlayerController{nullptr};

        thread_local ImpactScope* g_activeImpactScope = nullptr;

        bool MarkOnce(void* projectile, const std::uint8_t flag) {
            std::scoped_lock lock(g_projectileEventsMutex);
            std::uint8_t& flags = g_projectileEvents[projectile];
            if ((flags & flag) != 0) return false;
            flags |= flag;
            return true;
        }

        bool HasFlag(void* projectile, const std::uint8_t flag) {
            std::scoped_lock lock(g_projectileEventsMutex);
            const auto entry = g_projectileEvents.find(projectile);
            return entry != g_projectileEvents.end() && (entry->second & flag) != 0;
        }

        SDK::UClass* ClassOf(void* object) {
            return static_cast<SDK::UObject*>(object)->Class;
        }

        bool TryCleanUpExploded(void* projectile, SDK::UClass* projectileClass) {
            if (!projectile || !projectileClass || Projectile::IsShutDown(projectile)) return false;

            SDK::UFunction* const cleanUp = Projectile::ResolveCleanUpExploded(projectileClass);
            if (!cleanUp || !MarkOnce(projectile, kCleanUpRepairAttempted)) return false;

            std::byte noParameters{};
            InvokeProcessEvent(projectile, cleanUp, &noParameters);
            return Projectile::IsShutDown(projectile);
        }

        bool TryShutDown(void* projectile, SDK::UClass* projectileClass) {
            if (!projectile || !projectileClass || Projectile::IsShutDown(projectile)) return false;

            SDK::UFunction* const shutDown = Projectile::ResolveShutDown(projectileClass);
            if (!shutDown || !MarkOnce(projectile, kShutDownRepairAttempted)) return false;

            std::byte noParameters{};
            InvokeProcessEvent(projectile, shutDown, &noParameters);
            return Projectile::IsShutDown(projectile);
        }

        void FinishExplodedProjectile(void* projectile) {
            if (!projectile || Projectile::IsShutDown(projectile)) return;

            SDK::UClass* const projectileClass = ClassOf(projectile);
            if (!TryCleanUpExploded(projectile, projectileClass) && !Projectile::IsShutDown(projectile)) {
                TryShutDown(projectile, projectileClass);
            }
        }

        struct AudioPositionIndex {
            void** entries = nullptr;
            std::uint32_t count = 0;
            std::uint32_t capacity = 0;
        };

        bool IsRegisteredObject(const void* object, const std::size_t requiredSize) {
            return ReplayEngine::IsLiveObject(static_cast<SDK::UObject*>(const_cast<void*>(object))) && ReplayMemory::IsReadable(object, requiredSize);
        }

        bool ReadIndex(const void* index, AudioPositionIndex* out) {
            if (!out || !ReplayMemory::IsReadable(index, kAudioPositionIndexHeaderSize)) return false;

            const auto* bytes = static_cast<const std::byte*>(index);
            std::memcpy(&out->entries, bytes, sizeof(out->entries));
            std::memcpy(&out->count, bytes + 0x8, sizeof(out->count));
            std::memcpy(&out->capacity, bytes + 0xc, sizeof(out->capacity));

            if (out->count > out->capacity || out->capacity > kMaximumAudioPositionCount) return false;
            if (out->count == 0) return true;
            return out->entries && ReplayMemory::IsReadable(out->entries, static_cast<std::size_t>(out->count) * sizeof(void*));
        }

        bool IsUsableAudioObject(const void* object) {
            return object && ReplayMemory::IsReadable(object, kAudioPositionMemberEnd);
        }

        bool HasReadableIndex(void* index) {
            AudioPositionIndex snapshot;
            return ReadIndex(index, &snapshot);
        }

#if defined(_MSC_VER)
        // Contains only faults raised inside the native binary search itself.
        LONG SearchFaultFilter(EXCEPTION_POINTERS* exception) {
            if (!exception || !exception->ExceptionRecord || !exception->ContextRecord || exception->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !g_searchAudioPositionIndex) return EXCEPTION_CONTINUE_SEARCH;

            const auto instruction = static_cast<std::uintptr_t>(exception->ContextRecord->Rip);
            const auto searchBegin = reinterpret_cast<std::uintptr_t>(g_searchAudioPositionIndex);
            const bool insideSearch = instruction >= searchBegin && instruction < searchBegin + kSearchAudioPositionIndexSize;
            return insideSearch ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
        }
#endif

        // Keep these forwarders free of C++ objects so MSVC permits SEH.
        std::uint64_t GuardedInsert(void* index, void* object) {
#if defined(_MSC_VER)
            __try {
                return g_insertAudioPosition(index, object);
            } __except (SearchFaultFilter(GetExceptionInformation())) {
                return kInsertRejected;
            }
#else
            return g_insertAudioPosition(index, object);
#endif
        }

        void GuardedRebuild(void* index) {
#if defined(_MSC_VER)
            __try {
                g_rebuildAudioPositionIndex(index);
            } __except (SearchFaultFilter(GetExceptionInformation())) {
            }
#else
            g_rebuildAudioPositionIndex(index);
#endif
        }

        void GuardedRemove(void* index, void* object) {
#if defined(_MSC_VER)
            __try {
                g_removeAudioPosition(index, object);
            } __except (SearchFaultFilter(GetExceptionInformation())) {
            }
#else
            g_removeAudioPosition(index, object);
#endif
        }

        void GuardedUpdate(void* index, const void* oldPosition, const void* newPosition, void* object) {
#if defined(_MSC_VER)
            __try {
                g_updateAudioPosition(index, oldPosition, newPosition, object);
            } __except (SearchFaultFilter(GetExceptionInformation())) {
            }
#else
            g_updateAudioPosition(index, oldPosition, newPosition, object);
#endif
        }

        // The recorded PlayerController would replace the demo spectator and
        // kill its cameras; refuse the swap for controllers of the demo world.
        void HookedSwitchLocalPlayerController(void* localPlayer, void* controller) {
            if (IsPlayingBack() && controller) {
                SDK::UClass* const controllerClass = Objects().playerController.load(std::memory_order_acquire);
                SDK::UClass* const spectatorClass = Objects().demoSpectator.load(std::memory_order_acquire);
                auto* const typedController = static_cast<SDK::UObject*>(controller);

                if (controllerClass && spectatorClass && typedController->IsA(controllerClass)) {
                    auto* const playerController = static_cast<SDK::APlayerController*>(typedController);
                    if (typedController->IsA(spectatorClass)) {
                        SetActiveDemoWorld(playerController->WorldInfo);
                        g_activeDemoController.store(controller, std::memory_order_release);
                    } else if (void* const demoWorld = ActiveDemoWorld(); demoWorld && playerController->WorldInfo == demoWorld) {
                        g_recordedPlayerController.store(controller, std::memory_order_release);
                        return;
                    }
                }
            }
            g_switchLocalPlayerController(localPlayer, controller);
        }

        std::uint64_t HookedInsertAudioPosition(void* index, void* object) {
            if (!IsPlayingBack()) return g_insertAudioPosition(index, object);
            if (!IsUsableAudioObject(object) || !HasReadableIndex(index)) return kInsertRejected;
            return GuardedInsert(index, object);
        }

        void HookedRebuildAudioPositionIndex(void* index) {
            if (!IsPlayingBack()) {
                g_rebuildAudioPositionIndex(index);
                return;
            }
            if (HasReadableIndex(index)) GuardedRebuild(index);
        }

        void HookedRemoveAudioPosition(void* index, void* object) {
            if (!IsPlayingBack()) {
                g_removeAudioPosition(index, object);
                return;
            }
            if (object && HasReadableIndex(index)) GuardedRemove(index, object);
        }

        void HookedUpdateAudioPosition(void* index, const void* oldPosition, const void* newPosition, void* object) {
            if (!IsPlayingBack()) {
                g_updateAudioPosition(index, oldPosition, newPosition, object);
                return;
            }
            if (!IsUsableAudioObject(object) || !HasReadableIndex(index) || !ReplayMemory::IsReadable(oldPosition, 3 * sizeof(float)) || !ReplayMemory::IsReadable(newPosition, 3 * sizeof(float))) return;
            GuardedUpdate(index, oldPosition, newPosition, object);
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_switchLocalPlayerController, HookedSwitchLocalPlayerController, "controller-switch"));
            bindings.push_back(Bind(g_insertAudioPosition, HookedInsertAudioPosition, "audio-insert"));
            bindings.push_back(Bind(g_rebuildAudioPositionIndex, HookedRebuildAudioPositionIndex, "audio-rebuild"));
            bindings.push_back(Bind(g_removeAudioPosition, HookedRemoveAudioPosition, "audio-remove"));
            bindings.push_back(Bind(g_updateAudioPosition, HookedUpdateAudioPosition, "audio-update"));
        }
    } // namespace

    bool ResolveTargets() {
        void* const switchController = FindCode(kSwitchLocalPlayerControllerPattern);
        void* const insert = FindCode(kInsertAudioPositionPattern);
        void* const rebuild = FindCode(kRebuildAudioPositionIndexPattern);
        void* const remove = FindCode(kRemoveAudioPositionPattern);
        void* const update = FindCode(kUpdateAudioPositionPattern);
        void* const search = FindCode(kSearchAudioPositionIndexPattern);
        if (!switchController || !insert || !rebuild || !remove || !update || !search) return false;

        g_switchLocalPlayerController = reinterpret_cast<SwitchLocalPlayerControllerFn>(switchController);
        g_insertAudioPosition = reinterpret_cast<InsertAudioPositionFn>(insert);
        g_rebuildAudioPositionIndex = reinterpret_cast<RebuildAudioPositionIndexFn>(rebuild);
        g_removeAudioPosition = reinterpret_cast<RemoveAudioPositionFn>(remove);
        g_updateAudioPosition = reinterpret_cast<UpdateAudioPositionFn>(update);
        g_searchAudioPositionIndex = static_cast<const std::byte*>(search);
        return true;
    }

    const HookGroup& Group() {
        static const HookGroup group{"Replay playback", nullptr, BindAll};
        return group;
    }

    ImpactScope::ImpactScope(void* trackedProjectile) noexcept : projectile_(trackedProjectile) {
        if (!projectile_) return;
        previous_ = g_activeImpactScope;
        g_activeImpactScope = this;
    }

    ImpactScope::~ImpactScope() {
        if (projectile_) g_activeImpactScope = previous_;
    }

    void NoteExplodeOnTarget(void* projectile) {
        if (!IsPlayingBack()) return;

        ImpactScope* const scope = g_activeImpactScope;
        if (!scope || scope->projectile_ != projectile || scope->sawExplodeOnTarget_) return;
        scope->sawExplodeOnTarget_ = true;
    }

    void OnProjectileEventBegin(void* projectile, const Projectile::Event event) {
        switch (event) {
            case Projectile::Event::Spawned:
                Forget(projectile);
                break;
            case Projectile::Event::HitWall:
                MarkOnce(projectile, kSawHitWall);
                break;
            case Projectile::Event::Touch:
                MarkOnce(projectile, kSawTouch);
                break;
            case Projectile::Event::Destroyed:
                if (Projectile::IsFreeGrenade(projectile) && !Projectile::IsShutDown(projectile) && (HasFlag(projectile, kSawHitWall) || HasFlag(projectile, kSawTouch))) {
                    TryShutDown(projectile, ClassOf(projectile));
                }
                break;
            default:
                break;
        }
    }

    void* RouteRecordedControllerRpc(void* object, const void* function) {
        if (!object || !function) return object;
        if ((static_cast<const SDK::UFunction*>(function)->FunctionFlags & kFunctionNet) == 0) return object;

        SDK::UClass* const controllerClass = Objects().playerController.load(std::memory_order_acquire);
        SDK::UClass* const spectatorClass = Objects().demoSpectator.load(std::memory_order_acquire);
        void* const demoWorld = ActiveDemoWorld();
        if (!controllerClass || !spectatorClass || !demoWorld) return object;

        auto* const typedObject = static_cast<SDK::UObject*>(object);
        const bool recordedController = typedObject->IsA(controllerClass) && !typedObject->IsA(spectatorClass) && static_cast<SDK::APlayerController*>(typedObject)->WorldInfo == demoWorld;
        if (!recordedController) return object;
        g_recordedPlayerController.store(object, std::memory_order_release);

        if (!ControllerRpcs::IsReplayed(function)) return nullptr;

        void* const activeController = g_activeDemoController.load(std::memory_order_acquire);
        if (!IsRegisteredObject(activeController, sizeof(SDK::APlayerController))) return nullptr;

        auto* const typedController = static_cast<SDK::APlayerController*>(activeController);
        return typedController->IsA(spectatorClass) && typedController->WorldInfo == demoWorld ? activeController : nullptr;
    }

    void HandleTerminalEvent(void* projectile, const Projectile::Event event, const void* function, const bool confirmedTerminalImpact) {
        if (!ReplayMemory::HasField<std::uint32_t>(projectile, kTgProjectileStateFlagsOffset)) return;

        const auto flags = *ReplayMemory::FieldAt<std::uint32_t>(projectile, kTgProjectileStateFlagsOffset);
        if ((flags & kTgProjectileHasExplodedMask) != 0 || confirmedTerminalImpact) {
            FinishExplodedProjectile(projectile);
            return;
        }

        if (event == Projectile::Event::TornOff) {
            if (!Projectile::IsShutDown(projectile)) TryShutDown(projectile, ClassOf(projectile));
            return;
        }

        if (event == Projectile::Event::Touch) {
            if (Projectile::FreeGrenadeExplodesOnTouch(projectile)) TryShutDown(projectile, ClassOf(projectile));
            return;
        }
        if (event != Projectile::Event::HitWall || Projectile::IsShutDown(projectile)) return;

        SDK::UClass* const simulatedClass = Objects().tgProjSimulated.load(std::memory_order_acquire);
        const auto* const impactFunction = static_cast<const SDK::UFunction*>(function);
        if (simulatedClass && impactFunction && impactFunction->Outer == simulatedClass) {
            TryShutDown(projectile, ClassOf(projectile));
        }
    }

    void* TimeWallForDispatch(void* object, const void* function, const void* params, const bool isProjectile) {
        if (!object || !function) return nullptr;
        static const int touchNameIndex = SDK::FName("Touch").Index;
        static const int performTouchNameIndex = SDK::FName("PerformTouch").Index;
        static const int clientHitTimeWallNameIndex = SDK::FName("ClientHitTimeWall").Index;

        SDK::UClass* const timeWallClass = Objects().timeWall.load(std::memory_order_acquire);
        if (!timeWallClass) return nullptr;

        const int nameIndex = static_cast<const SDK::UFunction*>(function)->Name.Index;
        if (nameIndex == touchNameIndex || nameIndex == performTouchNameIndex) {
            return static_cast<SDK::UObject*>(object)->IsA(timeWallClass) ? object : nullptr;
        }
        if (nameIndex != clientHitTimeWallNameIndex || !isProjectile || !ReplayMemory::IsReadable(params, sizeof(SDK::ATgProj_Simulated_ClientHitTimeWall_Params))) return nullptr;
        return static_cast<const SDK::ATgProj_Simulated_ClientHitTimeWall_Params*>(params)->Target;
    }

    void FinishTimeWallProjectiles(void* timeWall) {
        auto* const wall = static_cast<SDK::ATgDeploy_AtlasQ*>(static_cast<SDK::UObject*>(timeWall));
        if (!ReplayEngine::IsLiveInstance(wall, Objects().timeWall.load(std::memory_order_acquire))) return;

        ReplayEngine::ArrayView<SDK::ATgProjectile*> slowed;
        if (!ReplayEngine::SnapshotArray(wall->m_ProjectilesToDestroy, &slowed, kMaximumTimeWallProjectiles) || slowed.count == 0) return;

        // ShutDown re-enters script, so do not walk the live array while dispatching.
        std::array<SDK::ATgProjectile*, kMaximumTimeWallProjectiles> projectiles{};
        std::copy_n(slowed.data, slowed.count, projectiles.begin());

        SDK::UClass* const projectileClass = Objects().tgProjectile.load(std::memory_order_acquire);
        for (int index = 0; index < slowed.count; ++index) {
            SDK::ATgProjectile* const projectile = projectiles[static_cast<std::size_t>(index)];
            if (!ReplayEngine::IsLiveInstance(projectile, projectileClass) || projectile->bDeleteMe || Projectile::IsShutDown(projectile) || SimulatedProjectiles::IsClientSimulated(projectile)) continue;
            TryShutDown(projectile, ClassOf(projectile));
        }
    }

    void Forget(void* projectile) {
        std::scoped_lock lock(g_projectileEventsMutex);
        g_projectileEvents.erase(projectile);
    }

    void* RecordedPlayerController() noexcept {
        return g_recordedPlayerController.load(std::memory_order_acquire);
    }

    void ClearProjectileEvents() {
        std::scoped_lock lock(g_projectileEventsMutex);
        g_projectileEvents.clear();
    }

    void OnPlaybackStarted() {
        SetActiveDemoWorld(nullptr);
        g_activeDemoController.store(nullptr, std::memory_order_release);
        g_recordedPlayerController.store(nullptr, std::memory_order_release);
        ClearProjectileEvents();
        Projectile::ResetFunctionCaches();
    }

    void OnPlaybackStopped() {
        SetActiveDemoWorld(nullptr);
        g_activeDemoController.store(nullptr, std::memory_order_release);
        g_recordedPlayerController.store(nullptr, std::memory_order_release);
    }
} // namespace ReplayCompat::Playback
