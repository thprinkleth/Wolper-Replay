#pragma once

#include <array>
#include <string>
#include <vector>

// The game-thread owner of every replay session. The UI never touches a
// UObject: it posts requests and reads a snapshot.
namespace ReplayRuntime {
    enum class Mode {
        Unavailable,
        Idle,
        Recording,
        Playback,
    };

    enum class Stage {
        NoGame,
        Lobby,
        MatchLive,
        Recording,
        PlaybackLoading,
        PlaybackPlaying,
        PlaybackPaused,
    };

    enum class LoadPhase {
        None,
        Travelling,
        WorldReady,
        Stabilising,
        Ready,
        WaitingForStream,
    };

    // What the sound check of a playing replay or stream found.
    enum class SoundVerdict {
        Checking,
        Unavailable,
        Playing,
        Silent,
        PoolFull,
        GameMuted,
        WindowsMuted,
        NoOutput,
    };

    struct SpectatorTarget {
        std::string name;
        std::string champion;
        int column = 0;
        int row = 0;
        int teamId = -1;
        bool alive = true;
        bool present = false;
    };

    struct DeviceCooldown {
        std::string binding;
        int deviceId = 0;
        float remainingSeconds = 0.0f;
        float totalSeconds = 0.0f;
        bool available = false;
    };

    struct SpectatedHud {
        bool ultimateAvailable = false;
        float ultimatePercent = 0.0f;
        std::array<int, 5> deviceIds{};
        std::array<DeviceCooldown, 3> cooldowns{};
    };

    struct Snapshot {
        Mode mode = Mode::Unavailable;
        Stage stage = Stage::NoGame;
        LoadPhase loadPhase = LoadPhase::None;

        bool liveMatch = false;
        bool canStartRecording = false;
        bool recordingShared = false;
        std::string recordingShareMessage;
        bool canStartPlayback = false;
        bool playbackControlsReady = false;
        bool paused = false;
        bool streaming = false;
        bool streamBuffering = false;
        bool streamComplete = false;
        bool streamStopping = false;
        std::string streamMessage;

        float playbackSpeed = 1.0f;
        float playbackPercent = 0.0f;
        float playbackSeconds = 0.0f;
        float playbackDurationSeconds = 0.0f;
        bool playbackTimingAvailable = false;
        int playbackFrame = 0;
        int playbackTotalFrames = 0;
        // A seek playing the replay up to its target.
        bool seeking = false;
        float seekProgress = 0.0f;
        int seekTargetFrame = 0;
        float seekTargetSeconds = 0.0f;
        int activeTarget = -1;
        int recordingSeconds = 0;

        std::string activeRecording;
        std::string plannedFileName;
        std::string localChampion;

        std::vector<SpectatorTarget> targets;
        int rosterRows = 0;

        // Clips of the saved replay being watched.
        bool canClip = false;
        bool clipMarking = false;
        bool clipCanEnd = false;
        bool clipCanSaveRecent = false;
        int clipStartFrame = 0;
        float clipStartSeconds = 0.0f;
        bool clipSaving = false;
        std::string clipSavedFileName;
        float clipSavedSeconds = 0.0f;
        std::string clipError;

        SoundVerdict soundVerdict = SoundVerdict::Checking;
        // Plain text a viewer can paste to whoever helps them.
        std::string soundReport;
    };

    struct OverlaySnapshot {
        Mode mode = Mode::Unavailable;
        Stage stage = Stage::NoGame;
        LoadPhase loadPhase = LoadPhase::None;
        bool paused = false;
        bool streaming = false;
        bool streamBuffering = false;
        bool streamStopping = false;
        float playbackSpeed = 1.0f;
        float playbackPercent = 0.0f;
        int recordingSeconds = 0;
        std::string activeRecording;
    };

    void OnGameTick();
    void ResetSession();

    Snapshot GetSnapshot();
    OverlaySnapshot GetOverlaySnapshot();
    bool IsActive();
    bool IsPlaying();

    // `share` also streams the recording, `delaySeconds` behind live, when a
    // publisher key is connected.
    void RequestStartRecording(const std::string& requestedName = {}, bool share = false, const std::string& password = {}, int delaySeconds = 0);
    void RequestStop();
    void RequestDelete(const std::string& fileName);
    void RequestRename(const std::string& fileName, const std::string& newName);

    void RequestPlay(const std::string& fileName);
    void RequestPlayStream(int id);
    void RequestPauseToggle();
    void RequestSetPaused(bool paused);
    // A point on the timeline, 0 to 1: by time when the replay's timing is
    // known, else by frame.
    void RequestSeek(float fraction);
    // Negative goes back.
    void RequestSeekBy(float seconds);
    void RequestPlaybackSpeed(float speed);
    void RequestCycleTarget(bool reverse);
    void RequestSpectateTarget(int targetIndex);
    // Starts a clip at the current frame, or ends and saves the open one.
    void RequestClipMark();
    void RequestClipCancel();
    // Saves the last ReplayClips::kRecentClipSeconds before the current frame.
    void RequestClipRecent();
} // namespace ReplayRuntime
