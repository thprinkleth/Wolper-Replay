#include "src/Replay/Runtime/ReplayClips.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayCatalog.h"
#include "src/Replay/Runtime/ReplayClipFile.h"
#include "src/Replay/Runtime/ReplayLibrary.h"

namespace ReplayClips {
    namespace {
        // About a second of recording.
        constexpr int kMinimumFrames = 30;
        constexpr ULONGLONG kResultVisibleMs = 6000;

        struct Job {
            std::wstring sourcePath;
            std::wstring outputPath;
            std::string outputFileName;
            int startFrame = 0;
            int endFrame = 0;
        };

        // One save at a time; the interface offers no second one meanwhile.
        class Saver {
        public:
            Saver() = default;
            Saver(const Saver&) = delete;
            Saver& operator=(const Saver&) = delete;

            ~Saver() {
                if (worker_.joinable()) worker_.join();
            }

            void Start(Job job) {
                std::scoped_lock lock(mutex_);
                if (saving_) return;
                if (worker_.joinable()) worker_.join();
                saving_ = true;
                savedFileName_.clear();
                error_.clear();
                try {
                    worker_ = std::thread([this, job = std::move(job)] { Run(job); });
                } catch (const std::system_error& error) {
                    DebugLog::Print("replay clip worker creation failed: %s", error.what());
                    saving_ = false;
                    error_ = "The clip could not be saved.";
                    resultAt_ = GetTickCount64();
                }
            }

            void Report(std::string error) {
                std::scoped_lock lock(mutex_);
                savedFileName_.clear();
                error_ = std::move(error);
                resultAt_ = GetTickCount64();
            }

            bool Saving() {
                std::scoped_lock lock(mutex_);
                return saving_;
            }

            // True once per finished save.
            bool ConsumeFinished() {
                std::scoped_lock lock(mutex_);
                return std::exchange(finished_, false);
            }

            void Fill(Status& status) {
                std::scoped_lock lock(mutex_);
                status.saving = saving_;
                if (GetTickCount64() - resultAt_ >= kResultVisibleMs) return;
                status.savedFileName = savedFileName_;
                status.savedSeconds = savedSeconds_;
                status.error = error_;
            }

        private:
            void Run(const Job& job) {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                const ULONGLONG startedAt = GetTickCount64();
                const ReplayClipFile::Result result = ReplayClipFile::Write(job.sourcePath, job.outputPath, job.startFrame, job.endFrame);
                DebugLog::Print("replay clip %s: frames=%d-%d error=%s elapsedMs=%llu", job.outputFileName.c_str(), job.startFrame, job.endFrame, result.error.c_str(), static_cast<unsigned long long>(GetTickCount64() - startedAt));

                std::scoped_lock lock(mutex_);
                saving_ = false;
                finished_ = true;
                resultAt_ = GetTickCount64();
                if (result.written) {
                    savedFileName_ = job.outputFileName;
                    savedSeconds_ = static_cast<float>(result.seconds);
                } else {
                    error_ = result.error;
                }
            }

            std::mutex mutex_;
            std::thread worker_;
            bool saving_ = false;
            bool finished_ = false;
            std::string savedFileName_;
            float savedSeconds_ = 0.0f;
            std::string error_;
            ULONGLONG resultAt_ = 0;
        };

        // Constructed on first use, so it is destroyed before the globals it reads.
        Saver& GetSaver() {
            static Saver saver;
            return saver;
        }

        struct OpenMark {
            bool open = false;
            std::string sourceFileName;
            int frame = 0;
            float seconds = 0.0f;
        };

        OpenMark g_mark;

        float SecondsAt(const std::string& fileName, const int frame) {
            const std::shared_ptr<const ReplayLibrary::Timeline> timeline = ReplayCatalog::TimelineFor(fileName);
            if (!timeline || timeline->frameSeconds.empty()) return 0.0f;
            const std::size_t index = (std::min)(static_cast<std::size_t>((std::max)(frame, 0)), timeline->frameSeconds.size() - 1);
            return static_cast<float>(timeline->frameSeconds[index]);
        }

        void Save(const std::string& sourceFileName, const int startFrame, const int endFrame) {
            Job job;
            job.sourcePath = ReplayLibrary::PathFor(sourceFileName);
            job.outputFileName = ReplayLibrary::MakeClipFileName(sourceFileName, static_cast<int>(SecondsAt(sourceFileName, startFrame)), static_cast<int>(SecondsAt(sourceFileName, endFrame)));
            job.outputPath = ReplayLibrary::PathFor(job.outputFileName);
            job.startFrame = startFrame;
            job.endFrame = endFrame;
            if (job.sourcePath.empty() || job.outputPath.empty()) {
                GetSaver().Report("The clip could not be saved.");
                return;
            }
            GetSaver().Start(std::move(job));
        }
    } // namespace

    void Mark(const std::string& sourceFileName, const int frame) {
        if (!g_mark.open || g_mark.sourceFileName != sourceFileName) {
            g_mark = {true, sourceFileName, frame, SecondsAt(sourceFileName, frame)};
            return;
        }

        // The interface offers no second save while one is running.
        if (!CanEnd(frame) || GetSaver().Saving()) return;

        const int startFrame = g_mark.frame;
        g_mark = {};
        Save(sourceFileName, startFrame, frame);
    }

    void SaveRecent(const std::string& sourceFileName, const int frame) {
        if (!CanSaveRecent(frame) || GetSaver().Saving()) return;

        const std::shared_ptr<const ReplayLibrary::Timeline> timeline = ReplayCatalog::TimelineFor(sourceFileName);
        if (!timeline || static_cast<std::size_t>(frame) >= timeline->frameSeconds.size()) {
            GetSaver().Report("The replay's length is not known yet.");
            return;
        }
        // Frame 0 is the connection setup; the clip starts at frame 1 at the earliest.
        const auto end = timeline->frameSeconds.begin() + frame;
        const auto start = std::lower_bound(timeline->frameSeconds.begin() + 1, end, *end - kRecentClipSeconds);
        const int startFrame = (std::min)(static_cast<int>(start - timeline->frameSeconds.begin()), frame - kMinimumFrames);
        Save(sourceFileName, startFrame, frame);
    }

    bool CanSaveRecent(const int frame) {
        return frame - 1 >= kMinimumFrames;
    }

    bool CanEnd(const int frame) {
        return g_mark.open && frame - g_mark.frame >= kMinimumFrames;
    }

    void Cancel() {
        g_mark = {};
    }

    void Update() {
        if (GetSaver().ConsumeFinished()) ReplayCatalog::Refresh(true);
    }

    Status GetStatus() {
        Status status;
        status.marking = g_mark.open;
        status.startFrame = g_mark.frame;
        status.startSeconds = g_mark.seconds;
        GetSaver().Fill(status);
        return status;
    }
} // namespace ReplayClips
