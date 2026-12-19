#include "src/Replay/Runtime/ReplayCatalog.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>

#include <windows.h>

#include "src/Platform/DebugLog.h"

namespace ReplayCatalog {
    namespace {
        struct Job {
            std::uint64_t generation = 0;
            bool keepFiles = false;
        };

        struct CachedDetails {
            std::uint64_t sizeBytes = 0;
            std::uint64_t lastWriteTimeTicks = 0;
            int durationSeconds = -1;
            std::shared_ptr<const ReplayLibrary::Timeline> timeline;
        };

        std::mutex g_mutex;
        std::shared_ptr<const Catalog> g_current = std::make_shared<const Catalog>();
        std::atomic_uint64_t g_generation{0};

        bool IsCurrent(const Job& job) {
            return g_generation.load(std::memory_order_acquire) == job.generation;
        }

        // Replaces the visible catalog unless a newer refresh superseded the job.
        bool Publish(const Job& job, Catalog catalog) {
            auto next = std::make_shared<const Catalog>(std::move(catalog));
            std::scoped_lock lock(g_mutex);
            if (!IsCurrent(job)) return false;
            g_current = std::move(next);
            return true;
        }

        bool HasCachedDetails(const CachedDetails& cached, const ReplayLibrary::ReplayFile& file) {
            return cached.sizeBytes == file.sizeBytes && cached.lastWriteTimeTicks == file.lastWriteTimeTicks;
        }

        class Loader {
        public:
            Loader() = default;
            Loader(const Loader&) = delete;
            Loader& operator=(const Loader&) = delete;

            ~Loader() {
                {
                    std::scoped_lock lock(mutex_);
                    stopping_ = true;
                }
                workAvailable_.notify_one();
                if (worker_.joinable()) worker_.join();
            }

            bool Request(const std::uint64_t generation, const bool keepFiles) {
                std::scoped_lock lock(mutex_);
                if (stopping_) return false;
                requestedGeneration_ = generation;
                requestedKeepFiles_ = keepFiles;
                if (!worker_.joinable()) {
                    try {
                        worker_ = std::thread([this] { Run(); });
                    } catch (const std::system_error& error) {
                        DebugLog::Print("replay catalog worker creation failed: %s", error.what());
                        return false;
                    }
                }
                workAvailable_.notify_one();
                return true;
            }

        private:
            bool ShouldContinue(const Job& job) const {
                std::scoped_lock lock(mutex_);
                return !stopping_ && IsCurrent(job);
            }

            // Parses the uncached files on up to three threads, publishing each
            // result. False when the job was superseded or a parser failed.
            bool ParseDetails(const Job& job, Catalog& working, const std::vector<std::size_t>& uncached) {
                std::mutex workingMutex;
                std::atomic_size_t next{0};
                std::atomic_bool failed{false};
                const auto parse = [&] {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    for (;;) {
                        const std::size_t position = next.fetch_add(1, std::memory_order_relaxed);
                        if (position >= uncached.size() || failed.load(std::memory_order_acquire) || !ShouldContinue(job)) return;
                        const std::size_t index = uncached[position];
                        ReplayLibrary::ReplayFile file;
                        {
                            std::scoped_lock lock(workingMutex);
                            file = working.files[index];
                        }
                        try {
                            ReplayLibrary::LoadDetails(file);
                        } catch (...) {
                            failed.store(true, std::memory_order_release);
                            return;
                        }
                        std::scoped_lock lock(workingMutex);
                        working.files[index] = std::move(file);
                        if (!job.keepFiles) Publish(job, working);
                    }
                };

                const unsigned hardwareThreads = std::thread::hardware_concurrency();
                const unsigned available = (std::max)(1u, (std::min)(3u, hardwareThreads > 1 ? hardwareThreads - 1 : 1u));
                const std::size_t parserCount = (std::min)(uncached.size(), static_cast<std::size_t>(available));
                std::vector<std::thread> parsers;
                for (std::size_t parser = 1; parser < parserCount; ++parser) {
                    try {
                        parsers.emplace_back(parse);
                    } catch (const std::system_error& error) {
                        DebugLog::Print("replay catalog parser creation failed: %s", error.what());
                        break;
                    }
                }
                parse();
                for (std::thread& parser : parsers)
                    parser.join();
                return ShouldContinue(job) && !failed.load(std::memory_order_acquire);
            }

            void Load(const Job& job) {
                const ULONGLONG startedAt = GetTickCount64();
                Catalog working;
                working.loading = true;
                working.files = ReplayLibrary::ReadCatalog(working.directory);

                if (job.keepFiles) {
                    Catalog shown = *Current();
                    shown.directory = working.directory;
                    shown.loading = true;
                    if (!Publish(job, std::move(shown))) return;
                } else if (!Publish(job, working)) {
                    return;
                }

                std::vector<std::size_t> uncached;
                for (std::size_t index = 0; index < working.files.size(); ++index) {
                    ReplayLibrary::ReplayFile& file = working.files[index];
                    const auto cached = detailCache_.find(file.fileName);
                    if (cached != detailCache_.end() && HasCachedDetails(cached->second, file)) {
                        file.durationSeconds = cached->second.durationSeconds;
                        file.timeline = cached->second.timeline;
                    } else {
                        uncached.push_back(index);
                    }
                }
                if (!job.keepFiles && !Publish(job, working)) return;

                if (!ParseDetails(job, working, uncached)) {
                    if (!ShouldContinue(job)) return;
                    DebugLog::Print("replay catalog parser failed while loading generation=%llu", static_cast<unsigned long long>(job.generation));
                    working.loading = false;
                    Publish(job, std::move(working));
                    return;
                }

                for (const std::size_t index : uncached) {
                    const ReplayLibrary::ReplayFile& file = working.files[index];
                    detailCache_[file.fileName] = {file.sizeBytes, file.lastWriteTimeTicks, file.durationSeconds, file.timeline};
                }
                std::erase_if(detailCache_, [&](const auto& cached) { return std::none_of(working.files.begin(), working.files.end(), [&](const ReplayLibrary::ReplayFile& file) { return file.fileName == cached.first; }); });
                DebugLog::Print("replay catalog loaded: files=%zu parsed=%zu elapsedMs=%llu", working.files.size(), uncached.size(), static_cast<unsigned long long>(GetTickCount64() - startedAt));

                working.loading = false;
                Publish(job, std::move(working));
            }

            void Run() {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                for (;;) {
                    Job job;
                    {
                        std::unique_lock lock(mutex_);
                        workAvailable_.wait(lock, [this] { return stopping_ || requestedGeneration_ != handledGeneration_; });
                        if (stopping_) break;
                        handledGeneration_ = requestedGeneration_;
                        job = {handledGeneration_, requestedKeepFiles_};
                    }

                    try {
                        Load(job);
                    } catch (...) {
                        DebugLog::Print("replay catalog worker failed while loading generation=%llu", static_cast<unsigned long long>(job.generation));
                        Catalog failed = *Current();
                        failed.loading = false;
                        Publish(job, std::move(failed));
                    }
                }
            }

            mutable std::mutex mutex_;
            std::condition_variable workAvailable_;
            std::thread worker_;
            std::uint64_t requestedGeneration_ = 0;
            std::uint64_t handledGeneration_ = 0;
            bool requestedKeepFiles_ = false;
            bool stopping_ = false;
            std::unordered_map<std::string, CachedDetails> detailCache_;
        };

        // Constructed on first use, so it is destroyed before the globals above.
        Loader& GetLoader() {
            static Loader loader;
            return loader;
        }
    } // namespace

    void Refresh(const bool keepFiles) {
        const std::uint64_t generation = g_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
        bool keep = false;
        {
            std::scoped_lock lock(g_mutex);
            Catalog next;
            next.directory = g_current->directory;
            keep = keepFiles && !g_current->files.empty();
            if (keep) next.files = g_current->files;
            next.loading = true;
            g_current = std::make_shared<const Catalog>(std::move(next));
        }
        if (GetLoader().Request(generation, keep)) return;

        std::scoped_lock lock(g_mutex);
        if (g_generation.load(std::memory_order_acquire) != generation) return;
        Catalog failed = *g_current;
        failed.loading = false;
        g_current = std::make_shared<const Catalog>(std::move(failed));
    }

    std::shared_ptr<const Catalog> Current() {
        std::scoped_lock lock(g_mutex);
        return g_current;
    }

    std::shared_ptr<const ReplayLibrary::Timeline> TimelineFor(const std::string_view fileName) {
        const std::shared_ptr<const Catalog> catalog = Current();
        const auto file = std::find_if(catalog->files.begin(), catalog->files.end(), [&](const ReplayLibrary::ReplayFile& candidate) { return candidate.fileName.size() == fileName.size() && _strnicmp(candidate.fileName.c_str(), fileName.data(), fileName.size()) == 0; });
        return file == catalog->files.end() ? nullptr : file->timeline;
    }
} // namespace ReplayCatalog
