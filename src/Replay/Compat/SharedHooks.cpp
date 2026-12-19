#include "src/Replay/Compat/SharedHooks.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CameraOwnership.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/ControllerRpcs.h"
#include "src/Replay/Compat/FastForward.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/LanePusherSync.h"
#include "src/Replay/Compat/PawnPresentation.h"
#include "src/Replay/Compat/PlaybackHooks.h"
#include "src/Replay/Compat/ProjectileModel.h"
#include "src/Replay/Compat/ReceivedHealing.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Compat/SimulatedProjectiles.h"
#include "src/Replay/Compat/SpectatorKeybinds.h"
#include "src/Replay/Compat/StrixStealthJuice.h"
#include "src/Replay/Runtime/ReplayCooldowns.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayRoster.h"
#include "src/Replay/Runtime/ReplaySpectatorHud.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat {
    namespace {
        ProcessEventFn g_processEvent = nullptr;
        NativeExecFn g_scriptDispatcher = nullptr;
        NativeExecFn g_explodeOnTarget = nullptr;
        NativeExecFn g_flashedEventCooldown = nullptr;
        // Script functions without a native body share the generic dispatcher,
        // which then already observes their frames.
        bool g_explodeOnTargetSharesDispatcher = false;
        bool g_flashedEventCooldownSharesDispatcher = false;

        thread_local unsigned int g_hudDispatchDepth = 0;

        // Opens the simulated-projectile impact gates for one dispatch so a demo
        // projectile's HitWall or Touch plays its live effects. Recording keeps
        // the gates closed because the authoritative explosion still arrives.
        class CollisionGate {
        public:
            CollisionGate() = default;
            CollisionGate(const CollisionGate&) = delete;
            CollisionGate& operator=(const CollisionGate&) = delete;
            ~CollisionGate() {
                Close();
            }

            void Open(void* projectile) {
                SDK::UClass* const simulatedClass = Objects().tgProjSimulated.load(std::memory_order_acquire);
                if (!simulatedClass || !static_cast<SDK::UObject*>(projectile)->IsA(simulatedClass) || !ReplayMemory::HasField<std::uint32_t>(projectile, kTgProjSimulatedFlagsOffset)) return;

                auto* const flags = ReplayMemory::FieldAt<std::uint32_t>(projectile, kTgProjSimulatedFlagsOffset);
                const std::uint32_t gated = *flags & kTgProjSimulatedImpactGateMasks;
                if (gated == 0) return;

                flags_ = flags;
                original_ = gated;
                *flags_ &= ~kTgProjSimulatedImpactGateMasks;
            }

            void Close() {
                if (!flags_ || !ReplayMemory::IsReadable(flags_, sizeof(*flags_))) {
                    flags_ = nullptr;
                    return;
                }
                *flags_ = (*flags_ & ~kTgProjSimulatedImpactGateMasks) | original_;
                flags_ = nullptr;
            }

            // The projectile was freed by a world restore; never touch it again.
            void Abandon() noexcept {
                flags_ = nullptr;
            }

        private:
            std::uint32_t* flags_ = nullptr;
            std::uint32_t original_ = 0;
        };

        void ObservePlaybackCooldown(void* object, void* function, const void* params) {
            if (!object || !function || !params) return;

            SDK::UClass* const pawnClass = Objects().tgPawn.load(std::memory_order_acquire);
            if (!pawnClass || !static_cast<SDK::UObject*>(object)->IsA(pawnClass)) return;
            auto* const pawn = static_cast<SDK::ATgPawn*>(static_cast<SDK::UObject*>(object));

            if (HasSameName(function, Objects().flashCooldown.load(std::memory_order_acquire))) {
                if (!ReplayMemory::IsReadable(params, sizeof(SDK::ATgPawn_FlashCooldown_Params))) return;
                const auto* const values = static_cast<const SDK::ATgPawn_FlashCooldown_Params*>(params);
                ReplayCooldowns::ObserveDeviceEvent(pawn, values->nDeviceInstanceId, values->fCooldownTime);
                return;
            }
            if (HasSameName(function, Objects().flashCooldownDone.load(std::memory_order_acquire))) {
                if (!ReplayMemory::IsReadable(params, sizeof(SDK::ATgPawn_FlashCooldownDone_Params))) return;
                const auto* const values = static_cast<const SDK::ATgPawn_FlashCooldownDone_Params*>(params);
                ReplayCooldowns::ObserveDeviceEvent(pawn, values->nDeviceInstanceId, 0.0f);
                return;
            }
            if (HasSameName(function, Objects().flashedEventCooldown.load(std::memory_order_acquire))) {
                if (!ReplayMemory::IsReadable(params, sizeof(SDK::ATgPawn_FlashedEventCooldown_Params))) return;
                const auto* const values = static_cast<const SDK::ATgPawn_FlashedEventCooldown_Params*>(params);
                ReplayCooldowns::ObserveFlashedEvent(pawn, values->nIndex, values->nMode, values->fCooldown);
            }
        }

        // PreDemoRewind precedes the native world restore of a checkpoint jump.
        void ObserveDemoRewind(void* function) {
            if (!function) return;
            static const int preDemoRewindNameIndex = SDK::FName("PreDemoRewind").Index;
            if (static_cast<SDK::UFunction*>(function)->Name.Index != preDemoRewindNameIndex) return;

            BeginSeekGeneration();
            ReplayCooldowns::Clear();
            ReplayRoster::PrepareForSeek();
            ReceivedHealing::OnSeek();
            Playback::ClearProjectileEvents();
        }

        bool IsGameViewportPostRender(void* object, void* function) {
            if (!object || !function) return false;
            static const int postRenderNameIndex = SDK::FName("PostRender").Index;
            if (static_cast<SDK::UFunction*>(function)->Name.Index != postRenderNameIndex) return false;
            return static_cast<SDK::UObject*>(object)->IsA(SDK::UTgGameViewportClient::StaticClass());
        }

        static_assert(offsetof(SDK::ATgPawn_FlashedEventCooldown_Params, nIndex) == 0x0);
        static_assert(offsetof(SDK::ATgPawn_FlashedEventCooldown_Params, nMode) == 0x4);
        static_assert(offsetof(SDK::ATgPawn_FlashedEventCooldown_Params, fCooldown) == 0x8);

        void ObserveFlashedCooldownFrame(void* context, void* stack) {
            if (!IsPlayingBack() || !context || !stack) return;

            SDK::UFunction* const cooldownFunction = Objects().flashedEventCooldown.load(std::memory_order_acquire);
            if (!IsFrameExecutingByName(stack, cooldownFunction) || !ReplayMemory::HasField<void*>(stack, kFFrameLocalsOffset)) return;

            void* locals = nullptr;
            std::memcpy(&locals, ReplayMemory::FieldAt<void*>(stack, kFFrameLocalsOffset), sizeof(locals));
            if (!ReplayMemory::IsReadable(locals, sizeof(SDK::ATgPawn_FlashedEventCooldown_Params))) return;

            SDK::ATgPawn_FlashedEventCooldown_Params values{};
            std::memcpy(&values, locals, sizeof(values));
            ReplayCooldowns::ObserveFlashedEvent(static_cast<SDK::ATgPawn*>(static_cast<SDK::UObject*>(context)), values.nIndex, values.nMode, values.fCooldown);
        }

        SDK::ATgDemoRecSpectator* CurrentDemoSpectator() {
            auto* const controller = ReplayEngine::ResolveGameThreadContext().controller;
            return controller && controller->IsA(SDK::ATgDemoRecSpectator::StaticClass()) ? static_cast<SDK::ATgDemoRecSpectator*>(controller) : nullptr;
        }

        void RecordingProcessEvent(void* object, void* function, const void* params, const std::int64_t result) {
            if (!Recording::IsOnRecordingThread()) {
                g_processEvent(object, function, params, result);
                return;
            }

            const Projectile::Event event = Projectile::Classify(function);
            if (event == Projectile::Event::Spawned) Recording::OnActorSpawned(object);
            const bool tracked = object && Recording::IsTrackedProjectile(object);

            if (tracked && event == Projectile::Event::Destroyed) Recording::ArmProjectileTearOff(object);
            Recording::MirrorAcceptedInboundRpc(object, function, params);
            SimulatedProjectiles::BeforeRecordingScript(object, static_cast<SDK::UFunction*>(function), params);

            g_processEvent(object, function, params, result);

            if (tracked && event != Projectile::Event::Destroyed && Projectile::TerminalState(object) != 0) Recording::ArmProjectileTearOff(object);
        }

        void PlaybackProcessEvent(void* object, void* function, const void* params, const std::int64_t result) {
            auto* const scriptFunction = static_cast<SDK::UFunction*>(function);
            if (FastForward::BeforeScript(object, scriptFunction, params)) return;
            if (!CameraOwnership::BeforeScript(object, scriptFunction)) return;
            if (!SpectatorKeybinds::BeforeScript(object, scriptFunction, params)) return;
            PawnPresentation::BeforeScript(object, scriptFunction);
            ReplayRoster::BeforeCameraScript(object, scriptFunction);
            StrixStealthJuice::BeforeScript(object, scriptFunction, params);
            ObservePlaybackCooldown(object, function, params);
            ObserveDemoRewind(function);

            // Projectiles the client spawned from recorded server events behave
            // natively; only the demo's own projectile actors need repairs.
            const Projectile::Event event = Projectile::Classify(function);
            const bool isProjectile = object && Projectile::Is(object);
            const bool repaired = isProjectile && !SimulatedProjectiles::IsClientSimulated(object);
            const bool directTerminalImpact = repaired && Projectile::IsTerminalImpactFunction(function);
            if (repaired) Playback::OnProjectileEventBegin(object, event);

            if (SimulatedProjectiles::ConsumeRecordedEvent(object, function, params)) return;
            void* const dispatchObject = Playback::RouteRecordedControllerRpc(object, function);
            if (!dispatchObject) return;
            const void* dispatchParams = params;
            Audio::ControllerPlaybackParams playbackParams;
            if (dispatchObject != object) {
                dispatchParams = ControllerRpcs::PreparePlaybackParams(function, params, static_cast<SDK::APlayerController*>(dispatchObject), &playbackParams);
                if (!dispatchParams) return;
            }

            const bool viewportPostRender = IsGameViewportPostRender(object, function);
            CollisionGate gate;
            if (repaired && (event == Projectile::Event::HitWall || event == Projectile::Event::Touch)) gate.Open(object);
            void* const timeWall = Playback::TimeWallForDispatch(object, function, params, repaired);

            const std::uint64_t seekGeneration = SeekGeneration();
            bool sawExplodeOnTarget = false;
            {
                Playback::ImpactScope impact(repaired && event == Projectile::Event::HitWall ? object : nullptr);
                if (viewportPostRender) {
                    HudDispatchScope scope;
                    ReplaySpectatorHud::BeforeViewportPostRender(ReplayEngine::AsDemoController(ReplayEngine::ResolveGameThreadContext().controller));
                }

                g_processEvent(dispatchObject, function, dispatchParams, result);

                // A native restore inside this dispatch freed every object above.
                if (SeekGeneration() != seekGeneration) {
                    gate.Abandon();
                    return;
                }
                LanePusherSync::AfterScript(dispatchObject, scriptFunction);
                if (repaired && event == Projectile::Event::Explosion && HasSameName(function, Objects().explodeOnTarget)) Playback::NoteExplodeOnTarget(object);
                sawExplodeOnTarget = impact.SawExplodeOnTarget();
            }
            gate.Close();

            if (timeWall) Playback::FinishTimeWallProjectiles(timeWall);
            if (repaired) {
                Playback::HandleTerminalEvent(object, event, function, directTerminalImpact || sawExplodeOnTarget);
                if (event == Projectile::Event::Destroyed || event == Projectile::Event::TornOff) Playback::Forget(object);
            }
            if (viewportPostRender) {
                HudDispatchScope scope;
                ReplaySpectatorHud::AfterViewportPostRender(CurrentDemoSpectator());
            }
        }

        void HookedProcessEvent(void* object, void* function, const void* params, const std::int64_t result) {
            if (g_hudDispatchDepth != 0) {
                g_processEvent(object, function, params, result);
                return;
            }
            if (IsRecording()) {
                RecordingProcessEvent(object, function, params, result);
                return;
            }
            if (IsPlayingBack()) {
                PlaybackProcessEvent(object, function, params, result);
                return;
            }
            g_processEvent(object, function, params, result);
        }

        void HookedScriptDispatcher(void* context, void* stack, void* result) {
            if (IsPlayingBack()) {
                const SDK::UFunction* const function = ReadFrameNode(stack);
                if (!CameraOwnership::BeforeScript(context, function)) return;
                PawnPresentation::BeforeScript(context, function);
                ReplayRoster::BeforeCameraScript(context, function);
                if (IsFrameExecutingByName(stack, Objects().flashedEventCooldown.load(std::memory_order_acquire))) {
                    ObserveFlashedCooldownFrame(context, stack);
                    g_scriptDispatcher(context, stack, result);
                    return;
                }
                if (IsFrameExecutingByName(stack, Objects().explodeOnTarget)) {
                    const std::uint64_t seekGeneration = SeekGeneration();
                    g_scriptDispatcher(context, stack, result);
                    // A native restore inside this frame frees the context object.
                    if (SeekGeneration() != seekGeneration) return;
                    Playback::NoteExplodeOnTarget(context);
                    return;
                }
            }
            g_scriptDispatcher(context, stack, result);
        }

        void HookedExplodeOnTargetThunk(void* context, void* stack, void* result) {
            const bool isExplodeOnTarget = IsFrameExecutingByName(stack, Objects().explodeOnTarget);
            const std::uint64_t seekGeneration = SeekGeneration();
            g_explodeOnTarget(context, stack, result);
            if (isExplodeOnTarget && SeekGeneration() == seekGeneration) Playback::NoteExplodeOnTarget(context);
        }

        void HookedFlashedEventCooldownThunk(void* context, void* stack, void* result) {
            ObserveFlashedCooldownFrame(context, stack);
            g_flashedEventCooldown(context, stack, result);
        }

        void BindProcessEvent(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_processEvent, HookedProcessEvent, "process-event"));
        }

        void BindScriptDispatch(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_scriptDispatcher, HookedScriptDispatcher, "script-dispatch"));
            if (!g_explodeOnTargetSharesDispatcher) bindings.push_back(Bind(g_explodeOnTarget, HookedExplodeOnTargetThunk, "projectile-explode"));
            if (!g_flashedEventCooldownSharesDispatcher) bindings.push_back(Bind(g_flashedEventCooldown, HookedFlashedEventCooldownThunk, "cooldown-event"));
        }
    } // namespace

    bool ResolveScriptTargets() {
        auto* const sendProxyDamageMessage = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPlayerController.SendProxyDamageMessage");
        void* const sendProxyDamageMessageThunk = ResolveNativeThunk(sendProxyDamageMessage);
        if (!sendProxyDamageMessageThunk) {
            DebugLog::Print("replay compatibility is waiting for TgPlayerController.SendProxyDamageMessage");
            return false;
        }

        // ShowHit has a script body, so its thunk is the generic dispatcher.
        auto* const showHit = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPlayerController.ShowHit");
        void* const dispatcher = ResolveNativeThunk(showHit);
        if (!dispatcher || dispatcher == sendProxyDamageMessageThunk) {
            DebugLog::Print("replay compatibility is waiting for TgPlayerController.ShowHit script");
            return false;
        }

        auto* const explodeOnTarget = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgProj_Simulated.ExplodeOnTarget");
        void* const explodeOnTargetThunk = ResolveNativeThunk(explodeOnTarget);
        if (!explodeOnTargetThunk || explodeOnTargetThunk == sendProxyDamageMessageThunk) {
            DebugLog::Print("replay compatibility is waiting for TgProj_Simulated.ExplodeOnTarget");
            return false;
        }

        auto* const flashedEventCooldown = SDK::UObject::FindObject<SDK::UFunction>("Function TgGame.TgPawn.FlashedEventCooldown");
        void* const flashedEventCooldownThunk = ResolveNativeThunk(flashedEventCooldown);
        if (!flashedEventCooldownThunk) {
            DebugLog::Print("replay compatibility is waiting for TgPawn.FlashedEventCooldown");
            return false;
        }

        g_scriptDispatcher = reinterpret_cast<NativeExecFn>(dispatcher);
        g_explodeOnTargetSharesDispatcher = explodeOnTargetThunk == dispatcher;
        g_flashedEventCooldownSharesDispatcher = flashedEventCooldownThunk == dispatcher;
        g_explodeOnTarget = g_explodeOnTargetSharesDispatcher ? nullptr : reinterpret_cast<NativeExecFn>(explodeOnTargetThunk);
        g_flashedEventCooldown = g_flashedEventCooldownSharesDispatcher ? nullptr : reinterpret_cast<NativeExecFn>(flashedEventCooldownThunk);
        Objects().explodeOnTarget = explodeOnTarget;
        Objects().flashedEventCooldown.store(flashedEventCooldown, std::memory_order_release);
        return true;
    }

    bool ResolveProcessEvent() {
        void* const call = FindCode(kProcessEventCallPattern);
        if (!call) return false;
        g_processEvent = RelativeAddress::ResolveCallTarget<ProcessEventFn>(call);
        return g_processEvent != nullptr;
    }

    const HookGroup& ProcessEventGroup() {
        static const HookGroup group{"Replay process event", nullptr, BindProcessEvent};
        return group;
    }

    const HookGroup& ScriptDispatchGroup() {
        static const HookGroup group{"Replay script dispatch", nullptr, BindScriptDispatch};
        return group;
    }

    void InvokeProcessEvent(void* object, void* function, const void* params) {
        g_processEvent(object, function, params, 1);
    }

    HudDispatchScope::HudDispatchScope() noexcept {
        ++g_hudDispatchDepth;
    }

    HudDispatchScope::~HudDispatchScope() {
        --g_hudDispatchDepth;
    }
} // namespace ReplayCompat
