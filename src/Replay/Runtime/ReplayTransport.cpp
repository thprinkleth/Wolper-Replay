#include "src/Replay/Runtime/ReplayTransport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/FastForward.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/ReceivedHealing.h"
#include "src/Replay/Compat/SeekPresentation.h"
#include "src/Replay/ReplayCompatibility.h"
#include "src/Replay/Runtime/ReplayCooldowns.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayRoster.h"
#include "src/Replay/Support/ReplayMemory.h"
#include "src/Runtime/ProductExtension.h"

namespace ReplayTransport {
    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr float kMinimumSpeed = 0.1f;
        constexpr float kMaximumSpeed = 100.0f;
        constexpr float kMaximumReportedSpeed = 200.0f;
        constexpr float kCheckpointIntervalSeconds = 1.0f;
        // At MaxRewindPoints the engine keeps the first and the newest
        // NumRecentRewindPoints and drops older ones in rotation, so earlier
        // checkpoints thin out instead of disappearing. 1,800 one-second
        // checkpoints cover a 30-minute match; at about 150 to 190 KB each that
        // is up to about 300 MB while a replay plays.
        constexpr int kMaximumCheckpoints = 1800;
        constexpr float kAssumedFramesPerSecond = 30.0f;
        constexpr ULONGLONG kRewindPointQueryIntervalMs = 1000;
        constexpr int kMaximumRewindPoints = 4096;
        static_assert(kMaximumCheckpoints <= kMaximumRewindPoints);

        // A forward seek hands the driver every packet up to its target in one
        // tick, with the world paused and the recorded effects filtered: a
        // 6-minute jump is about 45,000 bunches and 1 MB, mostly property
        // updates of actors that live through it. Ticking a paused world for
        // every two seconds of replay instead let what spawned on the way pile
        // up and crashed in particle code.
        // A checkpoint further ahead than this is restored instead of playing
        // up to it.
        constexpr double kRestoreAheadSeconds = 10.0;

        std::shared_ptr<const ReplayLibrary::Timeline> g_timeline;
        bool g_seekable = true;
        std::vector<int> g_rewindPointFrames;
        ULONGLONG g_nextRewindPointQuery = 0;
        // Native pause zeroes world dilation without recording the chosen speed.
        float g_selectedSpeed = 1.0f;
        bool g_hasSelectedSpeed = false;

        struct CheckpointOverride {
            UDemoRecDriver* driver = nullptr;
            int objectIndex = -1;
            FName name;
            float originalInterval = 0.0f;
            int originalMaximum = 0;
            float interval = 0.0f;
        };
        CheckpointOverride g_checkpoints;

        struct PlaybackMode {
            bool paused = false;
            float speed = 1.0f;
        };

        // A forward seek in progress. The engine keeps capturing checkpoints on
        // the way, so a later jump back into the skipped part restores nearby.
        struct CatchUp {
            bool active = false;
            int fromFrame = 0;
            int targetFrame = 0;
            // The frame the driver was last told to play up to.
            int writtenFrame = 0;
            // RealTimeSeconds of the last world tick seen.
            float worldTime = 0.0f;
            Clock::time_point startedAt;
            PlaybackMode resume;
        };
        CatchUp g_catchUp;

        bool IsLiveDriver(UDemoRecDriver* driver) {
            return ReplayEngine::IsLiveInstance(static_cast<UNetDriver*>(driver), UDemoRecDriver::StaticClass()) && ReplayMemory::IsReadable(&driver->MaxRewindPoints, sizeof(driver->MaxRewindPoints)) && ReplayMemory::IsReadable(&driver->RewindPointInterval, sizeof(driver->RewindPointInterval));
        }

        UDemoRecDriver* LiveDemoDriver() {
            void** const slot = ReplayCompat::ResolveDemoDriverSlot();
            auto* const driver = slot ? static_cast<UDemoRecDriver*>(*slot) : nullptr;
            return IsLiveDriver(driver) ? driver : nullptr;
        }

        // The last frame TickDispatch plays; UpdateDemoTime only counts it up.
        std::int32_t* PlayedFrameField(UDemoRecDriver* driver) {
            if (!driver || !ReplayMemory::HasField<std::int32_t>(driver, ReplayCompat::kDemoDriverFrameOffset)) return nullptr;
            return ReplayMemory::FieldAt<std::int32_t>(driver, ReplayCompat::kDemoDriverFrameOffset);
        }

        bool MatchesOverride(UDemoRecDriver* driver) {
            return driver == g_checkpoints.driver && driver->ObjectInternalInteger == g_checkpoints.objectIndex && driver->Name.Index == g_checkpoints.name.Index && driver->Name.Number == g_checkpoints.name.Number;
        }

        void RestoreCheckpointSettings() {
            UDemoRecDriver* const driver = g_checkpoints.driver;
            if (driver && IsLiveDriver(driver) && MatchesOverride(driver)) {
                if (driver->RewindPointInterval == g_checkpoints.interval) driver->RewindPointInterval = g_checkpoints.originalInterval;
                if (driver->MaxRewindPoints == kMaximumCheckpoints) driver->MaxRewindPoints = g_checkpoints.originalMaximum;
                DebugLog::Print("replay checkpoint settings restored: interval=%.2f max=%d", g_checkpoints.originalInterval, g_checkpoints.originalMaximum);
            }
            g_checkpoints = {};
        }

        // The engine counts the interval in frames at an assumed 30 FPS.
        // Scaled by the replay's own frame rate, checkpoints come about
        // kCheckpointIntervalSeconds apart however often it was recorded.
        float EngineCheckpointInterval() {
            if (!g_timeline || g_timeline->frameSeconds.size() < 2 || !(g_timeline->frameSeconds.back() > 0.0)) return kCheckpointIntervalSeconds;
            const double framesPerSecond = static_cast<double>(g_timeline->frameSeconds.size() - 1) / g_timeline->frameSeconds.back();
            return kCheckpointIntervalSeconds * static_cast<float>(framesPerSecond / kAssumedFramesPerSecond);
        }

        // Disabled checkpoints stay disabled; higher limits are kept.
        void OverrideCheckpointSettings() {
            UDemoRecDriver* const driver = LiveDemoDriver();
            if (!driver) {
                RestoreCheckpointSettings();
                return;
            }
            if (MatchesOverride(driver)) return;

            RestoreCheckpointSettings();
            if (driver->MaxRewindPoints <= 0) return;

            const float interval = driver->RewindPointInterval;
            g_checkpoints = {driver, driver->ObjectInternalInteger, driver->Name, interval, driver->MaxRewindPoints, EngineCheckpointInterval()};
            driver->RewindPointInterval = g_checkpoints.interval;
            driver->MaxRewindPoints = std::max(driver->MaxRewindPoints, kMaximumCheckpoints);
            DebugLog::Print("replay checkpoint settings overridden: interval %.2f -> %.2f, max %d -> %d", interval, driver->RewindPointInterval, g_checkpoints.originalMaximum, driver->MaxRewindPoints);
        }

        float SelectedSpeed(const Context& context) {
            if (g_catchUp.active) return g_catchUp.resume.speed;
            if (!context.controller->m_bIsPaused && context.world->DemoPlayTimeDilation > 0.0f) return std::clamp(context.world->DemoPlayTimeDilation, kMinimumSpeed, kMaximumReportedSpeed);
            if (g_hasSelectedSpeed) return g_selectedSpeed;

            ReplayEngine::ArrayView<FDilationData> speeds;
            const int index = context.controller->m_TimeIndex;
            if (ReplayEngine::SnapshotArray(context.controller->m_TimeDilations, &speeds, 64) && index >= 0 && index < speeds.count) return std::clamp(speeds.data[index].fValue, kMinimumSpeed, kMaximumReportedSpeed);
            return context.world->DemoPlayTimeDilation > 0.0f ? std::clamp(context.world->DemoPlayTimeDilation, kMinimumSpeed, kMaximumReportedSpeed) : 1.0f;
        }

        PlaybackMode CurrentMode(const Context& context) {
            return {context.controller->m_bIsPaused != 0, SelectedSpeed(context)};
        }

        void ApplyMode(const Context& context, const PlaybackMode mode) {
            g_selectedSpeed = mode.speed;
            g_hasSelectedSpeed = true;
            if (context.controller->m_bIsPaused != mode.paused) context.controller->Pause();
            context.controller->Slomo(mode.paused ? 0.0f : mode.speed);
        }

        bool TimelineMatches(const int totalFrames) {
            return g_timeline && totalFrames >= 0 && g_timeline->frameSeconds.size() == static_cast<std::size_t>(totalFrames) + 1;
        }

        double SecondsAt(const int frame, const int totalFrames) {
            if (!TimelineMatches(totalFrames)) return static_cast<double>(frame) / kAssumedFramesPerSecond;
            return g_timeline->frameSeconds[static_cast<std::size_t>(std::clamp(frame, 0, totalFrames))];
        }

        int FrameAtSeconds(const double seconds, const int totalFrames) {
            const int lastPlayableFrame = std::max(0, totalFrames - 1);
            if (!TimelineMatches(totalFrames)) return std::clamp(static_cast<int>(std::lround(seconds * kAssumedFramesPerSecond)), 0, lastPlayableFrame);

            const std::vector<double>& times = g_timeline->frameSeconds;
            const auto found = std::lower_bound(times.begin(), times.end(), seconds);
            return std::min(lastPlayableFrame, static_cast<int>(found - times.begin()));
        }

        // A point on the timeline, 0 to 1: by time when the replay's timing
        // is known, else by frame.
        int FrameAtFraction(const float fraction, const int totalFrames) {
            if (TimelineMatches(totalFrames)) return FrameAtSeconds(static_cast<double>(fraction) * g_timeline->frameSeconds.back(), totalFrames);
            return std::clamp(static_cast<int>(std::lround(fraction * static_cast<float>(totalFrames))), 0, std::max(0, totalFrames - 1));
        }

        double SecondsBetween(const int fromFrame, const int toFrame) {
            if (g_timeline && fromFrame >= 0 && toFrame >= 0 && static_cast<std::size_t>(std::max(fromFrame, toFrame)) < g_timeline->frameSeconds.size()) return g_timeline->frameSeconds[static_cast<std::size_t>(toFrame)] - g_timeline->frameSeconds[static_cast<std::size_t>(fromFrame)];
            return static_cast<double>(toFrame - fromFrame) / kAssumedFramesPerSecond;
        }

        // The latest checkpoint at or before `frame`, else the first one; -1
        // when there is none.
        int CheckpointFor(const int frame) {
            if (g_rewindPointFrames.empty()) return -1;
            const auto after = std::upper_bound(g_rewindPointFrames.begin(), g_rewindPointFrames.end(), frame);
            return after == g_rewindPointFrames.begin() ? g_rewindPointFrames.front() : *std::prev(after);
        }

        // Paladins adds rewind points as playback advances.
        void RefreshRewindPoints(const Context& context, const ULONGLONG now, const int totalFrames) {
            if (!g_seekable) return;
            g_nextRewindPointQuery = now + kRewindPointQueryIntervalMs;

            static AWorldInfo_GetDemoRewindPoints_Params params{};
            UFunction* const function = UObject::FindObject<UFunction>("Function Engine.WorldInfo.GetDemoRewindPoints");
            if (!function) {
                g_rewindPointFrames.clear();
                return;
            }
            params.ReturnValue = false;
            context.world->ProcessEvent(function, &params);
            const auto& points = params.OutRewindPoints;
            if (!params.ReturnValue || points.Num() > kMaximumRewindPoints) {
                g_rewindPointFrames.clear();
                return;
            }

            std::vector<int> frames;
            frames.reserve(points.Num());
            const int lastPlayableFrame = std::max(0, totalFrames - 1);
            for (std::size_t index = 0; index < points.Num(); ++index) {
                const int frame = points[index];
                if (frame >= 0 && frame <= lastPlayableFrame) frames.push_back(frame);
            }
            std::sort(frames.begin(), frames.end());
            frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
            if (frames != g_rewindPointFrames) {
                DebugLog::Print("replay rewind checkpoints refreshed: count=%zu", frames.size());
                g_rewindPointFrames = std::move(frames);
            }
        }

        void ReadFrames(const Context& context, int& currentFrame, int& totalFrames) {
            currentFrame = 0;
            totalFrames = 0;
            context.world->GetDemoFrameInfo(&currentFrame, &totalFrames);
            RefreshRewindPoints(context, GetTickCount64(), totalFrames);
        }

        bool HasContext(const Context& context) {
            return context.world && context.controller;
        }

        // Derived state that a jump in time leaves stale.
        void PrepareForJump(const Context& context) {
            ReplayCooldowns::Clear();
            ReplayRoster::PrepareForSeek();
            ReplayCompat::ReceivedHealing::OnSeek();
            ReplayCompatibility::PrepareForSeek();
            ReplayCompat::SeekPresentation::BeforeSeek(context.world);
        }

        // Returns the restored context, which is empty when playback was lost.
        Context RestoreCheckpoint(const Context& context, const int frame) {
            context.controller->Rewind(0, frame);

            // Rewind destroys and respawns the demo world inside some actor's Tick
            // dispatch; tell the host to abandon that dispatch rather than resume
            // it on freed memory, and re-resolve everything below.
            ProductExtension::NotifyEngineObjectsInvalidated();
            const ReplayEngine::ObjectContext restored = ReplayEngine::ResolveObjectContext();
            ReplayCompat::SeekPresentation::AfterSeek(restored.world);
            auto* const controller = ReplayEngine::AsDemoController(restored.controller);
            if (!controller || !restored.world) {
                DebugLog::Print("replay checkpoint restore lost playback context: requested=%d", frame);
                return {};
            }

            int restoredFrame = 0;
            int totalFrames = 0;
            restored.world->GetDemoFrameInfo(&restoredFrame, &totalFrames);
            DebugLog::Print("replay checkpoint restore: requested=%d restored=%d", frame, restoredFrame);
            return {restored.world, controller};
        }

        void FinishJump(const Context& context, const PlaybackMode mode) {
            ApplyMode(context, mode);
            // The HUD counts a recorded gate countdown down on its own; the next
            // recorded update restarts it if it still applies.
            context.controller->ClientUpdateRoundSetupTimer(0.0f);
        }

        // The next world tick plays every record up to the written frame.
        void Step(std::int32_t* playedFrame) {
            *playedFrame = g_catchUp.targetFrame;
            g_catchUp.writtenFrame = g_catchUp.targetFrame;
        }

        void StartCatchUp(const Context& context, const int fromFrame, const int targetFrame, const PlaybackMode mode) {
            std::int32_t* const playedFrame = PlayedFrameField(LiveDemoDriver());
            // Without the filter every recorded sound and effect on the way would play at once.
            if (!playedFrame || !ReplayCompat::FastForward::Begin()) {
                DebugLog::Print("replay seek cannot play ahead: target=%d", targetFrame);
                FinishJump(context, mode);
                return;
            }

            ApplyMode(context, {true, mode.speed});
            g_catchUp = {};
            g_catchUp.active = true;
            g_catchUp.fromFrame = fromFrame;
            g_catchUp.targetFrame = targetFrame;
            g_catchUp.worldTime = context.world->RealTimeSeconds;
            g_catchUp.startedAt = Clock::now();
            g_catchUp.resume = mode;
            Step(playedFrame);
            DebugLog::Print("replay seek playing ahead: from=%d target=%d", fromFrame, targetFrame);
        }

        void CancelCatchUp() {
            g_catchUp = {};
            ReplayCompat::FastForward::Disarm();
        }

        void FinishCatchUp(const Context& context) {
            const PlaybackMode mode = g_catchUp.resume;
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_catchUp.startedAt).count();
            DebugLog::Print("replay seek reached frame %d from %d in %lld ms", g_catchUp.targetFrame, g_catchUp.fromFrame, static_cast<long long>(elapsed));
            g_catchUp = {};
            ReplayCompat::FastForward::Finish();
            FinishJump(context, mode);
        }

        // True when a checkpoint restore replaced the world.
        bool SeekToFrame(const Context& context, const int target, const int currentFrame) {
            const int checkpoint = CheckpointFor(target);
            const bool backward = target < currentFrame;
            if (backward && checkpoint < 0) return false;
            // Packets only play forward; a later checkpoint far ahead saves playing up to it.
            const bool restore = backward || (checkpoint > currentFrame && SecondsBetween(currentFrame, checkpoint) > kRestoreAheadSeconds);
            if (!restore && g_catchUp.active) {
                g_catchUp.targetFrame = target;
                return false;
            }
            if (!restore && target == currentFrame) return false;

            const PlaybackMode mode = g_catchUp.active ? g_catchUp.resume : CurrentMode(context);
            if (g_catchUp.active) CancelCatchUp();
            PrepareForJump(context);

            Context playing = context;
            int fromFrame = currentFrame;
            if (restore) {
                playing = RestoreCheckpoint(context, checkpoint);
                if (!HasContext(playing)) return true;
                fromFrame = checkpoint;
            }
            if (target > fromFrame) {
                StartCatchUp(playing, fromFrame, target, mode);
            } else {
                FinishJump(playing, mode);
            }
            return restore;
        }
    } // namespace

    void BeginPlayback(std::shared_ptr<const ReplayLibrary::Timeline> timeline, const bool seekable) {
        g_timeline = std::move(timeline);
        g_seekable = seekable;
        g_rewindPointFrames.clear();
        g_nextRewindPointQuery = 0;
    }

    void EndPlayback() {
        if (g_catchUp.active) CancelCatchUp();
        RestoreCheckpointSettings();
        g_timeline.reset();
        g_seekable = true;
        g_rewindPointFrames.clear();
        g_nextRewindPointQuery = 0;
        g_selectedSpeed = 1.0f;
        g_hasSelectedSpeed = false;
    }

    void Update(const bool localPlaybackActive) {
        if (localPlaybackActive) {
            OverrideCheckpointSettings();
        } else {
            RestoreCheckpointSettings();
        }
    }

    bool Seek(const Context& context, const float fraction) {
        if (!g_seekable || !HasContext(context)) return false;

        int currentFrame = 0;
        int totalFrames = 0;
        ReadFrames(context, currentFrame, totalFrames);
        if (totalFrames <= 0) return false;
        return SeekToFrame(context, FrameAtFraction(std::clamp(fraction, 0.0f, 1.0f), totalFrames), currentFrame);
    }

    bool SeekBy(const Context& context, const float seconds) {
        if (!g_seekable || !HasContext(context)) return false;

        int currentFrame = 0;
        int totalFrames = 0;
        ReadFrames(context, currentFrame, totalFrames);
        if (totalFrames <= 0) return false;
        // Presses during a jump add up.
        const int fromFrame = g_catchUp.active ? g_catchUp.targetFrame : currentFrame;
        return SeekToFrame(context, FrameAtSeconds(SecondsAt(fromFrame, totalFrames) + seconds, totalFrames), currentFrame);
    }

    void UpdateSeek() {
        if (!g_catchUp.active) return;

        const ReplayEngine::ObjectContext objects = ReplayEngine::ResolveObjectContext();
        const Context context{objects.world, ReplayEngine::AsDemoController(objects.controller)};
        std::int32_t* const playedFrame = PlayedFrameField(LiveDemoDriver());
        if (!HasContext(context) || !playedFrame) {
            DebugLog::Print("replay seek lost playback at frame %d", g_catchUp.writtenFrame);
            CancelCatchUp();
            return;
        }

        // One step per world tick: the driver plays the written frames before
        // actors tick, and the product tick runs inside actor ticks.
        if (context.world->RealTimeSeconds == g_catchUp.worldTime) return;
        g_catchUp.worldTime = context.world->RealTimeSeconds;

        if (*playedFrame < g_catchUp.writtenFrame) {
            // A checkpoint jump from the native replay HUD.
            const PlaybackMode mode = g_catchUp.resume;
            CancelCatchUp();
            ApplyMode(context, mode);
            return;
        }
        if (*playedFrame >= g_catchUp.targetFrame) {
            FinishCatchUp(context);
            return;
        }
        Step(playedFrame);
    }

    bool TogglePause(const Context& context) {
        if (!HasContext(context)) return false;
        if (g_catchUp.active) {
            g_catchUp.resume.paused = !g_catchUp.resume.paused;
            return true;
        }

        const bool wasPaused = context.controller->m_bIsPaused;
        const float speed = SelectedSpeed(context);
        if (!wasPaused) {
            g_selectedSpeed = speed;
            g_hasSelectedSpeed = true;
        }
        context.controller->Pause();
        if (wasPaused && !context.controller->m_bIsPaused) context.controller->Slomo(speed);
        return true;
    }

    bool SetPaused(const Context& context, const bool paused) {
        if (!HasContext(context)) return false;
        if (g_catchUp.active) {
            if (g_catchUp.resume.paused == paused) return false;
            g_catchUp.resume.paused = paused;
            return true;
        }
        if (context.controller->m_bIsPaused == paused) {
            if (paused && context.world->DemoPlayTimeDilation != 0.0f) {
                context.controller->Slomo(0.0f);
                return true;
            }
            return false;
        }
        return TogglePause(context);
    }

    bool SetSpeed(const Context& context, const float speed) {
        if (!HasContext(context)) return false;

        const float clamped = std::clamp(speed, kMinimumSpeed, kMaximumSpeed);
        g_selectedSpeed = clamped;
        g_hasSelectedSpeed = true;
        if (g_catchUp.active) {
            g_catchUp.resume.speed = clamped;
            return true;
        }

        const bool wasPaused = context.controller->m_bIsPaused;
        context.controller->Slomo(clamped);
        if (wasPaused) {
            if (!context.controller->m_bIsPaused) context.controller->Pause();
            context.controller->Slomo(0.0f);
        }
        return true;
    }

    void RememberSpeed(const Context& context) {
        if (!HasContext(context)) return;
        g_selectedSpeed = SelectedSpeed(context);
        g_hasSelectedSpeed = true;
    }

    void FillStatus(ReplayRuntime::Snapshot& snapshot, const Context& context, const ULONGLONG now) {
        snapshot.playbackSpeed = SelectedSpeed(context);
        snapshot.paused = g_catchUp.active ? g_catchUp.resume.paused : context.controller->m_bIsPaused;

        int currentFrame = 0;
        int totalFrames = 0;
        context.world->GetDemoFrameInfo(&currentFrame, &totalFrames);
        snapshot.playbackFrame = currentFrame;
        snapshot.playbackTotalFrames = totalFrames;
        if (now >= g_nextRewindPointQuery) RefreshRewindPoints(context, now, totalFrames);

        if (TimelineMatches(totalFrames)) {
            const int clampedFrame = std::clamp(currentFrame, 0, totalFrames);
            snapshot.playbackSeconds = static_cast<float>(g_timeline->frameSeconds[static_cast<std::size_t>(clampedFrame)]);
            snapshot.playbackDurationSeconds = static_cast<float>(g_timeline->frameSeconds.back());
            snapshot.playbackTimingAvailable = snapshot.playbackDurationSeconds > 0.0f;
            if (snapshot.playbackTimingAvailable) snapshot.playbackPercent = std::clamp(snapshot.playbackSeconds / snapshot.playbackDurationSeconds, 0.0f, 1.0f);
        } else if (totalFrames > 0) {
            snapshot.playbackPercent = std::clamp(static_cast<float>(currentFrame) / static_cast<float>(totalFrames), 0.0f, 1.0f);
        }

        snapshot.seeking = g_catchUp.active;
        if (!g_catchUp.active) return;
        snapshot.seekTargetFrame = g_catchUp.targetFrame;
        if (snapshot.playbackTimingAvailable) snapshot.seekTargetSeconds = static_cast<float>(g_timeline->frameSeconds[static_cast<std::size_t>(std::clamp(g_catchUp.targetFrame, 0, totalFrames))]);
        const int span = std::max(1, g_catchUp.targetFrame - g_catchUp.fromFrame);
        snapshot.seekProgress = std::clamp(static_cast<float>(currentFrame - g_catchUp.fromFrame) / static_cast<float>(span), 0.0f, 1.0f);
    }
} // namespace ReplayTransport
