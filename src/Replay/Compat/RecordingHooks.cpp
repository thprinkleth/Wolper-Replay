#include "src/Replay/Compat/RecordingHooks.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include <windows.h>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/AudioModel.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/ControllerRpcs.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/ProjectileModel.h"
#include "src/Replay/Compat/RecordingAdmission.h"
#include "src/Replay/Compat/SimulatedProjectiles.h"
#include "src/Replay/Compat/SpectatorState.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::Recording {
    namespace {
        ResolveMarshalConnectionFn g_resolveMarshalConnection = nullptr;
        ReceiveBunchFn g_receiveActorBunch = nullptr;
        ReplicateActorForConnectionFn g_replicateActorForConnection = nullptr;
        ActorChannelCleanUpFn g_cleanUpActorChannel = nullptr;
        FindFxPlayerControllerFn g_findFxPlayerController = nullptr;
        ReplicateActorFn g_replicateActor = nullptr;
        ValidateInboundRemoteFunctionFn g_validateInboundRemoteFunction = nullptr;
        ProcessRemoteFunctionFn g_processRemoteFunction = nullptr;

        ActorMarks g_actorMarks;
        CollisionAdmission g_collisionAdmission{g_actorMarks};

        // Projectile channel entries are looked up only when their mark is set.
        std::unordered_map<void*, void*> g_projectileChannels;
        std::unordered_map<void*, void*> g_projectileTearOffChannels;
        std::atomic<DWORD> g_recordingThreadId{0};
        std::atomic_bool g_reportedThreadMismatch{false};

        bool OnRecordingThread() {
            const DWORD ownerThreadId = g_recordingThreadId.load(std::memory_order_acquire);
            const bool matches = ownerThreadId != 0 && GetCurrentThreadId() == ownerThreadId;
            if (!matches && !g_reportedThreadMismatch.exchange(true, std::memory_order_acq_rel)) {
                DebugLog::Print("replay recording callback arrived on a non-owner thread; optional compatibility work skipped");
            }
            return matches;
        }

        const SDK::UObject* AsObject(const void* actor) {
            return static_cast<const SDK::UObject*>(actor);
        }

        bool WasServerActor(void* actor) {
            return g_actorMarks.Has(AsObject(actor), ActorMarks::ServerActor);
        }

        void* TearOffChannelFor(void* projectile) {
            if (!g_actorMarks.Has(AsObject(projectile), ActorMarks::ProjectileTearOff)) return nullptr;
            const auto entry = g_projectileTearOffChannels.find(projectile);
            return entry == g_projectileTearOffChannels.end() ? nullptr : entry->second;
        }

        void RememberProjectileChannel(void* projectile, void* channel) {
            if (!projectile || !channel) return;
            if (TearOffChannelFor(projectile)) return;
            g_projectileChannels[projectile] = channel;
            g_actorMarks.Set(AsObject(projectile), ActorMarks::ProjectileChannel);
        }

        void* TakeProjectileChannel(void* projectile) {
            if (TearOffChannelFor(projectile) || !g_actorMarks.Has(AsObject(projectile), ActorMarks::ProjectileChannel)) return nullptr;
            const auto entry = g_projectileChannels.find(projectile);
            if (entry == g_projectileChannels.end()) return nullptr;
            void* const channel = entry->second;
            g_projectileTearOffChannels.emplace(projectile, channel);
            g_projectileChannels.erase(entry);
            g_actorMarks.Clear(AsObject(projectile), ActorMarks::ProjectileChannel);
            g_actorMarks.Set(AsObject(projectile), ActorMarks::ProjectileTearOff);
            return channel;
        }

        void ClearTables() {
            g_actorMarks.Release();
            g_collisionAdmission.Reset();
            g_projectileChannels.clear();
            g_projectileTearOffChannels.clear();
            SpectatorState::ClearSnapshots();
        }

        struct ActorTraits {
            bool projectile = false;
            bool pawn = false;
            bool playerInfo = false;
        };

        thread_local std::uint64_t g_traitsGeneration = 0;
        thread_local std::unordered_map<SDK::UClass*, ActorTraits> g_traitsByClass;
        thread_local SDK::UClass* g_lastTraitsClass = nullptr;
        thread_local ActorTraits g_lastTraits;

        ActorTraits TraitsFor(SDK::UObject* object) {
            if (!object || !object->Class) return {};
            const std::uint64_t generation = RecordingGeneration();
            if (g_traitsGeneration != generation) {
                g_traitsByClass.clear();
                g_traitsByClass.reserve(256);
                g_traitsGeneration = generation;
                g_lastTraitsClass = nullptr;
            }
            if (object->Class == g_lastTraitsClass) return g_lastTraits;
            if (const auto found = g_traitsByClass.find(object->Class); found != g_traitsByClass.end()) {
                g_lastTraitsClass = object->Class;
                g_lastTraits = found->second;
                return found->second;
            }

            const EngineObjects& classes = Objects();
            ActorTraits traits;
            if (SDK::UClass* value = classes.projectile.load(std::memory_order_acquire)) traits.projectile = object->IsA(value);
            if (SDK::UClass* value = classes.tgPawn.load(std::memory_order_acquire)) traits.pawn = object->IsA(value);
            if (SDK::UClass* value = classes.tgPlayerReplicationInfo.load(std::memory_order_acquire)) traits.playerInfo = object->IsA(value);
            g_traitsByClass.emplace(object->Class, traits);
            g_lastTraitsClass = object->Class;
            g_lastTraits = traits;
            return traits;
        }

        struct SerializationContext {
            void* actor = nullptr;
            bool projectile = false;
            bool projectileChannelCaptured = false;
        };

        thread_local SerializationContext g_serialization;

        // Restores the first value written through it when it goes out of scope.
        template<typename T>
        class ScopedOverride {
        public:
            ScopedOverride() = default;
            ScopedOverride(const ScopedOverride&) = delete;
            ScopedOverride& operator=(const ScopedOverride&) = delete;

            ~ScopedOverride() {
                if (slot_) *slot_ = original_;
            }

            void Set(T* slot, const T value) {
                if (!slot) return;
                if (!slot_) {
                    slot_ = slot;
                    original_ = *slot;
                }
                *slot = value;
            }

        private:
            T* slot_ = nullptr;
            T original_{};
        };

        class ScopedActorFlag {
        public:
            ScopedActorFlag(std::uint32_t* flags, const std::uint32_t mask) : flags_(flags), mask_(mask), original_(flags ? *flags & mask : 0) {
                if (flags_) *flags_ |= mask_;
            }
            ~ScopedActorFlag() {
                if (flags_) *flags_ = (*flags_ & ~mask_) | original_;
            }
            ScopedActorFlag(const ScopedActorFlag&) = delete;
            ScopedActorFlag& operator=(const ScopedActorFlag&) = delete;

        private:
            std::uint32_t* flags_;
            std::uint32_t mask_;
            std::uint32_t original_;
        };

        struct RoleOverrides {
            ScopedOverride<std::uint8_t> role;
            ScopedOverride<std::uint8_t> remoteRole;
        };

        // State a client never receives, supplied to the demo connection only.
        struct SyntheticActorOverrides {
            ScopedOverride<std::uint32_t> pawnReplicationFlags;
            ScopedOverride<int> pawnHealth;
            ScopedOverride<int> pawnHealthMax;
            ScopedOverride<int> playerInfoHealth;
            ScopedOverride<int> playerInfoHealthMax;
            ScopedOverride<std::uint32_t> tgPawnFlags;
            ScopedOverride<std::uint32_t> tgPawnClientViewFlags;
            ScopedOverride<std::int32_t> actorYaw;
            ScopedOverride<std::int32_t> packedSpectateRotation;
            ScopedOverride<float> strixRemoteJuice;
        };

        void SynthesizeHealth(void* actor, const bool isTgPawn, const bool isPlayerReplicationInfo, SyntheticActorOverrides& overrides) {
            if (isTgPawn) {
                SDK::UClass* const playerInfoClass = Objects().tgPlayerReplicationInfo.load(std::memory_order_acquire);
                auto* const pawn = static_cast<SDK::ATgPawn*>(static_cast<SDK::UObject*>(actor));
                SDK::ATgRepInfo_Player* playerInfo = nullptr;
                // GObjects vouches for live objects without asking the kernel,
                // which this hook would do for every actor of every demo frame.
                if (auto* candidate = pawn->PlayerReplicationInfo; ReplayEngine::IsLiveInstance(candidate, playerInfoClass)) {
                    playerInfo = static_cast<SDK::ATgRepInfo_Player*>(candidate);
                }

                int health = 0;
                int healthMax = 0;
                if (!SpectatorState::ResolveHealth(pawn, playerInfo, &health, &healthMax)) return;

                overrides.pawnHealth.Set(&pawn->Health, health);
                overrides.pawnHealthMax.Set(&pawn->HealthMax, healthMax);
                auto* const flags = ReplayMemory::FieldAt<std::uint32_t>(actor, kPawnReplicationFlagsOffset);
                overrides.pawnReplicationFlags.Set(flags, *flags | kReplicateHealthToAllMask);
                return;
            }

            if (!isPlayerReplicationInfo) return;

            SDK::UClass* const pawnClass = Objects().tgPawn.load(std::memory_order_acquire);
            auto* const playerInfo = static_cast<SDK::ATgRepInfo_Player*>(static_cast<SDK::UObject*>(actor));
            SDK::ATgPawn* pawnOwner = playerInfo->r_PawnOwner;
            if (!ReplayEngine::IsLiveInstance(pawnOwner, pawnClass)) {
                pawnOwner = nullptr;
            }

            int health = 0;
            int healthMax = 0;
            if (!SpectatorState::ResolveHealth(pawnOwner, playerInfo, &health, &healthMax)) return;
            overrides.playerInfoHealth.Set(&playerInfo->r_nHealthCurrent, health);
            overrides.playerInfoHealthMax.Set(&playerInfo->r_nHealthMaximum, healthMax);
        }

        void SynthesizeSpectatorRotation(void* actor, SyntheticActorOverrides& overrides) {
            auto* const flags = ReplayMemory::FieldAt<std::uint32_t>(actor, kTgPawnFlagsOffset);
            auto* const clientViewFlags = ReplayMemory::FieldAt<std::uint32_t>(actor, kTgPawnClientViewFlagsOffset);
            auto* const yaw = ReplayMemory::FieldAt<std::int32_t>(actor, kActorYawOffset);
            auto* const packed = ReplayMemory::FieldAt<std::int32_t>(actor, kTgPawnPackedSpectateRotationOffset);
            const SpectatorState::ViewRotation rotation = SpectatorState::ResolveViewRotation(actor);

            overrides.tgPawnFlags.Set(flags, *flags | kHasAccurateRotationMask);
            overrides.tgPawnClientViewFlags.Set(clientViewFlags, *clientViewFlags & ~kClientForcedThirdPersonMask);
            overrides.actorYaw.Set(yaw, rotation.yaw);
            const std::uint32_t packedRotation = ((static_cast<std::uint32_t>(rotation.pitch) & 0xffffu) << 16u) | (static_cast<std::uint32_t>(rotation.yaw) & 0xffffu);
            overrides.packedSpectateRotation.Set(packed, static_cast<std::int32_t>(packedRotation));
        }

        // The server replicates Strix's remote stealth juice to everyone except
        // its owner, so the recorder's own Strix holds a stale copy.
        void SynthesizeOwnStrixStealthJuice(void* actor, SyntheticActorOverrides& overrides) {
            auto* const object = static_cast<SDK::UObject*>(actor);
            if (!object->IsA(SDK::ATgPawn_Owl::StaticClass())) return;

            auto* const strix = static_cast<SDK::ATgPawn_Owl*>(object);
            if (strix->r_fRemoteOwlStealthJuice == strix->m_fOwlStealthJuice) return;
            overrides.strixRemoteJuice.Set(&strix->r_fRemoteOwlStealthJuice, strix->m_fOwlStealthJuice);
            *ReplayMemory::FieldAt<std::uint32_t>(actor, kActorFlagsOffset) |= kActorNetDirtyMask;
        }

        bool IsDemoChannelFor(void* channel, void* actor) {
            static_assert(kActorChannelActorOffset >= kChannelConnectionOffset);
            if (!ReplayMemory::HasBytesThrough<void*>(channel, kActorChannelActorOffset) || *ReplayMemory::FieldAt<void*>(channel, kActorChannelActorOffset) != actor) return false;

            void* const demoConnection = DemoRecordingConnection();
            return demoConnection && *ReplayMemory::FieldAt<void*>(channel, kChannelConnectionOffset) == demoConnection;
        }

        struct PendingInboundRpc {
            void* actor = nullptr;
            void* function = nullptr;
        };

        thread_local PendingInboundRpc g_pendingInboundRpc;
        thread_local bool g_forwardingInboundRpc = false;

        bool ConsumePendingInboundRpc(void* actor, void* function) {
            if (g_pendingInboundRpc.actor != actor || g_pendingInboundRpc.function != function) return false;
            g_pendingInboundRpc = {};
            return true;
        }

        void HookedReplicateActorForConnection(void* actor, void* connection, int demoRecording, void* errorContext);

        // The server often closes an actor's channel in the same packet as its
        // last state (a Bomb King sticky's detonation). The client applies that
        // state and destroys the actor before the demo driver ticks, so the demo
        // would only hold the close. Serialize the state first.
        void FlushClosingActor(void* channel) {
            void* actor = nullptr;
            void* demoConnection = nullptr;
            {
                const ReplayMemory::RegionScope regions;
                static_assert(kActorChannelActorOffset >= kChannelConnectionOffset);
                if (!ReplayMemory::HasBytesThrough<void*>(channel, kActorChannelActorOffset)) return;
                void* const connection = *ReplayMemory::FieldAt<void*>(channel, kChannelConnectionOffset);
                demoConnection = DemoRecordingConnection();
                if (!connection || !demoConnection || connection == demoConnection) return;

                // Only a live client channel destroys its actor; the demo driver
                // must still own the recording connection.
                void* driver = nullptr;
                void* serverConnection = nullptr;
                void* demoDriver = nullptr;
                void** const demoDriverSlot = ResolveDemoDriverSlot();
                if (!ReplayMemory::ReadField(connection, kConnectionDriverOffset, &driver) || !ReplayMemory::ReadField(driver, kNetDriverServerConnectionOffset, &serverConnection) || !serverConnection) return;
                if (!demoDriverSlot || !*demoDriverSlot || !ReplayMemory::ReadField(demoConnection, kConnectionDriverOffset, &demoDriver) || demoDriver != *demoDriverSlot) return;

                actor = *ReplayMemory::FieldAt<void*>(channel, kActorChannelActorOffset);
                std::uint32_t flags = 0;
                if (!ReplayMemory::ReadField(actor, kActorFlagsOffset, &flags) || (flags & (kActorDeleteMeMask | kActorNetTemporaryMask | kActorTearOffMask)) != 0) return;
            }
            HookedReplicateActorForConnection(actor, demoConnection, 1, nullptr);
        }

        // Resolves the marshal's live server connection while a demo driver
        // exists, so the engine never picks the demo's ClientConnections[0].
        void* HookedResolveMarshalConnection(void* context) {
            bool needsLiveConnection = IsRecording();
            if (!needsLiveConnection && !IsPlayingBack()) {
                void** const demoDriverSlot = ResolveDemoDriverSlot();
                needsLiveConnection = demoDriverSlot && *demoDriverSlot;
            }
            if (!needsLiveConnection) return g_resolveMarshalConnection(context);

            const ReplayMemory::RegionScope regions;
            if (ReplayMemory::HasField<void*>(context, kLiveConnectionOffset)) {
                if (void* const channelConnection = *ReplayMemory::FieldAt<void*>(context, kLiveConnectionOffset)) return channelConnection;
            }

            void** const marshalOwner = MarshalOwnerGlobal();
            void* const owner = marshalOwner ? *marshalOwner : nullptr;
            if (!ReplayMemory::HasField<void*>(owner, kMarshalOwnerNetDriverOffset)) return nullptr;

            void* const netDriver = *ReplayMemory::FieldAt<void*>(owner, kMarshalOwnerNetDriverOffset);
            if (!ReplayMemory::HasField<void*>(netDriver, kNetDriverServerConnectionOffset)) return nullptr;
            return *ReplayMemory::FieldAt<void*>(netDriver, kNetDriverServerConnectionOffset);
        }

        // Effects look up the local controller; while recording that must stay
        // the live player, not the recording spectator.
        void* HookedFindFxPlayerController(void* effect) {
            void* const original = g_findFxPlayerController(effect);
            if (!IsRecording() || IsPlayingBack() || !OnRecordingThread()) return original;

            const auto objects = ReplayEngine::ResolveGameThreadContext();
            SDK::UClass* const controllerClass = Objects().tgPlayerController.load(std::memory_order_acquire);
            if (objects.controller && controllerClass && objects.controller->IsA(controllerClass)) return objects.controller;
            return original;
        }

        // A client only dirties actors it mutates itself; mark every actor
        // dirty from inbound bunches so remote players keep replicating.
        void HookedReceiveActorBunch(void* channel, void* bunch) {
            if (channel && IsRecording() && OnRecordingThread()) {
                if (void* const actor = *ReplayMemory::FieldAt<void*>(channel, kActorChannelActorOffset)) {
                    g_collisionAdmission.RequireChannel(static_cast<SDK::UObject*>(actor), Objects().blockingVolume.load(std::memory_order_acquire));
                    *ReplayMemory::FieldAt<std::uint32_t>(actor, kActorFlagsOffset) |= kActorNetDirtyMask;
                }
            }
            g_receiveActorBunch(channel, bunch);
        }

        std::int64_t HookedReplicateActor(void* channel) {
            SerializationContext& context = g_serialization;
            if (context.actor && channel && IsRecording() && OnRecordingThread()) {
                if (context.projectile && !context.projectileChannelCaptured) {
                    RememberProjectileChannel(context.actor, channel);
                    context.projectileChannelCaptured = true;
                }
                *ReplayMemory::FieldAt<std::uint32_t>(channel, kChannelFlagsOffset) |= kChannelActorStillDirtyMask;
            }
            return g_replicateActor(channel);
        }

        void HookedReplicateActorForConnection(void* actor, void* connection, const int demoRecording, void* errorContext) {
            if (!IsRecording() || demoRecording == 0 || !actor || !OnRecordingThread()) {
                g_replicateActorForConnection(actor, connection, demoRecording, errorContext);
                return;
            }

            auto* const remoteRole = ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRemoteRoleOffset);
            auto* const role = ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRoleOffset);
            const std::uint8_t originalRole = *role;
            const std::uint8_t originalRemoteRole = *remoteRole;

            const auto actorFlags = *ReplayMemory::FieldAt<std::uint32_t>(actor, kActorFlagsOffset);
            const bool dynamicActor = (actorFlags & (kActorStaticMask | kActorNoDeleteMask | kActorDeleteMeMask)) == 0;
            auto* const object = static_cast<SDK::UObject*>(actor);
            const ActorTraits traits = dynamicActor ? TraitsFor(object) : ActorTraits{};
            const bool isProjectile = traits.projectile;
            const bool isClientProjectile = originalRemoteRole == kRoleNone && originalRole == kRoleAuthority && isProjectile;

            // Admit only actors that were ever server-owned, plus locally
            // predicted projectiles; thousands of local actors would otherwise
            // exhaust the demo's 2048 channels.
            if (originalRemoteRole == kRoleNone) {
                if (!isClientProjectile && !WasServerActor(actor)) return;
                // Playback rebuilds these from the server events the recorder mirrors.
                if (isClientProjectile && SimulatedProjectiles::IsMirrored(actor)) return;
            } else if (originalRemoteRole == kRoleAuthority) {
                g_actorMarks.Set(object, ActorMarks::ServerActor);
            }

            SetDemoRecordingConnection(connection);
            if (g_collisionAdmission.ShouldDefer(object, Objects().blockingVolume.load(std::memory_order_acquire), Objects().level.load(std::memory_order_acquire))) return;

            void* const tearOffChannel = TearOffChannelFor(actor);
            if (tearOffChannel && !IsDemoChannelFor(tearOffChannel, actor)) return;
            ScopedActorFlag tearOffOverride(tearOffChannel ? ReplayMemory::FieldAt<std::uint32_t>(actor, kActorFlagsOffset) : nullptr, kActorTearOffMask);

            ScopedActorFlag netOwnerOverride(isClientProjectile ? ReplayMemory::FieldAt<std::uint32_t>(actor, kActorReplicationFlagsOffset) : nullptr, kActorNetOwnerMask);

            // Locally controlled actors stay AutonomousProxy, which omits movement.
            RoleOverrides roleOverrides;
            if (isClientProjectile) {
                roleOverrides.role.Set(role, kRoleSimulatedProxy);
                roleOverrides.remoteRole.Set(remoteRole, kRoleAuthority);
            } else if (originalRole == kRoleAutonomousProxy && originalRemoteRole == kRoleAuthority) {
                roleOverrides.role.Set(role, kRoleSimulatedProxy);
            }

            const SerializationContext previous = g_serialization;
            g_serialization = {
                .actor = actor,
                .projectile = isProjectile,
            };
            if (traits.pawn || traits.playerInfo) {
                SyntheticActorOverrides syntheticOverrides;
                {
                    // Health and controller reads share allocator regions; the
                    // native serializer may free memory or re-enter the hooks.
                    const ReplayMemory::RegionScope regions;
                    SynthesizeHealth(actor, traits.pawn, traits.playerInfo, syntheticOverrides);
                    if (traits.pawn) SynthesizeSpectatorRotation(actor, syntheticOverrides);
                    if (traits.pawn && originalRole == kRoleAutonomousProxy) SynthesizeOwnStrixStealthJuice(actor, syntheticOverrides);
                }
                g_replicateActorForConnection(actor, connection, demoRecording, errorContext);
            } else {
                g_replicateActorForConnection(actor, connection, demoRecording, errorContext);
            }
            g_serialization = previous;
        }

        void HookedActorChannelCleanUp(void* channel) {
            if (channel && IsRecording() && OnRecordingThread()) FlushClosingActor(channel);
            g_cleanUpActorChannel(channel);
        }

        // Server-to-client RPCs are decoded and discarded; remember the accepted
        // ones so ProcessEvent can mirror them into the demo.
        bool HookedValidateInboundRemoteFunction(void* actor, void* function) {
            const bool accepted = g_validateInboundRemoteFunction(actor, function);
            g_pendingInboundRpc = {};
            if (!accepted || !IsRecording() || !actor || !function || !OnRecordingThread()) return accepted;
            if ((static_cast<const SDK::UFunction*>(function)->FunctionFlags & kFunctionNet) == 0) return accepted;

            // Controller RPCs are unsafe in a demo except the sounds and the
            // round-setup countdown that playback routes to the demo spectator.
            SDK::UClass* const controllerClass = Objects().playerController.load(std::memory_order_acquire);
            if (controllerClass && static_cast<SDK::UObject*>(actor)->IsA(controllerClass)) {
                if (ControllerRpcs::IsReplayed(function)) g_pendingInboundRpc = {actor, function};
                return accepted;
            }

            const auto remoteRole = *ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRemoteRoleOffset);
            const auto role = *ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRoleOffset);
            if ((role == kRoleSimulatedProxy && remoteRole == kRoleAuthority) || WasServerActor(actor)) {
                g_pendingInboundRpc = {actor, function};
            }
            return accepted;
        }

        void BindMarshal(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_resolveMarshalConnection, HookedResolveMarshalConnection, "marshal-safety"));
        }

        void BindRecording(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_receiveActorBunch, HookedReceiveActorBunch, "actor-bunch"));
            bindings.push_back(Bind(g_replicateActorForConnection, HookedReplicateActorForConnection, "actor-replication"));
            bindings.push_back(Bind(g_findFxPlayerController, HookedFindFxPlayerController, "effect-local-controller"));
            bindings.push_back(Bind(g_replicateActor, HookedReplicateActor, "channel-replication"));
            bindings.push_back(Bind(g_validateInboundRemoteFunction, HookedValidateInboundRemoteFunction, "inbound-rpc"));
            if (g_cleanUpActorChannel) bindings.push_back(Bind(g_cleanUpActorChannel, HookedActorChannelCleanUp, "closing-actor-state"));
        }
    } // namespace

    bool ResolveTargets() {
        void* const marshal = FindCode(kResolveMarshalConnectionPattern);
        void* const receiveActorBunch = FindCode(kReceiveActorBunchPattern);
        void* const replicateForConnection = FindCode(kReplicateActorForConnectionPattern);
        void* const findFx = FindCode(kFindFxPlayerControllerPattern);
        void* const replicateActor = FindCode(kReplicateActorPattern);
        void* const validate = FindCode(kValidateInboundRemoteFunctionPattern);
        void* const processRemote = FindCode(kProcessRemoteFunctionPattern);
        if (!marshal || !receiveActorBunch || !replicateForConnection || !findFx || !replicateActor || !validate || !processRemote) return false;
        void** const marshalOwner = RelativeAddress::ResolveRipRelativeTarget<void**>(static_cast<std::byte*>(marshal) + kMarshalOwnerInstructionOffset);
        if (!marshalOwner) return false;

        g_resolveMarshalConnection = reinterpret_cast<ResolveMarshalConnectionFn>(marshal);
        g_receiveActorBunch = reinterpret_cast<ReceiveBunchFn>(receiveActorBunch);
        g_replicateActorForConnection = reinterpret_cast<ReplicateActorForConnectionFn>(replicateForConnection);
        g_findFxPlayerController = reinterpret_cast<FindFxPlayerControllerFn>(findFx);
        g_replicateActor = reinterpret_cast<ReplicateActorFn>(replicateActor);
        g_validateInboundRemoteFunction = reinterpret_cast<ValidateInboundRemoteFunctionFn>(validate);
        g_processRemoteFunction = reinterpret_cast<ProcessRemoteFunctionFn>(processRemote);
        SetMarshalOwnerGlobal(marshalOwner);

        g_cleanUpActorChannel = reinterpret_cast<ActorChannelCleanUpFn>(FindCode(kActorChannelCleanUpPattern));
        if (!g_cleanUpActorChannel) DebugLog::Print("replay closing actor state repair unavailable: channel cleanup signature missing");
        return true;
    }

    const HookGroup& MarshalGroup() {
        static const HookGroup group{"Replay marshal safety", nullptr, BindMarshal};
        return group;
    }

    const HookGroup& Group() {
        static const HookGroup group{"Replay recording", nullptr, BindRecording};
        return group;
    }

    bool SendReplayRpc(void* actor, void* function, const void* params) {
        void* const demoConnection = DemoRecordingConnection();
        if (!actor || !function || !params || !demoConnection) return false;

        auto* const remoteRole = ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRemoteRoleOffset);
        auto* const role = ReplayMemory::FieldAt<std::uint8_t>(actor, kActorRoleOffset);
        const std::uint8_t originalRemoteRole = *remoteRole;
        const std::uint8_t originalRole = *role;

        // Merging across an injected RPC wrote into a freed bunch and crashed
        // the game, so neither this bunch nor the next one may merge.
        auto* const allowMerge = ReplayMemory::FieldAt<std::int32_t>(demoConnection, kConnectionAllowMergeOffset);

        *role = kRoleAuthority;
        *remoteRole = kRoleSimulatedProxy;
        g_forwardingInboundRpc = true;
        *allowMerge = 0;
        g_processRemoteFunction(actor, demoConnection, function, const_cast<void*>(params), nullptr, 1);
        *allowMerge = 0;
        g_forwardingInboundRpc = false;
        *remoteRole = originalRemoteRole;
        *role = originalRole;
        return true;
    }

    void OnActorSpawned(void* actor) {
        if (!actor || !IsRecording() || !OnRecordingThread()) return;

        // A new actor can reuse a finished one's address; drop the old entries.
        g_projectileChannels.erase(actor);
        g_projectileTearOffChannels.erase(actor);
        g_actorMarks.Forget(AsObject(actor));
    }

    bool IsTrackedProjectile(void* projectile) {
        if (!projectile || !OnRecordingThread()) return false;
        return g_actorMarks.Has(AsObject(projectile), ActorMarks::ProjectileChannel) && g_projectileChannels.contains(projectile);
    }

    // Arms the actor and its demo channel for tear-off; the normal replication
    // pass serializes it, because re-entering replication here crashes.
    void ArmProjectileTearOff(void* projectile) {
        if (!IsRecording() || !projectile || !OnRecordingThread()) return;

        const ReplayMemory::RegionScope regions;
        void* const channel = TakeProjectileChannel(projectile);
        if (!channel || !IsDemoChannelFor(channel, projectile)) return;

        if (ReplayMemory::HasBytesThrough<std::uint32_t>(projectile, kActorFlagsOffset) && ReplayMemory::HasBytesThrough<std::uint32_t>(channel, kChannelFlagsOffset)) {
            *ReplayMemory::FieldAt<std::uint32_t>(projectile, kActorFlagsOffset) |= kActorNetDirtyMask;
            *ReplayMemory::FieldAt<std::uint32_t>(channel, kChannelFlagsOffset) |= kChannelActorStillDirtyMask;
        }
    }

    void MirrorAcceptedInboundRpc(void* object, void* function, const void* params) {
        // Called for every script event; reject unrelated ones before touching
        // recording state. The pending RPC stays intact for its own dispatch.
        if (g_pendingInboundRpc.actor != object || g_pendingInboundRpc.function != function) return;
        if (g_forwardingInboundRpc || !object || !function || !IsRecording() || !OnRecordingThread()) return;

        if (!ConsumePendingInboundRpc(object, function) || !IsRecording()) return;
        g_collisionAdmission.RequireChannel(static_cast<SDK::UObject*>(object), Objects().blockingVolume.load(std::memory_order_acquire));

        SDK::UClass* const controllerClass = Objects().playerController.load(std::memory_order_acquire);
        if (controllerClass && static_cast<SDK::UObject*>(object)->IsA(controllerClass)) {
            Audio::ControllerPlaybackParams storage;
            if (const void* const sanitized = ControllerRpcs::PrepareRecordedParams(function, params, &storage)) SendReplayRpc(object, function, sanitized);
            return;
        }
        SendReplayRpc(object, function, params);
    }

    void OnRecordingStarted() {
        g_recordingThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        g_reportedThreadMismatch.store(false, std::memory_order_release);
        g_pendingInboundRpc = {};
        SetDemoRecordingConnection(nullptr);
        ClearTables();
        g_actorMarks.Reserve(std::size_t{1} << 19);
        g_projectileChannels.reserve(512);
        g_projectileTearOffChannels.reserve(512);
        SimulatedProjectiles::OnRecordingStarted();
        BeginRecordingGeneration();
    }

    void OnRecordingStopped() {
        DebugLog::Print("replay collision channels deferred: volumes=%zu visits=%llu", g_collisionAdmission.DeferredVolumes(), static_cast<unsigned long long>(g_collisionAdmission.DeferredVisits()));
        g_pendingInboundRpc = {};
        SetDemoRecordingConnection(nullptr);
        ClearTables();
        g_recordingThreadId.store(0, std::memory_order_release);
    }

    bool IsOnRecordingThread() {
        return OnRecordingThread();
    }
} // namespace ReplayCompat::Recording
