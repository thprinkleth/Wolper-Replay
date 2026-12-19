#include "ReplayRuntime.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/DeployableLinks.h"
#include "src/Replay/Compat/FastForward.h"
#include "src/Replay/Streaming/RecordingStream.h"
#include "src/Replay/Streaming/StreamPlayback.h"
#include "src/Replay/ReplayCompatibility.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayCatalog.h"
#include "src/Replay/Runtime/ReplayClipFile.h"
#include "src/Replay/Runtime/ReplayClips.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Runtime/ReplayObjectiveAlerts.h"
#include "src/Replay/Runtime/ReplayPlaybackSession.h"
#include "src/Replay/Streaming/ReplayPublisher.h"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Runtime/ReplayRoster.h"
#include "src/Replay/Runtime/ReplaySoundCheck.h"
#include "src/Replay/Runtime/ReplaySpectatorHud.h"
#include "src/Replay/Streaming/ReplayStreamCatalog.h"
#include "src/Replay/Runtime/ReplayText.h"
#include "src/Replay/Runtime/ReplayTransport.h"
#include "src/Runtime/ProductExtension.h"
#include "src/State/OverlayState.h"

namespace {
    using ReplayRuntime::Mode;
    using ReplayRuntime::Snapshot;

    constexpr ULONGLONG kStatusIntervalMs = 100;
    constexpr ULONGLONG kOverlayIntervalMs = 8;
    constexpr ULONGLONG kRosterIntervalMs = 200;
    constexpr ULONGLONG kStopRetryIntervalMs = 2000;
    constexpr ULONGLONG kStreamStartTimeoutMs = 120000;
    constexpr std::size_t kPasswordLimit = 128;

    // Requests wait in the queue; passwords never reach settings or logs.
    struct StreamPassword {
        char text[kPasswordLimit + 1]{};
        ~StreamPassword() {
            SecureZeroMemory(text, sizeof(text));
        }
    };

    namespace Requests {
        struct StartRecording {
            std::string name;
            bool share = false;
            StreamPassword password;
            int delaySeconds = 0;
        };
        struct Stop {};
        struct Play {
            std::string fileName;
        };
        struct PlayStream {
            int id = 0;
        };
        struct Delete {
            std::string fileName;
        };
        struct Rename {
            std::string fileName;
            std::string newName;
        };
        struct PauseToggle {};
        struct SetPaused {
            bool paused = false;
        };
        struct Seek {
            float fraction = 0.0f;
        };
        struct SeekBy {
            float seconds = 0.0f;
        };
        struct SetSpeed {
            float speed = 1.0f;
        };
        struct CycleTarget {
            bool reverse = false;
        };
        struct SpectateTarget {
            int index = 0;
        };
        struct ClipMark {};
        struct ClipCancel {};
        struct ClipRecent {};
    } // namespace Requests

    using Request = std::variant<Requests::StartRecording, Requests::Stop, Requests::Play, Requests::PlayStream, Requests::Delete, Requests::Rename, Requests::PauseToggle, Requests::SetPaused, Requests::Seek, Requests::SeekBy, Requests::SetSpeed, Requests::CycleTarget, Requests::SpectateTarget, Requests::ClipMark, Requests::ClipCancel, Requests::ClipRecent>;

    std::mutex g_requestMutex;
    std::deque<Request> g_requests;
    // Lets the idle tick skip the mutex.
    std::atomic_bool g_requestPending{false};

    void Enqueue(Request request) {
        std::scoped_lock lock(g_requestMutex);
        g_requests.push_back(std::move(request));
        g_requestPending.store(true, std::memory_order_release);
    }

    std::optional<Request> Dequeue() {
        if (!g_requestPending.load(std::memory_order_acquire)) return std::nullopt;

        std::scoped_lock lock(g_requestMutex);
        if (g_requests.empty()) return std::nullopt;
        Request request = std::move(g_requests.front());
        g_requests.pop_front();
        g_requestPending.store(!g_requests.empty(), std::memory_order_release);
        return request;
    }

    std::mutex g_snapshotMutex;
    Snapshot g_snapshot;
    std::atomic<Mode> g_mode{Mode::Unavailable};
    // Playback counts from the request, before the spectator exists.
    std::atomic_bool g_playbackSession{false};
    std::atomic_bool g_resetSessionRequested{false};

    bool g_recordingActive = false;
    ULONGLONG g_recordingStartedAt = 0;
    ULONGLONG g_nextStatusUpdate = 0;
    ULONGLONG g_nextRosterUpdate = 0;
    std::uintptr_t g_autoRecordMatch = 0;
    Mode g_previousMode = Mode::Unavailable;
    bool g_joinHandoverPending = false;
    bool g_streamStopping = false;
    ULONGLONG g_nextStopRetry = 0;
    std::string g_streamMessage;
    APlayerController* g_lookSuppressedController = nullptr;

    struct NametagOverride {
        UTgClientSettings* settings = nullptr;
        bool originalVisible = true;
    };
    NametagOverride g_nametagOverride;

    struct TickContext {
        APlayerController* controller = nullptr;
        AWorldInfo* world = nullptr;
        ATgDemoRecSpectator* demoController = nullptr;
        bool liveMatch = false;
    };

    bool HasControls(const TickContext& tick) {
        return ReplayPlayback::AreControlsReady() && tick.demoController && tick.world;
    }

    ReplayTransport::Context TransportContext(const TickContext& tick) {
        return {tick.world, tick.demoController};
    }

    bool RunCommand(APlayerController* controller, const std::wstring& command) {
        return ReplayEngine::RunConsoleCommand(controller, command).executed;
    }

    void SetActiveRecording(std::string fileName) {
        std::scoped_lock lock(g_snapshotMutex);
        g_snapshot.activeRecording = std::move(fileName);
    }

    std::string ActiveRecording() {
        std::scoped_lock lock(g_snapshotMutex);
        return g_snapshot.activeRecording;
    }

    void ReleaseLookSuppression() {
        APlayerController* const controller = g_lookSuppressedController;
        g_lookSuppressedController = nullptr;
        if (ReplayEngine::IsLiveInstance(controller, APlayerController::StaticClass())) controller->bIgnoreLookInput = 0;
    }

    // Re-asserted every tick: GameContext writes the same flag for the main
    // menu, and a checkpoint restore hands us a fresh controller.
    void ApplyLookSuppression(const TickContext& tick) {
        const bool wanted = ReplayPlayback::IsActive() && tick.controller && (ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire) || overlayState.menuOpen.load(std::memory_order_acquire));
        if (!wanted) {
            ReleaseLookSuppression();
            return;
        }
        if (g_lookSuppressedController && g_lookSuppressedController != tick.controller) ReleaseLookSuppression();
        tick.controller->bIgnoreLookInput = 1;
        g_lookSuppressedController = tick.controller;
    }

    void NotifySpectatorIconSetting(UTgClientSettings* settings) {
        settings->OnSettingsChanged(static_cast<int>(ESETTING_TYPE::SET_SPECTATORPLAYERICONS), true);
    }

    void RestoreNametagOverride() {
        UTgClientSettings* const settings = g_nametagOverride.settings;
        if (ReplayEngine::IsLiveInstance(settings, UTgClientSettings::StaticClass()) && settings->bEnableSpecatorPlayerIcons != g_nametagOverride.originalVisible) {
            settings->bEnableSpecatorPlayerIcons = g_nametagOverride.originalVisible;
            NotifySpectatorIconSetting(settings);
        }
        g_nametagOverride = {};
    }

    void ApplyNametagOverride(const TickContext& tick) {
        if (!ReplayProduct::state.hideNametags.load(std::memory_order_acquire) || !ReplayPlayback::IsActive() || !tick.demoController) {
            RestoreNametagOverride();
            return;
        }

        UTgClientSettings* const settings = tick.demoController->STATIC_GetClientSettings();
        if (!ReplayEngine::IsLiveInstance(settings, UTgClientSettings::StaticClass())) return;
        if (g_nametagOverride.settings != settings) {
            RestoreNametagOverride();
            g_nametagOverride.settings = settings;
            g_nametagOverride.originalVisible = settings->bEnableSpecatorPlayerIcons;
        }
        if (!settings->bEnableSpecatorPlayerIcons) return;

        settings->bEnableSpecatorPlayerIcons = false;
        NotifySpectatorIconSetting(settings);
    }

    void StopRecording() {
        ReplayPublisher::Stop();
        ReplayCompat::RecordingStream::Stop();
        g_recordingActive = false;
        g_recordingStartedAt = 0;
        ReplayCompatibility::SetClientRecordingActive(false);
    }

    void EndPlayback() {
        ReplayTransport::EndPlayback();
        g_joinHandoverPending = false;
        g_playbackSession.store(ReplayCompat::StreamPlayback::Active(), std::memory_order_release);
        ReplayProduct::state.quickControlsVisible.store(false, std::memory_order_release);
        ReleaseLookSuppression();
        RestoreNametagOverride();
        if (!ReplayCompat::StreamPlayback::Active()) ReplayCompatibility::SetDemoPlaybackActive(false);
        ReplayCompat::FastForward::Disarm();
        ReplayClips::Cancel();
        ReplayPlayback::Clear();
        ReplaySpectatorHud::Reset();
        ReplaySoundCheck::Stop();
    }

    bool BeginRecording(APlayerController* controller, const std::string& name, const bool share, const std::string& password = {}, const int delaySeconds = 0) {
        if (ReplayCompat::StreamPlayback::Active()) return false;
        ReplayCompatibility::SetDemoPlaybackActive(false);
        g_recordingActive = true;
        g_recordingStartedAt = GetTickCount64();
        if (!ReplayCompatibility::SetClientRecordingActive(true)) {
            StopRecording();
            return false;
        }

        // Only a stream request shares live, and only with a connected publisher key.
        ReplayCompat::RecordingStream::Arm(share && !ReplayRelay::GetConfig(ReplayRelay::Role::Share).token.empty());
        const bool dispatched = RunCommand(controller, L"DEMOREC " + ReplayText::Utf8ToWide(name));
        ReplayCompat::RecordingStream::Finish();
        if (!dispatched) {
            StopRecording();
            return false;
        }
        SetActiveRecording(name + ".demo");
        if (ReplayCompat::RecordingStream::Active()) {
            const std::wstring directory = ReplayLibrary::Directory();
            if (!directory.empty()) ReplayPublisher::Begin(directory + L"\\" + ReplayText::Utf8ToWide(name) + L".demo", name, password, delaySeconds);
        }
        return true;
    }

    // Native cancellation only clears a stream that is still pending. Once its
    // demo is playing, the demo itself must be stopped or the game keeps the
    // driver and the downloader alive.
    void CancelStream(const TickContext& tick) {
        const bool playing = !ReplayCompat::StreamPlayback::Pending();
        ReplayCompat::StreamPlayback::Cancel();
        if (playing) RunCommand(tick.controller, L"DEMOSTOP");
    }

    void EndStreamWithMessage(std::string message) {
        g_streamStopping = true;
        g_streamMessage = std::move(message);
        ReplayCompat::StreamPlayback::Cancel();
        ProductExtension::NotifyEngineObjectsInvalidated();
        EndPlayback();
        ReplayPlayback::SuppressDetectionUntilExit();
    }

    void ClearSessionSnapshot() {
        std::scoped_lock lock(g_snapshotMutex);
        Snapshot cleared;
        g_snapshot = std::move(cleared);
    }

    // Each handler returns true when the request may have replaced the world
    // or controller, so the tick must not publish through stale pointers.

    bool Handle(const Requests::StartRecording& request, const TickContext& tick) {
        if (!ReplayCompatibility::IsInstalled() || !tick.controller || !tick.world || !tick.liveMatch || ReplayPlayback::IsActive() || g_recordingActive) return false;

        const std::string requested = request.name.empty() ? ReplayProduct::PlannedRecordingName() : request.name;
        const std::string champion = ReplayEngine::LocalChampionName(tick.controller);
        BeginRecording(tick.controller, ReplayLibrary::MakeRecordingName(requested, tick.world, champion), request.share, request.password.text, request.delaySeconds);
        return false;
    }

    bool Handle(const Requests::Stop&, const TickContext& tick) {
        ReplayTransport::EndPlayback();
        const bool streaming = ReplayCompat::StreamPlayback::Active();
        if (g_streamStopping) {
            // The game may have missed the first cancellation (map travel); ask again.
            if (streaming) CancelStream(tick);
            return false;
        }
        if (streaming) {
            g_streamStopping = true;
            g_streamMessage = "Stopping stream...";
            CancelStream(tick);
        }
        const bool worldMayHaveChanged = streaming || RunCommand(tick.controller, L"DEMOSTOP");
        if (worldMayHaveChanged) ProductExtension::NotifyEngineObjectsInvalidated();
        StopRecording();
        EndPlayback();
        ReplayPlayback::SuppressDetectionUntilExit();
        g_mode.store(Mode::Unavailable, std::memory_order_release);
        ClearSessionSnapshot();
        ReplayCatalog::Refresh();
        return worldMayHaveChanged;
    }

    bool Handle(const Requests::Play& request, const TickContext& tick) {
        if (!ReplayCompatibility::IsInstalled() || !tick.controller || !tick.world || tick.liveMatch || g_recordingActive || ReplayPlayback::IsActive() || ReplayCompat::StreamPlayback::Active()) return false;

        const std::wstring replayName = ReplayLibrary::ToCommandName(request.fileName);
        if (replayName.empty()) return false;
        if (!ReplayCompatibility::SetDemoPlaybackActive(true)) return false;
        if (ReplayClipFile::IsClip(ReplayLibrary::PathFor(request.fileName))) ReplayCompat::FastForward::ArmForClip();
        ReplayPlayback::Begin();
        ReplayPlayback::BeginTravelQuietWindow();

        overlayState.menuOpen.store(false, std::memory_order_release);
        if (!RunCommand(tick.controller, L"DEMOPLAY \"" + replayName + L"\"")) {
            EndPlayback();
            return false;
        }
        ProductExtension::NotifyEngineObjectsInvalidated();
        ReplayTransport::BeginPlayback(ReplayCatalog::TimelineFor(request.fileName), true);
        SetActiveRecording(request.fileName);
        g_joinHandoverPending = true;
        return true;
    }

    bool Handle(const Requests::PlayStream& request, const TickContext& tick) {
        namespace Stream = ReplayCompat::StreamPlayback;
        if (!ReplayCompatibility::IsInstalled() || !tick.controller || !tick.world || tick.liveMatch || g_recordingActive || ReplayPlayback::IsActive() || Stream::Active()) {
            g_streamMessage = "Return to the lobby and stop the current replay before watching a stream.";
            return false;
        }
        ReplayStreamCatalog::Match match;
        if (!ReplayStreamCatalog::FindReady(request.id, match)) {
            g_streamMessage = "This stream is no longer ready. Refresh the match list and try again.";
            ReplayStreamCatalog::Refresh();
            return false;
        }
        if (!Stream::Prepare(g_streamMessage, match.id, match.relay)) return false;
        if (!ReplayCompatibility::SetDemoPlaybackActive(true)) {
            Stream::Release();
            g_streamMessage = "Replay compatibility hooks are unavailable.";
            return false;
        }
        ReplayPlayback::Begin(kStreamStartTimeoutMs);
        g_playbackSession.store(true, std::memory_order_release);
        ReplayTransport::BeginPlayback(nullptr, false);

        // Native DEMOPLAY creates the driver; Arm makes the init hook associate
        // only that driver with the relay. Its worker then fetches through us.
        Stream::Arm();
        RunCommand(tick.controller, L"DEMOPLAY stream" + std::to_wstring(match.id));
        const bool started = Stream::FinishDispatch(g_streamMessage);
        ProductExtension::NotifyEngineObjectsInvalidated();
        if (!started) {
            g_streamStopping = Stream::Active();
            EndPlayback();
            ReplayPlayback::SuppressDetectionUntilExit();
            return true;
        }
        g_streamStopping = false;
        g_streamMessage.clear();
        SetActiveRecording(match.name);
        g_joinHandoverPending = true;
        ReplayPlayback::BeginTravelQuietWindow();
        overlayState.menuOpen.store(false, std::memory_order_release);
        return true;
    }

    bool CanChangeFiles() {
        return !g_recordingActive && !ReplayPlayback::IsActive() && !ReplayCompat::StreamPlayback::Active();
    }

    bool Handle(const Requests::Delete& request, const TickContext&) {
        if (!CanChangeFiles() || !ReplayLibrary::IsSafeFileName(request.fileName) || !ReplayLibrary::DeleteRecording(request.fileName)) return false;
        ReplayCatalog::Refresh(true);
        return false;
    }

    bool Handle(const Requests::Rename& request, const TickContext&) {
        std::string renamed;
        if (!CanChangeFiles() || !ReplayLibrary::IsSafeFileName(request.fileName) || !ReplayLibrary::RenameRecording(request.fileName, request.newName, renamed)) return false;
        ReplayCatalog::Refresh();
        return false;
    }

    bool Handle(const Requests::PauseToggle&, const TickContext& tick) {
        return HasControls(tick) && ReplayTransport::TogglePause(TransportContext(tick));
    }

    bool Handle(const Requests::SetPaused& request, const TickContext& tick) {
        return HasControls(tick) && ReplayTransport::SetPaused(TransportContext(tick), request.paused);
    }

    bool Handle(const Requests::Seek& request, const TickContext& tick) {
        return HasControls(tick) && ReplayTransport::Seek(TransportContext(tick), request.fraction);
    }

    bool Handle(const Requests::SeekBy& request, const TickContext& tick) {
        return HasControls(tick) && ReplayTransport::SeekBy(TransportContext(tick), request.seconds);
    }

    bool Handle(const Requests::SetSpeed& request, const TickContext& tick) {
        return HasControls(tick) && ReplayTransport::SetSpeed(TransportContext(tick), request.speed);
    }

    bool Handle(const Requests::CycleTarget& request, const TickContext& tick) {
        if (!HasControls(tick)) return false;

        ReplayRoster::EnsureBuilt(tick.world, GetTickCount64());
        if (!ReplayRoster::CycleTarget(tick.demoController, request.reverse)) {
            const auto cameraMode = tick.demoController->m_CameraMode;
            tick.demoController->SetNewSpectatorMode(TEnumAsByte<ESpectatorMode>(ESpectatorMode::SPECMODE_Manual));
            tick.demoController->SetPendingSpecCycle(TEnumAsByte<ESpectatorCameraCycle>(ESpectatorCameraCycle::SpecCycle_Player));
            tick.demoController->CycleNext(false, request.reverse);
            if (ReplayRoster::IsFollowCameraMode(cameraMode.GetValue())) tick.demoController->SetSpectatorCameraMode(cameraMode, true);
        }
        return true;
    }

    bool Handle(const Requests::SpectateTarget& request, const TickContext& tick) {
        if (!HasControls(tick)) return false;
        ReplayRoster::EnsureBuilt(tick.world, GetTickCount64());
        return ReplayRoster::ApplyTarget(tick.demoController, request.index);
    }

    bool IsWatchingSavedReplay(const TickContext& tick) {
        return HasControls(tick) && !ReplayCompat::StreamPlayback::Active();
    }

    bool Handle(const Requests::ClipMark&, const TickContext& tick) {
        const std::string source = ActiveRecording();
        if (!IsWatchingSavedReplay(tick) || source.empty()) return false;

        int frame = 0;
        int totalFrames = 0;
        tick.world->GetDemoFrameInfo(&frame, &totalFrames);
        ReplayClips::Mark(source, frame);
        return false;
    }

    bool Handle(const Requests::ClipRecent&, const TickContext& tick) {
        const std::string source = ActiveRecording();
        if (!IsWatchingSavedReplay(tick) || source.empty()) return false;

        int frame = 0;
        int totalFrames = 0;
        tick.world->GetDemoFrameInfo(&frame, &totalFrames);
        ReplayClips::SaveRecent(source, frame);
        return false;
    }

    bool Handle(const Requests::ClipCancel&, const TickContext&) {
        ReplayClips::Cancel();
        return false;
    }

    void FillClipStatus(Snapshot& next, const TickContext& tick) {
        ReplayClips::Update();
        const ReplayClips::Status clip = ReplayClips::GetStatus();
        next.canClip = ReplayPlayback::IsActive() && IsWatchingSavedReplay(tick) && !next.activeRecording.empty();
        next.clipMarking = clip.marking;
        next.clipCanEnd = next.canClip && ReplayClips::CanEnd(next.playbackFrame);
        next.clipCanSaveRecent = next.canClip && ReplayClips::CanSaveRecent(next.playbackFrame);
        next.clipStartFrame = clip.startFrame;
        next.clipStartSeconds = clip.startSeconds;
        next.clipSaving = clip.saving;
        next.clipSavedFileName = clip.savedFileName;
        next.clipSavedSeconds = clip.savedSeconds;
        next.clipError = clip.error;
    }

    bool Execute(const Request& request, const TickContext& tick) {
        return std::visit([&](const auto& value) { return Handle(value, tick); }, request);
    }

    void RunJoinHandover(const TickContext& tick) {
        if (!g_joinHandoverPending || !HasControls(tick)) return;
        g_joinHandoverPending = false;

        ReplayRoster::EnsureBuilt(tick.world, GetTickCount64());
        if (!ReplayProduct::state.pauseOnJoin.load(std::memory_order_acquire) || ReplayCompat::StreamPlayback::Active()) return;

        ReplayTransport::RememberSpeed(TransportContext(tick));
        if (!tick.demoController->m_bIsPaused) tick.demoController->Pause();
        overlayState.menuOpen.store(false, std::memory_order_release);
        ReplayProduct::state.quickControlsVisible.store(true, std::memory_order_release);
    }

    bool TryStartAutomaticRecording(const TickContext& tick) {
        if (!tick.liveMatch) g_autoRecordMatch = 0;
        if (!ReplayCompatibility::IsInstalled() || !ReplayProduct::state.autoRecord.load(std::memory_order_acquire) || !tick.liveMatch || g_recordingActive || ReplayPlayback::IsActive() || !tick.world || !tick.world->GRI) return false;

        if (!ReplayEngine::IsLiveInstance(tick.world->GRI, ATgRepInfo_Game::StaticClass())) return false;
        const auto gameType = static_cast<ATgRepInfo_Game*>(tick.world->GRI)->r_GameType.GetValue();
        if (gameType == ETG_GAME_TYPE::TGT_UNSET || gameType == ETG_GAME_TYPE::TGT_BATTLE_SHOOTINGRANGE || gameType == ETG_GAME_TYPE::TGT_CHAOS_SHOOTINGRANGE) return false;

        // One attempt per match, keyed by its replication info.
        const auto match = reinterpret_cast<std::uintptr_t>(tick.world->GRI);
        if (g_autoRecordMatch == match) return false;
        g_autoRecordMatch = match;

        const std::string champion = ReplayEngine::LocalChampionName(tick.controller);
        return BeginRecording(tick.controller, ReplayLibrary::MakeRecordingName(ReplayProduct::PlannedRecordingName(), tick.world, champion), false);
    }

    Mode ResolveMode(const TickContext& tick) {
        if (g_recordingActive) return Mode::Recording;
        if (ReplayCompat::StreamPlayback::Active() || ReplayPlayback::IsActive()) return Mode::Playback;
        if (!tick.controller || !tick.world) return Mode::Unavailable;
        return Mode::Idle;
    }

    ReplayRuntime::Stage ResolveStage(const Snapshot& next) {
        using ReplayRuntime::Stage;
        switch (next.mode) {
            case Mode::Recording:
                return Stage::Recording;
            case Mode::Playback:
                if (!next.playbackControlsReady) return Stage::PlaybackLoading;
                return next.paused ? Stage::PlaybackPaused : Stage::PlaybackPlaying;
            case Mode::Idle:
                return next.liveMatch ? Stage::MatchLive : Stage::Lobby;
            case Mode::Unavailable:
            default:
                return Stage::NoGame;
        }
    }

    void RefreshRoster(AWorldInfo* world, const ULONGLONG now) {
        if (now < g_nextRosterUpdate) return;
        g_nextRosterUpdate = now + kRosterIntervalMs;
        ReplayRoster::Refresh(world, now);
    }

    void FillRoster(Snapshot& next) {
        next.targets = ReplayRoster::Targets();
        next.rosterRows = ReplayRoster::Rows();
        next.activeTarget = ReplayRoster::ActiveIndex();
    }

    void PublishSnapshot(const TickContext& tick, const ULONGLONG now) {
        Snapshot next;
        {
            std::scoped_lock lock(g_snapshotMutex);
            next.activeRecording = g_snapshot.activeRecording;
        }

        const bool playing = ReplayPlayback::IsActive();
        next.liveMatch = tick.liveMatch;
        next.recordingShared = ReplayCompat::RecordingStream::Active();
        next.recordingShareMessage = ReplayCompat::RecordingStream::Message();
        next.streaming = ReplayCompat::StreamPlayback::Active();
        next.streamStopping = g_streamStopping;
        next.streamBuffering = !g_streamStopping && ReplayCompat::StreamPlayback::Buffering();
        next.streamComplete = !g_streamStopping && ReplayCompat::StreamPlayback::Complete();
        next.streamMessage = g_streamMessage;
        next.mode = ResolveMode(tick);
        next.loadPhase = playing && ReplayCompat::StreamPlayback::Pending() ? ReplayRuntime::LoadPhase::WaitingForStream : ReplayPlayback::Phase();
        next.playbackControlsReady = ReplayPlayback::AreControlsReady();
        next.canStartRecording = ReplayCompatibility::IsInstalled() && next.mode == Mode::Idle && next.liveMatch;

        if (playing && HasControls(tick)) {
            ReplayTransport::FillStatus(next, TransportContext(tick), now);
            RefreshRoster(tick.world, now);
            ReplayRoster::MaintainAttachedTarget(tick.demoController, ReplayProduct::state.keepAttached.load(std::memory_order_acquire));
            FillRoster(next);
            ReplaySoundCheck::Update({tick.demoController, next.activeRecording, next.streaming, next.paused || next.streamBuffering || next.seeking}, now);
        } else if (playing) {
            if (tick.world) RefreshRoster(tick.world, now);
            FillRoster(next);
        } else {
            ReplayRoster::Clear();
        }
        if (playing) {
            next.soundVerdict = ReplaySoundCheck::Verdict();
            next.soundReport = ReplaySoundCheck::Report();
        }

        FillClipStatus(next, tick);

        if (g_recordingActive && g_recordingStartedAt != 0) next.recordingSeconds = static_cast<int>((now - g_recordingStartedAt) / 1000ull);

        next.localChampion = ReplayEngine::LocalChampionName(tick.controller);
        if (!playing && next.liveMatch && tick.world) next.plannedFileName = ReplayLibrary::MakeRecordingName(ReplayProduct::PlannedRecordingName(), tick.world, next.localChampion) + ".demo";
        next.stage = ResolveStage(next);

        const Mode previous = g_previousMode;
        g_previousMode = next.mode;
        g_mode.store(next.mode, std::memory_order_release);

        const bool recordingJustEnded = previous == Mode::Recording && next.mode != Mode::Recording;
        if (recordingJustEnded) next.activeRecording.clear();

        const auto catalog = ReplayCatalog::Current();
        next.canStartPlayback = next.mode == Mode::Idle && !next.liveMatch && !catalog->loading && !catalog->files.empty();
        {
            std::scoped_lock lock(g_snapshotMutex);
            g_snapshot = std::move(next);
        }
        if (recordingJustEnded) ReplayCatalog::Refresh();
    }

    // Returns true when the transition ended the session for this tick.
    bool ApplyPlaybackTransition(const ReplayPlayback::Transition transition) {
        if (transition == ReplayPlayback::Transition::None) return false;
        if (ReplayCompat::StreamPlayback::Active()) {
            EndStreamWithMessage(transition == ReplayPlayback::Transition::StartupTimedOut ? "Stream did not start within two minutes. Check the distributor and game log." : "Stream playback ended.");
            return true;
        }
        EndPlayback();
        return false;
    }

    void HandleResetSession() {
        if (!g_resetSessionRequested.exchange(false, std::memory_order_acq_rel)) return;
        if (!ReplayPlayback::IsActive() && !ReplayCompat::StreamPlayback::Active()) {
            StopRecording();
            EndPlayback();
        }
        g_autoRecordMatch = 0;
        g_nextStatusUpdate = 0;
        g_nextRosterUpdate = 0;
    }

    // Returns false when a stream failure ended the session for this tick.
    bool MaintainStream() {
        if (!g_streamStopping && ReplayCompat::StreamPlayback::Active()) {
            const std::string error = ReplayCompat::StreamPlayback::Error();
            if (!error.empty()) {
                EndStreamWithMessage(error);
                return false;
            }
        }
        if (!g_streamStopping) return true;

        if (ReplayCompat::StreamPlayback::Release()) {
            g_streamStopping = false;
            if (g_streamMessage == "Stopping stream...") g_streamMessage = "Stream stopped.";
            EndPlayback();
            SetActiveRecording({});
            ReplayCatalog::Refresh(true);
        } else if (const ULONGLONG now = GetTickCount64(); now >= g_nextStopRetry) {
            g_nextStopRetry = now + kStopRetryIntervalMs;
            Enqueue(Requests::Stop{});
        }
        return true;
    }

    void MaintainSharedRecording(const ULONGLONG now) {
        if (!g_recordingActive) return;
        const bool wasShared = ReplayCompat::RecordingStream::Active();
        ReplayCompat::SetDemoRecordRate(wasShared ? ReplayStreamValidation::TickRate : ReplayProduct::state.recordRate.load(std::memory_order_acquire));
        ReplayCompat::RecordingStream::Tick(now);
        if (wasShared && !ReplayCompat::RecordingStream::Active()) ReplayPublisher::Stop();
        // The recording was started for the stream; a refused key ends both.
        if (ReplayCompat::RecordingStream::Active() && ReplayPublisher::KeyRejected()) Enqueue(Requests::Stop{});
    }
} // namespace

namespace ReplayRuntime {
    void OnGameTick() {
        ReplayCompat::FastForward::Update();
        ReplayTransport::UpdateSeek();
        HandleResetSession();
        ReplayCompatibility::EnsureInstalled();
        if (!MaintainStream()) return;

        const ULONGLONG now = GetTickCount64();
        MaintainSharedRecording(now);

        const std::optional<Request> request = Dequeue();
        const bool overlayOwnsMouse = ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire);
        if (!request && now < g_nextStatusUpdate) return;
        g_nextStatusUpdate = now + (overlayOwnsMouse ? kOverlayIntervalMs : kStatusIntervalMs);
        if (!request && ReplayPlayback::IsInTravelQuietWindow(now)) return;

        const ReplayEngine::ObjectContext objects = ReplayEngine::ResolveObjectContext();
        TickContext tick;
        tick.controller = objects.controller;
        tick.world = objects.world;
        tick.demoController = ReplayEngine::AsDemoController(objects.controller);

        if (!g_streamStopping && ApplyPlaybackTransition(ReplayPlayback::Update(tick.controller, tick.world, tick.demoController, now))) return;
        ReplayTransport::Update(ReplayPlayback::IsActive() && tick.demoController && tick.world && !ReplayCompat::StreamPlayback::Active());
        ReplayPlayback::RefreshPrecaches(tick.world, now);
        tick.liveMatch = ReplayEngine::IsLiveMatch(tick.controller, tick.world);

        ReplayCompatibility::EnsureCombatPlayerId(tick.controller);
        ApplyLookSuppression(tick);
        RunJoinHandover(tick);
        ApplyNametagOverride(tick);
        ReplayObjectiveAlerts::Update(ReplayPlayback::AreControlsReady() ? tick.demoController : nullptr, tick.world);
        ReplayCompat::DeployableLinks::Repair(tick.world);

        if (request && Execute(*request, tick)) return;
        if (TryStartAutomaticRecording(tick)) return;
        PublishSnapshot(tick, now);
    }

    void ResetSession() {
        g_resetSessionRequested.store(true, std::memory_order_release);
    }

    Snapshot GetSnapshot() {
        std::scoped_lock lock(g_snapshotMutex);
        return g_snapshot;
    }

    OverlaySnapshot GetOverlaySnapshot() {
        std::scoped_lock lock(g_snapshotMutex);
        return {g_snapshot.mode, g_snapshot.stage, g_snapshot.loadPhase, g_snapshot.paused, g_snapshot.streaming, g_snapshot.streamBuffering, g_snapshot.streamStopping, g_snapshot.playbackSpeed, g_snapshot.playbackPercent, g_snapshot.recordingSeconds, g_snapshot.activeRecording};
    }

    bool IsActive() {
        const Mode mode = g_mode.load(std::memory_order_acquire);
        return mode == Mode::Recording || mode == Mode::Playback || g_playbackSession.load(std::memory_order_acquire);
    }

    bool IsPlaying() {
        return g_mode.load(std::memory_order_acquire) == Mode::Playback || g_playbackSession.load(std::memory_order_acquire);
    }

    void RequestStartRecording(const std::string& requestedName, const bool share, const std::string& password, const int delaySeconds) {
        if (password.size() > kPasswordLimit) return;
        Requests::StartRecording request{requestedName, share, {}, delaySeconds};
        if (share) std::copy(password.begin(), password.end(), request.password.text);
        Enqueue(std::move(request));
    }

    void RequestStop() {
        Enqueue(Requests::Stop{});
    }

    void RequestDelete(const std::string& fileName) {
        Enqueue(Requests::Delete{fileName});
    }

    void RequestRename(const std::string& fileName, const std::string& newName) {
        Enqueue(Requests::Rename{fileName, newName});
    }

    void RequestPlay(const std::string& fileName) {
        overlayState.menuOpen.store(false, std::memory_order_release);
        g_playbackSession.store(true, std::memory_order_release);
        ReplayProduct::state.quickControlsVisible.store(ReplayProduct::state.pauseOnJoin.load(std::memory_order_acquire), std::memory_order_release);
        Enqueue(Requests::Play{fileName});
    }

    void RequestPlayStream(const int id) {
        Enqueue(Requests::PlayStream{id});
    }

    void RequestPauseToggle() {
        Enqueue(Requests::PauseToggle{});
    }

    void RequestSetPaused(const bool paused) {
        Enqueue(Requests::SetPaused{paused});
    }

    void RequestSeek(const float fraction) {
        Enqueue(Requests::Seek{fraction});
    }

    void RequestSeekBy(const float seconds) {
        Enqueue(Requests::SeekBy{seconds});
    }

    void RequestPlaybackSpeed(const float speed) {
        Enqueue(Requests::SetSpeed{speed});
    }

    void RequestCycleTarget(const bool reverse) {
        Enqueue(Requests::CycleTarget{reverse});
    }

    void RequestSpectateTarget(const int targetIndex) {
        Enqueue(Requests::SpectateTarget{targetIndex});
    }

    void RequestClipMark() {
        Enqueue(Requests::ClipMark{});
    }

    void RequestClipCancel() {
        Enqueue(Requests::ClipCancel{});
    }

    void RequestClipRecent() {
        Enqueue(Requests::ClipRecent{});
    }
} // namespace ReplayRuntime
