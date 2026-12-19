#include "src/Replay/Support/SoundOutputMeter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include <windows.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayText.h"

namespace SoundOutputMeter {
    namespace {
        using Microsoft::WRL::ComPtr;

        constexpr auto kSampleInterval = std::chrono::milliseconds(50);
        constexpr ULONGLONG kScanIntervalMs = 2000;
        constexpr std::size_t kBucketCount = 20;
        constexpr ULONGLONG kBucketMs = kWindowMs / kBucketCount;
        // PKEY_Device_FriendlyName, defined here so no property-key library is linked.
        constexpr PROPERTYKEY kDeviceFriendlyName{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

        struct TrackedSession {
            std::wstring identifier;
            std::string device;
            bool defaultDevice = false;
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioMeterInformation> meter;
            ComPtr<ISimpleAudioVolume> volume;
            ComPtr<IAudioEndpointVolume> deviceVolume;
            std::array<float, kBucketCount> peaks{};
        };

        int Percent(const float scalar) {
            return static_cast<int>(std::lround(std::clamp(scalar, 0.0f, 1.0f) * 100.0f));
        }

        std::wstring TakeString(LPWSTR value) {
            std::wstring result = value ? value : L"";
            CoTaskMemFree(value);
            return result;
        }

        std::wstring DeviceId(IMMDevice* device) {
            LPWSTR id = nullptr;
            return SUCCEEDED(device->GetId(&id)) ? TakeString(id) : std::wstring{};
        }

        std::string DeviceName(IMMDevice* device) {
            ComPtr<IPropertyStore> properties;
            if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) return "Unknown device";
            PROPVARIANT name;
            PropVariantInit(&name);
            std::string result = "Unknown device";
            if (SUCCEEDED(properties->GetValue(kDeviceFriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal) result = ReplayText::WideToUtf8(name.pwszVal);
            PropVariantClear(&name);
            return result;
        }

        // Sessions of this process on every active output device. A session
        // seen before keeps its level history.
        std::vector<TrackedSession> Scan(IMMDeviceEnumerator* enumerator, std::vector<TrackedSession> previous) {
            std::wstring defaultId;
            ComPtr<IMMDevice> defaultDevice;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDevice))) defaultId = DeviceId(defaultDevice.Get());

            std::vector<TrackedSession> tracked;
            ComPtr<IMMDeviceCollection> devices;
            UINT deviceCount = 0;
            if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) || FAILED(devices->GetCount(&deviceCount))) return tracked;

            const DWORD process = GetCurrentProcessId();
            for (UINT deviceIndex = 0; deviceIndex < deviceCount; ++deviceIndex) {
                ComPtr<IMMDevice> device;
                ComPtr<IAudioSessionManager2> manager;
                ComPtr<IAudioSessionEnumerator> sessions;
                int sessionCount = 0;
                if (FAILED(devices->Item(deviceIndex, &device)) || FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) || FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&sessionCount))) continue;

                ComPtr<IAudioEndpointVolume> deviceVolume;
                device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &deviceVolume);
                const std::wstring id = DeviceId(device.Get());
                const std::string name = DeviceName(device.Get());
                for (int sessionIndex = 0; sessionIndex < sessionCount; ++sessionIndex) {
                    TrackedSession session;
                    ComPtr<IAudioSessionControl2> details;
                    DWORD owner = 0;
                    LPWSTR identifier = nullptr;
                    if (FAILED(sessions->GetSession(sessionIndex, &session.control)) || FAILED(session.control.As(&details)) || FAILED(details->GetProcessId(&owner)) || owner != process) continue;
                    if (FAILED(session.control.As(&session.meter)) || FAILED(session.control.As(&session.volume))) continue;
                    if (SUCCEEDED(details->GetSessionInstanceIdentifier(&identifier))) session.identifier = TakeString(identifier);
                    session.device = name;
                    session.defaultDevice = !id.empty() && id == defaultId;
                    session.deviceVolume = deviceVolume;
                    const auto old = std::find_if(previous.begin(), previous.end(), [&](const TrackedSession& candidate) { return !session.identifier.empty() && candidate.identifier == session.identifier; });
                    if (old != previous.end()) session.peaks = old->peaks;
                    tracked.push_back(std::move(session));
                }
            }
            return tracked;
        }

        Session Describe(const TrackedSession& tracked) {
            Session session;
            session.device = tracked.device;
            session.defaultDevice = tracked.defaultDevice;
            float level = 0.0f;
            BOOL muted = FALSE;
            if (tracked.deviceVolume && SUCCEEDED(tracked.deviceVolume->GetMasterVolumeLevelScalar(&level))) session.deviceVolume = Percent(level);
            if (tracked.deviceVolume && SUCCEEDED(tracked.deviceVolume->GetMute(&muted))) session.deviceMuted = muted != FALSE;
            if (SUCCEEDED(tracked.volume->GetMasterVolume(&level))) session.volume = Percent(level);
            if (SUCCEEDED(tracked.volume->GetMute(&muted))) session.muted = muted != FALSE;
            AudioSessionState state = AudioSessionStateInactive;
            session.active = SUCCEEDED(tracked.control->GetState(&state)) && state == AudioSessionStateActive;
            session.peak = *std::max_element(tracked.peaks.begin(), tracked.peaks.end());
            return session;
        }

        class Meter {
        public:
            Meter() = default;
            Meter(const Meter&) = delete;
            Meter& operator=(const Meter&) = delete;

            ~Meter() {
                Stop();
                if (worker_.joinable()) worker_.join();
            }

            void Start() {
                std::unique_lock lock(mutex_);
                if (running_) return;
                // A worker told to stop is still finishing its last scan.
                if (worker_.joinable()) {
                    lock.unlock();
                    worker_.join();
                    lock.lock();
                }
                stop_ = false;
                latest_ = {};
                try {
                    worker_ = std::thread([this] { Run(); });
                    running_ = true;
                } catch (const std::system_error& error) {
                    DebugLog::Print("replay sound meter worker creation failed: %s", error.what());
                    latest_.problem = "Windows sound levels cannot be read.";
                }
            }

            void Stop() {
                {
                    std::scoped_lock lock(mutex_);
                    stop_ = true;
                    running_ = false;
                }
                wake_.notify_all();
            }

            Reading Latest() {
                std::scoped_lock lock(mutex_);
                return latest_;
            }

        private:
            void Publish(Reading reading) {
                std::scoped_lock lock(mutex_);
                if (!stop_) latest_ = std::move(reading);
            }

            bool WaitForStop(const std::chrono::milliseconds interval) {
                std::unique_lock lock(mutex_);
                return wake_.wait_for(lock, interval, [this] { return stop_; });
            }

            void Sample(IMMDeviceEnumerator* enumerator) {
                std::vector<TrackedSession> tracked;
                ULONGLONG nextScan = 0;
                ULONGLONG nextBucket = GetTickCount64() + kBucketMs;
                std::size_t bucket = 0;
                bool ready = false;
                do {
                    const ULONGLONG now = GetTickCount64();
                    if (now >= nextScan) {
                        tracked = Scan(enumerator, std::move(tracked));
                        nextScan = now + kScanIntervalMs;
                        ready = true;
                    }
                    if (now >= nextBucket) {
                        bucket = (bucket + 1) % kBucketCount;
                        for (TrackedSession& session : tracked)
                            session.peaks[bucket] = 0.0f;
                        nextBucket = now + kBucketMs;
                    }

                    Reading reading;
                    reading.ready = ready;
                    for (TrackedSession& session : tracked) {
                        float peak = 0.0f;
                        if (SUCCEEDED(session.meter->GetPeakValue(&peak))) session.peaks[bucket] = (std::max)(session.peaks[bucket], peak);
                        reading.sessions.push_back(Describe(session));
                    }
                    Publish(std::move(reading));
                } while (!WaitForStop(kSampleInterval));
            }

            void Run() {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                const bool initialized = SUCCEEDED(result);
                ComPtr<IMMDeviceEnumerator> enumerator;
                if (initialized) result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
                if (FAILED(result)) {
                    DebugLog::Print("replay sound meter unavailable: hr=0x%08lx", static_cast<unsigned long>(result));
                    Reading reading;
                    reading.ready = true;
                    reading.problem = "Windows sound levels cannot be read.";
                    Publish(std::move(reading));
                } else {
                    Sample(enumerator.Get());
                }
                enumerator.Reset();
                if (initialized) CoUninitialize();
            }

            std::mutex mutex_;
            std::condition_variable wake_;
            std::thread worker_;
            bool running_ = false;
            bool stop_ = false;
            Reading latest_;
        };

        // Constructed on first use, so it is destroyed before the globals it reads.
        Meter& GetMeter() {
            static Meter meter;
            return meter;
        }
    } // namespace

    void Start() {
        GetMeter().Start();
    }

    void Stop() {
        GetMeter().Stop();
    }

    Reading Latest() {
        return GetMeter().Latest();
    }
} // namespace SoundOutputMeter
