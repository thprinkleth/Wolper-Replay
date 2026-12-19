#include "src/Replay/Streaming/ReplayPublisher.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#include <windows.h>
#include <objbase.h>

#include "ext/json.hpp"
#include "src/Replay/Streaming/ReplayRelay.h"
#include "src/Replay/Streaming/ReplayStreamEncoder.h"

namespace ReplayPublisher {
    namespace {
        using Bytes = ReplayStreamEncoder::Bytes;

        constexpr int kProtocol = ReplayStreamValidation::Protocol;
        constexpr std::size_t kPasswordLimit = 128;
        constexpr ULONGLONG kPublishDeadlineMs = 35ull * 60 * 1000 + 15000;
        constexpr ULONGLONG kStopGraceMs = 15000;
        constexpr ULONGLONG kRetryWindowMs = 30000;
        constexpr ULONGLONG kPollIntervalMs = 50;
        constexpr ULONGLONG kRetryDelayMs = 250;
        constexpr ULONGLONG kPasswordRetryDelayMs = 1000;

        void Scrub(std::string& secret) {
            if (!secret.empty()) SecureZeroMemory(secret.data(), secret.size());
        }

        struct Job {
            std::wstring path;
            std::string name;
            std::string password;
            std::string passwordStatus;
            int delaySeconds = 0;
            ReplayRelay::Config relay;
            std::atomic<ULONGLONG> stopAt{0};
            HMODULE module = nullptr;
            std::optional<std::string> pendingPassword;
            std::uint64_t passwordRevision = 0;
            bool acceptingPasswordChanges = true;

            ~Job() {
                Scrub(password);
                if (pendingPassword) Scrub(*pendingPassword);
            }
        };

        std::mutex g_mutex;
        std::shared_ptr<Job> g_job;
        std::string g_status;
        bool g_keyRejected = false;

        void SetStatus(const std::string& value) {
            std::scoped_lock lock(g_mutex);
            g_status = value;
        }

        Bytes Json(const nlohmann::json& value) {
            const std::string text = value.dump();
            return {text.begin(), text.end()};
        }

        std::string NewSessionId() {
            GUID guid{};
            if (FAILED(CoCreateGuid(&guid))) throw std::runtime_error("Cannot create an upload session.");
            constexpr char hex[] = "0123456789abcdef";
            std::string session;
            for (unsigned i = 0; i < sizeof(guid); ++i) {
                const auto byte = reinterpret_cast<const unsigned char*>(&guid)[i];
                session += hex[byte >> 4];
                session += hex[byte & 15];
            }
            return session;
        }

        // Read-ahead over the recording so each poll issues few reads. The
        // buffer is dropped per poll because the writer rewrites the header
        // in place when recording ends.
        struct File {
            HANDLE value = INVALID_HANDLE_VALUE;
            Bytes buffer;
            std::uint64_t bufferOffset = 0;

            ~File() {
                if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
            }

            void BeginPoll() {
                buffer.clear();
            }

            Bytes Read(const std::uint64_t offset, const std::size_t length, const std::uint64_t fileSize) {
                if (length == 0 || offset >= fileSize) return {};
                const auto count = static_cast<std::size_t>((std::min)(static_cast<std::uint64_t>(length), fileSize - offset));
                const bool cached = offset >= bufferOffset && offset - bufferOffset <= buffer.size() && count <= buffer.size() - static_cast<std::size_t>(offset - bufferOffset);
                if (!cached) {
                    constexpr std::size_t readAheadBytes = 64 * 1024;
                    const auto readSize = offset == 0 ? count : (std::max)(count, readAheadBytes);
                    buffer.resize(static_cast<std::size_t>((std::min)(static_cast<std::uint64_t>(readSize), fileSize - offset)));
                    LARGE_INTEGER position{};
                    position.QuadPart = static_cast<LONGLONG>(offset);
                    DWORD received = 0;
                    if (!SetFilePointerEx(value, position, nullptr, FILE_BEGIN) || !ReadFile(value, buffer.data(), static_cast<DWORD>(buffer.size()), &received, nullptr)) {
                        buffer.clear();
                        throw std::runtime_error("Cannot read the recording file.");
                    }
                    buffer.resize(received);
                    bufferOffset = offset;
                }
                const auto begin = static_cast<std::size_t>(offset - bufferOffset);
                const auto available = (std::min)(count, buffer.size() - begin);
                return Bytes(buffer.begin() + begin, buffer.begin() + begin + available);
            }
        };

        // A transient failure; the same request is retried for up to 30 seconds.
        struct Retry : std::runtime_error {
            using std::runtime_error::runtime_error;
        };
        // The relay refused the publisher key, so retrying cannot help.
        struct Rejected : std::runtime_error {
            using std::runtime_error::runtime_error;
        };

        class Publication {
        public:
            explicit Publication(std::shared_ptr<Job> job) : job_(std::move(job)), encoder_(ReplayStreamValidation::ChunkHalfSeconds(job_->delaySeconds) * 0.5) {}

            void Run() {
                const ULONGLONG deadline = GetTickCount64() + kPublishDeadlineMs;
                try {
                    create_ = Json({{"protocol", kProtocol}, {"password", job_->password}, {"session", NewSessionId()}, {"name", job_->name}, {"build", {10897, 1532151}}, {"chunkFrames", ReplayStreamValidation::ChunkFrames(job_->delaySeconds)}, {"delayFrames", job_->delaySeconds * ReplayStreamValidation::TickRate}});
                    Scrub(job_->password);
                    job_->password.clear();
                    for (;;) {
                        const ULONGLONG now = GetTickCount64();
                        const ULONGLONG stop = job_->stopAt.load();
                        if (now >= deadline || (stop && now - stop > kStopGraceMs)) throw std::runtime_error("Publishing stopped before the recording was finalized.");
                        try {
                            if (route_.empty()) CreateSession();
                            ApplyPendingPassword();
                            UploadNewChunks();
                            failingSince_ = 0;
                            if (PublishStatus()) break;
                            Sleep(kPollIntervalMs);
                        } catch (const Retry& e) {
                            if (!failingSince_) failingSince_ = GetTickCount64();
                            if (GetTickCount64() - failingSince_ > kRetryWindowMs) throw std::runtime_error(e.what());
                            SetStatus(std::string(e.what()) + " Retrying...");
                            Sleep(kRetryDelayMs);
                        }
                    }
                } catch (const Rejected& e) {
                    Fail(e.what(), true);
                } catch (const std::exception& e) {
                    Fail(e.what(), false);
                } catch (...) {
                    SetStatus("Publishing failed unexpectedly.");
                }
            }

        private:
            ReplayRelay::Response Send(const wchar_t* method, const std::string& path, const Bytes& body, const std::string& uploadKey = {}) {
                ReplayRelay::Response response;
                try {
                    response = ReplayRelay::Request(job_->relay, method, path, body, 65536, {}, uploadKey);
                } catch (const ReplayRelay::ProtocolError&) {
                    throw;
                } catch (const std::exception& e) {
                    throw Retry(e.what());
                }
                if (response.status >= 500 || response.status == 429) throw Retry("Relay busy; retrying upload.");
                if (response.status == 401 || response.status == 403) throw Rejected("Relay rejected publishing access. Use the publisher key on the recorder.");
                if (response.status != 200 && response.status != 201) throw std::runtime_error("Relay rejected replay upload (HTTP " + std::to_string(response.status) + ").");
                return response;
            }

            nlohmann::json ParseReply(const ReplayRelay::Response& response) {
                ReplayRelay::CheckJsonDepth(response.body);
                return nlohmann::json::parse(response.body);
            }

            void CreateSession() {
                const nlohmann::json reply = ParseReply(Send(L"POST", "/v1/streams", create_));
                if (reply.at("protocol") != kProtocol) throw std::runtime_error("The relay must be updated to protocol " + std::to_string(kProtocol) + ".");
                if (!reply.at("id").is_number_integer()) throw std::runtime_error("Invalid upload stream identifier.");
                const auto id = reply.at("id").get<std::int64_t>();
                const auto upload = reply.at("upload").get<std::string>();
                if (id < 1 || id > 2000000000 || upload.size() != 64 || upload.find_first_not_of("0123456789abcdef") != std::string::npos) throw std::runtime_error("Invalid upload session from relay.");
                streamId_ = static_cast<int>(id);
                route_ = "/v1/streams/" + std::to_string(id);
                uploadKey_ = upload;
                SecureZeroMemory(create_.data(), create_.size());
                create_.clear();
            }

            // A queued password change is sent once per second until it is
            // accepted or has failed transiently for 30 seconds.
            void ApplyPendingPassword() {
                std::optional<std::string> password;
                std::uint64_t revision = 0;
                {
                    std::scoped_lock lock(g_mutex);
                    password = job_->pendingPassword;
                    revision = job_->passwordRevision;
                }
                if (revision != passwordRevision_) {
                    passwordRevision_ = revision;
                    passwordRetrySince_ = 0;
                    nextPasswordAttempt_ = 0;
                }
                if (!password || GetTickCount64() < nextPasswordAttempt_) return;

                std::string result;
                bool done = true;
                try {
                    const nlohmann::json reply = ParseReply(Send(L"PATCH", route_ + "/password", Json({{"password", *password}}), uploadKey_));
                    if (reply.at("protocol") != kProtocol || reply.at("id").get<std::int64_t>() != streamId_ || reply.at("passwordRequired").get<bool>() != !password->empty()) throw std::runtime_error("Invalid password update response.");
                    result = password->empty() ? "Stream password removed." : "Stream password updated.";
                } catch (const Retry& e) {
                    if (!passwordRetrySince_) passwordRetrySince_ = GetTickCount64();
                    done = GetTickCount64() - passwordRetrySince_ > kRetryWindowMs;
                    nextPasswordAttempt_ = GetTickCount64() + kPasswordRetryDelayMs;
                    result = done ? std::string("Password change failed: ") + e.what() : "Updating stream password...";
                } catch (const std::exception& e) {
                    result = std::string("Password change failed: ") + e.what();
                }
                Scrub(*password);

                std::scoped_lock lock(g_mutex);
                if (revision != job_->passwordRevision) return;
                if (done) {
                    if (job_->pendingPassword) Scrub(*job_->pendingPassword);
                    job_->pendingPassword.reset();
                    passwordRetrySince_ = 0;
                    nextPasswordAttempt_ = 0;
                }
                job_->passwordStatus = result;
                g_status = result;
            }

            void UploadNewChunks() {
                if (file_.value == INVALID_HANDLE_VALUE) {
                    file_.value = CreateFileW(job_->path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file_.value == INVALID_HANDLE_VALUE) throw Retry("Waiting for the recording file to become readable.");
                }
                LARGE_INTEGER size{};
                if (!GetFileSizeEx(file_.value, &size)) throw std::runtime_error("Cannot inspect the recording file.");
                file_.BeginPoll();
                const auto read = [&](const std::uint64_t offset, const std::size_t length) { return file_.Read(offset, length, size.QuadPart); };
                const auto upload = [&](const int index, const Bytes& body) { Send(L"PUT", route_ + "/" + std::to_string(index), body, uploadKey_); };
                encoder_.Poll(size.QuadPart, read, upload);
            }

            // Returns true once the final chunk and any queued password change are through.
            bool PublishStatus() {
                std::scoped_lock lock(g_mutex);
                const bool finished = encoder_.finished && !job_->pendingPassword;
                job_->acceptingPasswordChanges = !finished;
                if (finished) {
                    g_status = "Recording fully published.";
                } else {
                    g_status = job_->passwordStatus.empty() ? "Publishing live: " + std::to_string(encoder_.chunks) + " chunks uploaded." : job_->passwordStatus;
                }
                return finished;
            }

            void Fail(const char* reason, const bool rejected) {
                {
                    std::scoped_lock lock(g_mutex);
                    g_status = std::string("Publishing failed: ") + reason;
                    g_keyRejected = rejected;
                }
                if (route_.empty()) return;
                try {
                    Send(L"POST", route_ + "/abort", {}, uploadKey_);
                } catch (...) {
                }
            }

            std::shared_ptr<Job> job_;
            Bytes create_;
            std::string route_;
            std::string uploadKey_;
            int streamId_ = 0;
            File file_;
            ReplayStreamEncoder::Encoder encoder_;
            ULONGLONG failingSince_ = 0;
            ULONGLONG passwordRetrySince_ = 0;
            ULONGLONG nextPasswordAttempt_ = 0;
            std::uint64_t passwordRevision_ = 0;
        };

        void CALLBACK Run(PTP_CALLBACK_INSTANCE instance, void* pointer) {
            const std::shared_ptr<Job> current = *static_cast<std::shared_ptr<Job>*>(pointer);
            delete static_cast<std::shared_ptr<Job>*>(pointer);
            FreeLibraryWhenCallbackReturns(instance, current->module);
            Publication(current).Run();
            std::scoped_lock lock(g_mutex);
            if (g_job == current) g_job.reset();
        }
    } // namespace

    void Begin(const std::wstring& path, const std::string& name, const std::string& password, const int delaySeconds) {
        std::scoped_lock lock(g_mutex);
        if (g_job) {
            g_status = "Previous publication is still finishing; this recording is local only.";
            return;
        }
        if (password.size() > kPasswordLimit) {
            g_status = "The stream password must be at most 128 bytes.";
            return;
        }
        if (delaySeconds < ReplayStreamValidation::MinDelaySeconds || delaySeconds > ReplayStreamValidation::MaxDelaySeconds) {
            g_status = "The stream delay must be between " + std::to_string(ReplayStreamValidation::MinDelaySeconds) + " and " + std::to_string(ReplayStreamValidation::MaxDelaySeconds) + " seconds.";
            return;
        }
        const ReplayRelay::Config config = ReplayRelay::GetConfig(ReplayRelay::Role::Share);
        if (config.token.empty()) {
            g_status = "Connect a publisher key under Live streaming first.";
            return;
        }
        auto current = std::make_shared<Job>();
        current->path = path;
        current->name = name;
        current->password = password;
        current->delaySeconds = delaySeconds;
        current->relay = config;
        // The worker holds a module reference until it returns.
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Run), &current->module)) {
            g_status = "Cannot start the publisher.";
            return;
        }
        auto* context = new std::shared_ptr<Job>(current);
        g_job = current;
        g_status = "Connecting to the replay relay...";
        g_keyRejected = false;
        if (!TrySubmitThreadpoolCallback(Run, context, nullptr)) {
            FreeLibrary(current->module);
            delete context;
            g_job.reset();
            g_status = "Cannot start the publisher worker.";
        }
    }

    void ChangePassword(const std::string& password) {
        std::scoped_lock lock(g_mutex);
        if (!g_job || !g_job->acceptingPasswordChanges || g_job->stopAt.load()) {
            g_status = "There is no active publication to update.";
            return;
        }
        if (password.size() > kPasswordLimit) {
            g_status = "Password change failed: the password must be at most 128 bytes.";
            return;
        }
        if (g_job->pendingPassword) Scrub(*g_job->pendingPassword);
        g_job->pendingPassword = password;
        ++g_job->passwordRevision;
        g_job->passwordStatus = g_status = "Updating stream password...";
    }

    void Stop() {
        std::scoped_lock lock(g_mutex);
        if (!g_job) return;
        ULONGLONG zero = 0;
        g_job->stopAt.compare_exchange_strong(zero, GetTickCount64());
    }

    bool Active() {
        std::scoped_lock lock(g_mutex);
        return g_job != nullptr;
    }

    int DelaySeconds() {
        std::scoped_lock lock(g_mutex);
        return g_job ? g_job->delaySeconds : 0;
    }

    std::string Status() {
        std::scoped_lock lock(g_mutex);
        return g_status;
    }

    bool KeyRejected() {
        std::scoped_lock lock(g_mutex);
        return g_keyRejected;
    }

    void Reset() {
        std::scoped_lock lock(g_mutex);
        if (g_job) return;
        g_status.clear();
        g_keyRejected = false;
    }
} // namespace ReplayPublisher
