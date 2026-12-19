#include "src/Replay/Runtime/ReplaySoundCheck.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>

#include "src/Replay/Compat/WwiseStats.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Support/SoundOutputMeter.h"
#include "src/Runtime/BuildConfig.h"

namespace ReplaySoundCheck {
    namespace {
        using ReplayRuntime::SoundVerdict;
        namespace WwiseStats = ReplayCompat::WwiseStats;

        constexpr ULONGLONG kUpdateIntervalMs = 1000;
        // A mix with nothing in it is exactly zero; this is far below audible.
        constexpr float kAudiblePeak = 0.0001f;
        constexpr std::uint32_t kPoolFullPercent = 95;

        struct GameVolumes {
            bool read = false;
            float master = 0.0f;
            float effects = 0.0f;
            float music = 0.0f;
            float voice = 0.0f;
            bool masterMuted = false;
            bool effectsMuted = false;
            bool musicMuted = false;
            bool voiceMuted = false;
        };

        struct Measurements {
            bool poolRead = false;
            WwiseStats::PoolUsage pool;
            bool emittersRead = false;
            WwiseStats::Emitters emitters;
            GameVolumes volumes;
            SoundOutputMeter::Reading output;
        };

        bool g_running = false;
        ULONGLONG g_nextUpdate = 0;
        // Silence counts once a whole meter window passed without a pause.
        ULONGLONG g_playingSince = 0;
        SoundVerdict g_verdict = SoundVerdict::Checking;
        std::string g_report;

        GameVolumes ReadVolumes(ATgDemoRecSpectator* spectator) {
            GameVolumes volumes;
            if (!spectator) return volumes;
            UTgClientSettings* const settings = spectator->STATIC_GetClientSettings();
            if (!ReplayEngine::IsLiveInstance(settings, UTgClientSettings::StaticClass())) return volumes;
            volumes.read = true;
            volumes.master = settings->MasterVolume;
            volumes.effects = settings->SFXVolume;
            volumes.music = settings->MusicVolume;
            volumes.voice = settings->VoiceVolume;
            volumes.masterMuted = settings->MasterMute;
            volumes.effectsMuted = settings->SFXMute;
            volumes.musicMuted = settings->MusicMute;
            volumes.voiceMuted = settings->VoiceMute;
            return volumes;
        }

        bool IsPoolFull(const Measurements& measured) {
            return measured.poolRead && measured.pool.reserved && measured.pool.used >= measured.pool.reserved / 100 * kPoolFullPercent;
        }

        bool IsAudible(const SoundOutputMeter::Session& session) {
            return !session.muted && session.volume > 0 && !session.deviceMuted && session.deviceVolume > 0;
        }

        float LoudestPeak(const SoundOutputMeter::Reading& output) {
            float peak = 0.0f;
            for (const SoundOutputMeter::Session& session : output.sessions)
                peak = (std::max)(peak, session.peak);
            return peak;
        }

        SoundVerdict Judge(const Measurements& measured, const bool held, const ULONGLONG now) {
            if (IsPoolFull(measured)) return SoundVerdict::PoolFull;
            if (measured.volumes.read && (measured.volumes.masterMuted || measured.volumes.master <= 0.0f)) return SoundVerdict::GameMuted;
            if (!measured.output.problem.empty()) return SoundVerdict::Unavailable;
            if (!measured.output.ready) return SoundVerdict::Checking;
            if (measured.output.sessions.empty()) return SoundVerdict::NoOutput;
            if (std::none_of(measured.output.sessions.begin(), measured.output.sessions.end(), IsAudible)) return SoundVerdict::WindowsMuted;
            if (held) return g_verdict == SoundVerdict::Playing || g_verdict == SoundVerdict::Silent ? g_verdict : SoundVerdict::Checking;
            if (LoudestPeak(measured.output) > kAudiblePeak) return SoundVerdict::Playing;
            return now - g_playingSince >= SoundOutputMeter::kWindowMs ? SoundVerdict::Silent : SoundVerdict::Checking;
        }

        void AppendLine(std::string& text, const char* format, ...) {
            char line[512];
            va_list arguments;
            va_start(arguments, format);
            std::vsnprintf(line, sizeof(line), format, arguments);
            va_end(arguments);
            text += line;
            text += '\n';
        }

        int Percent(const float scalar) {
            return static_cast<int>(scalar * 100.0f + 0.5f);
        }

        std::string MutedList(const GameVolumes& volumes) {
            std::string muted;
            const auto add = [&](const bool on, const char* name) {
                if (!on) return;
                if (!muted.empty()) muted += ", ";
                muted += name;
            };
            add(volumes.masterMuted, "master");
            add(volumes.effectsMuted, "effects");
            add(volumes.musicMuted, "music");
            add(volumes.voiceMuted, "voice");
            return muted.empty() ? "none" : muted;
        }

        std::string BuildReport(const Playback& playback, const Measurements& measured, const SoundVerdict verdict) {
            std::string report;
            SYSTEMTIME time;
            GetLocalTime(&time);
            AppendLine(report, "Wolper Replay %s sound check, %04u-%02u-%02u %02u:%02u:%02u", BuildConfig::ProductVersion, time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
            AppendLine(report, "Watching: %s \"%s\"%s", playback.streaming ? "stream" : "replay", ReplayLibrary::DisplayName(playback.name).c_str(), playback.held ? " (paused, buffering or seeking)" : "");
            AppendLine(report, "Result: %s", Describe(verdict));

            const GameVolumes& volumes = measured.volumes;
            if (volumes.read) {
                AppendLine(report, "Game sound settings: master %d%%, effects %d%%, music %d%%, voice %d%%; muted: %s", Percent(volumes.master), Percent(volumes.effects), Percent(volumes.music), Percent(volumes.voice), MutedList(volumes).c_str());
            } else {
                AppendLine(report, "Game sound settings: unavailable");
            }

            if (measured.poolRead && measured.pool.reserved) {
                constexpr double kMegabyte = 1024.0 * 1024.0;
                AppendLine(report, "Sound engine memory: %.1f of %.1f MB used (%u%%)", measured.pool.used / kMegabyte, measured.pool.reserved / kMegabyte, static_cast<unsigned>(static_cast<std::uint64_t>(measured.pool.used) * 100 / measured.pool.reserved));
            } else {
                AppendLine(report, "Sound engine memory: unavailable");
            }

            if (measured.emittersRead) {
                AppendLine(report, "Sound emitters: %d in the game, %d known to the sound engine, %d playing", measured.emitters.engine, measured.emitters.known, measured.emitters.active);
            } else {
                AppendLine(report, "Sound emitters: unavailable");
            }

            const SoundOutputMeter::Reading& output = measured.output;
            if (!output.problem.empty()) {
                AppendLine(report, "Windows output: %s", output.problem.c_str());
            } else if (output.sessions.empty()) {
                AppendLine(report, output.ready ? "Windows output: none from the game" : "Windows output: not read yet");
            } else {
                AppendLine(report, "Windows output, loudest of the last %u s:", SoundOutputMeter::kWindowMs / 1000);
                for (const SoundOutputMeter::Session& session : output.sessions) {
                    AppendLine(report, "- %s%s: device %d%%%s, game %d%%%s, level %.1f%%, %s", session.device.c_str(), session.defaultDevice ? " (default)" : "", session.deviceVolume, session.deviceMuted ? " muted" : "", session.volume, session.muted ? " muted" : "", session.peak * 100.0f, session.active ? "active" : "idle");
                }
            }
            return report;
        }
    } // namespace

    void Update(const Playback& playback, const ULONGLONG now) {
        if (!g_running) {
            SoundOutputMeter::Start();
            g_running = true;
            g_playingSince = now;
        }
        if (playback.held) g_playingSince = now;
        if (now < g_nextUpdate) return;
        g_nextUpdate = now + kUpdateIntervalMs;

        Measurements measured;
        measured.poolRead = WwiseStats::DefaultPool(measured.pool);
        measured.emittersRead = WwiseStats::CountEmitters(measured.emitters);
        measured.volumes = ReadVolumes(playback.spectator);
        measured.output = SoundOutputMeter::Latest();
        g_verdict = Judge(measured, playback.held, now);
        g_report = BuildReport(playback, measured, g_verdict);
    }

    void Stop() {
        if (g_running) SoundOutputMeter::Stop();
        g_running = false;
        g_nextUpdate = 0;
        g_playingSince = 0;
        g_verdict = SoundVerdict::Checking;
        g_report.clear();
    }

    SoundVerdict Verdict() {
        return g_verdict;
    }

    const std::string& Report() {
        return g_report;
    }

    const char* Describe(const SoundVerdict verdict) {
        switch (verdict) {
            case SoundVerdict::Unavailable:
                return "Sound can't be checked";
            case SoundVerdict::Playing:
                return "Sound is playing";
            case SoundVerdict::Silent:
                return "No sound from the game";
            case SoundVerdict::PoolFull:
                return "Sound memory is full";
            case SoundVerdict::GameMuted:
                return "Muted in the game's settings";
            case SoundVerdict::WindowsMuted:
                return "Muted in Windows";
            case SoundVerdict::NoOutput:
                return "Windows gets no sound from the game";
            case SoundVerdict::Checking:
            default:
                return "Checking sound";
        }
    }
} // namespace ReplaySoundCheck
