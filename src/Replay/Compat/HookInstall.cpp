#include "src/Replay/ReplayCompatibility.h"

#include <atomic>
#include <initializer_list>
#include <mutex>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/AmmoHud.h"
#include "src/Replay/Compat/CameraOwnership.h"
#include "src/Replay/Compat/CaptureHud.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/DecalPools.h"
#include "src/Replay/Compat/FreecamHealthBars.h"
#include "src/Replay/Compat/HookGroup.h"
#include "src/Replay/Compat/LanePusherSync.h"
#include "src/Replay/Compat/LiveCombatFeedback.h"
#include "src/Replay/Compat/NativeScoreboard.h"
#include "src/Replay/Compat/PackageStandIns.h"
#include "src/Replay/Compat/PawnBoneMaps.h"
#include "src/Replay/Compat/PawnMaterials.h"
#include "src/Replay/Compat/PawnPresentation.h"
#include "src/Replay/Compat/PlaybackAbilityTimers.h"
#include "src/Replay/Compat/PlaybackHooks.h"
#include "src/Replay/Compat/PlaybackUltimateIcon.h"
#include "src/Replay/Compat/ProjectileModel.h"
#include "src/Replay/Compat/ReceivedHealing.h"
#include "src/Replay/Compat/RecordingAbilityTimers.h"
#include "src/Replay/Compat/RecordingCameraShake.h"
#include "src/Replay/Compat/RecordingChatAudio.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Compat/SharedHooks.h"
#include "src/Replay/Compat/VoiceLines.h"

using namespace ReplayCompat;

namespace {
    enum class InstallState {
        Uninitialized,
        Installed,
        Failed,
    };

    std::atomic<InstallState> g_installState{InstallState::Uninitialized};
    std::mutex g_installMutex;

    // Every group must install; a partially hooked session is worse than none.
    bool InstallRequired(std::initializer_list<const HookGroup*> groups) {
        for (const HookGroup* group : groups) {
            if (!EnsureInstalled(*group)) return false;
        }
        return true;
    }

    // Each group logs its own outcome; the session continues without the rest.
    void InstallOptional(std::initializer_list<const HookGroup*> groups) {
        for (const HookGroup* group : groups)
            EnsureInstalled(*group);
    }
} // namespace

namespace ReplayCompatibility {
    bool EnsureInstalled() {
        InstallState state = g_installState.load(std::memory_order_acquire);
        if (state != InstallState::Uninitialized) return state == InstallState::Installed;

        std::scoped_lock lock(g_installMutex);
        state = g_installState.load(std::memory_order_relaxed);
        if (state != InstallState::Uninitialized) return state == InstallState::Installed;

        // Script packages load after the module; retry until they are present.
        if (!ResolveScriptTargets()) return false;

        const bool complete = ResolveProcessEvent() && Recording::ResolveTargets() && Playback::ResolveTargets() && LiveCombatFeedback::ResolveTargets();
        if (!complete) {
            DebugLog::Print("replay compatibility signatures were not found; replay operations disabled");
            g_installState.store(InstallState::Failed, std::memory_order_release);
            return false;
        }

        Projectile::PrepareClassificationCache();
        DebugLog::Print("replay compatibility targets resolved; hooks install on first use");
        g_installState.store(InstallState::Installed, std::memory_order_release);
        return true;
    }

    bool IsInstalled() {
        return g_installState.load(std::memory_order_acquire) == InstallState::Installed;
    }

    bool SetClientRecordingActive(const bool active) {
        if (!active) {
            if (ExchangeRecordingActive(false)) Recording::OnRecordingStopped();
            return true;
        }
        if (!IsInstalled()) return false;
        if (IsRecording()) return true;

        if (!EnsureInstalled(Recording::MarshalGroup())) {
            DebugLog::Print("replay marshal safety hook installation failed; DEMOREC must not start");
            return false;
        }
        if (!InstallRequired({&Recording::Group(), &ProcessEventGroup()})) {
            DebugLog::Print("replay recording hook installation failed; compatibility recording disabled");
            return false;
        }
        InstallOptional({&LiveCombatFeedback::Group(), &LiveCombatFeedback::HudGroup(), &RecordingChatAudio::Group(), &RecordingCameraShake::Group(), &RecordingAbilityTimers::Group()});

        RefreshEngineObjects();
        Recording::OnRecordingStarted();
        Playback::ClearProjectileEvents();
        ExchangeRecordingActive(true);
        return true;
    }

    bool SetDemoPlaybackActive(const bool active) {
        if (!active) {
            if (ExchangePlaybackActive(false)) Playback::OnPlaybackStopped();
            return true;
        }
        if (!IsInstalled()) return false;
        if (IsPlayingBack()) return true;

        if (!InstallRequired({&DecalPools::Group(), &CameraOwnership::Group(), &PawnMaterials::Group(), &PawnBoneMaps::Group(), &Playback::Group(), &ProcessEventGroup(), &ScriptDispatchGroup()})) {
            DebugLog::Print("replay playback hook installation failed; playback disabled");
            return false;
        }
        InstallOptional({&PackageStandIns::Group(), &PawnPresentation::Group(), &AmmoHud::Group(), &ReceivedHealing::Group(), &LiveCombatFeedback::HudGroup(), &CaptureHud::Group(), &PlaybackAbilityTimers::Group(), &PlaybackUltimateIcon::Group(), &NativeScoreboard::Group(), &FreecamHealthBars::Group(), &VoiceLines::Group(), &LanePusherSync::MoveGroup()});

        RefreshEngineObjects();
        Playback::OnPlaybackStarted();
        ExchangePlaybackActive(true);
        return true;
    }

    void PrepareForSeek() {
        BeginSeekGeneration();
        if (IsPlayingBack()) Playback::ClearProjectileEvents();
    }

    bool EnsureCombatPlayerId(void* playerController) {
        return LiveCombatFeedback::EnsureCombatPlayerId(playerController);
    }
} // namespace ReplayCompatibility
