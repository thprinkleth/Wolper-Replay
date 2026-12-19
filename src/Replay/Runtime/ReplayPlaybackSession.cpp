#include "src/Replay/Runtime/ReplayPlaybackSession.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/AssetPrecache.h"
#include "src/Replay/Compat/AudioEmitters.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayRoster.h"

namespace ReplayPlayback {
    namespace {
        constexpr ULONGLONG kControlsReadyDelayMs = 250;
        constexpr ULONGLONG kTravelQuietMs = 5000;
        constexpr ULONGLONG kMissingTimeoutMs = 3000;
        constexpr ULONGLONG kPrecacheRefreshIntervalMs = 250;
        constexpr ULONGLONG kAudioMaintenanceIntervalMs = 1000;
        constexpr int kMaximumPlayers = 128;

        bool g_requested = false;
        bool g_stopping = false;
        bool g_controlsReady = false;
        bool g_wasReady = false;
        ULONGLONG g_startDeadline = 0;
        ULONGLONG g_stableSince = 0;
        ULONGLONG g_missingSince = 0;
        ULONGLONG g_inspectAfter = 0;
        std::uintptr_t g_controllerIdentity = 0;
        std::uintptr_t g_worldIdentity = 0;
        ReplayRuntime::LoadPhase g_phase = ReplayRuntime::LoadPhase::None;

        struct PrecacheRequest {
            int profileId = 0;
            int skinId = 0;
            int weaponSkinId = 0;

            bool operator==(const PrecacheRequest&) const = default;
        };

        std::vector<PrecacheRequest> g_precacheRequests;
        struct MountPrecacheRequest {
            int deviceId = 0;
            int skinId = 0;
            bool operator==(const MountPrecacheRequest&) const = default;
        };
        std::vector<MountPrecacheRequest> g_mountPrecacheRequests;
        bool g_precachingMount = false;
        bool g_audioBanksPending = false;
        ULONGLONG g_nextAudioMaintenance = 0;
        std::uint64_t g_precacheGeneration = 0;
        ULONGLONG g_nextPrecacheRefresh = 0;

        void ResetTracking() {
            g_requested = false;
            g_controlsReady = false;
            g_wasReady = false;
            g_startDeadline = 0;
            g_stableSince = 0;
            g_missingSince = 0;
            g_controllerIdentity = 0;
            g_worldIdentity = 0;
            g_phase = ReplayRuntime::LoadPhase::None;
        }
    } // namespace

    bool IsActive() {
        return g_requested;
    }
    bool AreControlsReady() {
        return g_controlsReady;
    }
    ReplayRuntime::LoadPhase Phase() {
        return g_phase;
    }

    void Begin(const ULONGLONG timeoutMs) {
        g_stopping = false;
        g_audioBanksPending = false;
        ++g_precacheGeneration;
        g_requested = true;
        g_controlsReady = false;
        g_wasReady = false;
        g_startDeadline = GetTickCount64() + timeoutMs;
        g_stableSince = 0;
        g_missingSince = 0;
        g_controllerIdentity = 0;
        g_worldIdentity = 0;
        g_phase = ReplayRuntime::LoadPhase::Travelling;
        g_precacheRequests.clear();
        g_mountPrecacheRequests.clear();
        g_nextPrecacheRefresh = 0;
        g_nextAudioMaintenance = 0;
        ReplayRoster::Clear();
        ReplayCompat::AssetPrecache::ForgetLiveMatchLineup();
    }

    void Clear() {
        g_audioBanksPending = false;
        ReplayCompat::AssetPrecache::ReleaseAudioObjects();
        ++g_precacheGeneration;
        ResetTracking();
        g_inspectAfter = 0;
        ReplayRoster::Clear();
        g_precacheRequests.clear();
        g_mountPrecacheRequests.clear();
        g_nextPrecacheRefresh = 0;
        g_nextAudioMaintenance = 0;
    }

    void SuppressDetectionUntilExit() {
        g_stopping = true;
    }

    Transition Update(APlayerController* controller, AWorldInfo* world, ATgDemoRecSpectator* demoController, const ULONGLONG now) {
        if (g_stopping) {
            if (controller && world && !demoController) g_stopping = false;
            return Transition::None;
        }
        if (!g_requested && demoController && world) Begin();
        if (!g_requested) return Transition::None;

        if (!controller || !world || !demoController) {
            g_controlsReady = false;
            g_stableSince = 0;
            g_controllerIdentity = 0;
            g_worldIdentity = 0;
            // The lobby also has a world. Only a demo spectator identifies playback.
            g_phase = world && demoController ? ReplayRuntime::LoadPhase::WorldReady : ReplayRuntime::LoadPhase::Travelling;
            if (g_missingSince == 0) g_missingSince = now;

            if (!g_wasReady && now >= g_startDeadline) return Transition::StartupTimedOut;
            if (g_wasReady && now - g_missingSince >= kMissingTimeoutMs) return Transition::Ended;
            return Transition::None;
        }

        g_missingSince = 0;
        const auto controllerIdentity = reinterpret_cast<std::uintptr_t>(controller);
        const auto worldIdentity = reinterpret_cast<std::uintptr_t>(world);
        if (controllerIdentity != g_controllerIdentity || worldIdentity != g_worldIdentity) {
            g_controllerIdentity = controllerIdentity;
            g_worldIdentity = worldIdentity;
            g_stableSince = now;
            g_controlsReady = false;
            g_phase = ReplayRuntime::LoadPhase::Stabilising;
            return Transition::None;
        }

        if (now - g_stableSince >= kControlsReadyDelayMs) {
            g_controlsReady = true;
            g_wasReady = true;
            g_phase = ReplayRuntime::LoadPhase::Ready;
        } else {
            g_phase = ReplayRuntime::LoadPhase::Stabilising;
        }
        return Transition::None;
    }

    void BeginTravelQuietWindow() {
        g_inspectAfter = GetTickCount64() + kTravelQuietMs;
    }

    bool IsInTravelQuietWindow(const ULONGLONG now) {
        return now < g_inspectAfter;
    }

    bool IsMountPrecached(const int deviceId, const int skinId) {
        return g_requested && std::find(g_mountPrecacheRequests.begin(), g_mountPrecacheRequests.end(), MountPrecacheRequest{deviceId, skinId}) != g_mountPrecacheRequests.end();
    }

    void PrecachePawn(ATgPawn* pawn) {
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return;
        auto* const world = pawn->WorldInfo;
        if (!ReplayEngine::IsLiveInstance(world, AWorldInfo::StaticClass()) || !ReplayEngine::IsLiveInstance(world->GRI, ATgRepInfo_Game::StaticClass())) return;
        const PrecacheRequest request{pawn->r_nProfileId, (std::max)(0, pawn->r_nSkinId), (std::max)(0, pawn->r_nWeaponSkinId)};
        if (request.profileId <= 0 || std::find(g_precacheRequests.begin(), g_precacheRequests.end(), request) != g_precacheRequests.end()) return;
        g_precacheRequests.push_back(request);
        static_cast<ATgRepInfo_Game*>(world->GRI)->TestPrecache(request.profileId, request.skinId, request.weaponSkinId, true);
        g_audioBanksPending = true;
        DebugLog::Print("replay precache before pawn setup: profile=%d skin=%d weapon-skin=%d", request.profileId, request.skinId, request.weaponSkinId);
    }

    void RequestPlayerPrecaches(AWorldInfo* world) {
        AGameReplicationInfo* const baseGri = world->GRI;
        if (!ReplayEngine::IsLiveInstance(baseGri, ATgRepInfo_Game::StaticClass())) return;
        auto* const gameRepInfo = static_cast<ATgRepInfo_Game*>(baseGri);

        ReplayEngine::ArrayView<APlayerReplicationInfo*> players{};
        if (!ReplayEngine::SnapshotArray(baseGri->PRIArray, &players, kMaximumPlayers)) return;

        for (int index = 0; index < players.count; ++index) {
            APlayerReplicationInfo* const basePlayer = players.data[index];
            if (!ReplayEngine::IsLiveInstance(basePlayer, ATgRepInfo_Player::StaticClass())) continue;

            auto* const player = static_cast<ATgRepInfo_Player*>(basePlayer);
            const PrecacheRequest request{
                player->r_nProfileId,
                (std::max)(0, player->r_nSkinId),
                (std::max)(0, player->r_nWeaponSkinId),
            };
            if (request.profileId > 0 && std::find(g_precacheRequests.begin(), g_precacheRequests.end(), request) == g_precacheRequests.end()) {
                g_precacheRequests.push_back(request);
                gameRepInfo->TestPrecache(request.profileId, request.skinId, request.weaponSkinId, true);
                g_audioBanksPending = true;
                DebugLog::Print("replay precache requested: profile=%d skin=%d weapon-skin=%d", request.profileId, request.skinId, request.weaponSkinId);
            }

            constexpr auto mountSlot = static_cast<std::size_t>(ETG_EQUIP_POINT::EQP_MOUNT);
            ATgPawn* const pawn = player->r_PawnOwner;
            const bool hasPawn = ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass());
            const int pawnDeviceId = hasPawn ? pawn->r_EquipDeviceInfo[mountSlot].nDeviceId : 0;
            const int deviceId = pawnDeviceId > 0 ? pawnDeviceId : player->r_PlayerDevices[mountSlot].CurrentDeviceId;
            const int skinId = hasPawn && pawn->r_nMountSkinId >= 0 ? pawn->r_nMountSkinId : player->r_nMountSkinId;
            if (deviceId <= 0 || skinId < 0 || IsMountPrecached(deviceId, skinId)) continue;

            g_precachingMount = true;
            const auto generation = g_precacheGeneration;
            const bool loaded = ReplayCompat::AssetPrecache::LoadDeviceSkin(deviceId, skinId);
            g_precachingMount = false;
            if (generation != g_precacheGeneration) return;
            if (loaded && g_requested) {
                g_audioBanksPending = true;
                g_mountPrecacheRequests.push_back({deviceId, skinId});
                DebugLog::Print("replay mount precache requested: device=%d skin=%d", deviceId, skinId);
            }
        }
    }

    void RefreshPrecaches(AWorldInfo* world, const ULONGLONG now) {
        if (!g_requested || !world || g_precachingMount || now < g_nextPrecacheRefresh) return;
        g_nextPrecacheRefresh = now + kPrecacheRefreshIntervalMs;

        RequestPlayerPrecaches(world);
        if (!g_requested) return;
        ReplayCompat::AudioEmitters::RestoreLost();

        // Requested packages finish loading asynchronously, and the periodic
        // garbage collector runs during playback, so banks and rooted sound
        // objects are revisited on a cadence rather than once per request.
        if (!g_audioBanksPending && now < g_nextAudioMaintenance) return;
        g_audioBanksPending = false;
        g_nextAudioMaintenance = now + kAudioMaintenanceIntervalMs;
        ReplayCompat::AssetPrecache::RefreshAudioBanks();
        ReplayCompat::AssetPrecache::RetainAudioObjects();
    }
} // namespace ReplayPlayback
