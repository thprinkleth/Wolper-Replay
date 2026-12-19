#include "ReplayState.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "ext/json.hpp"
#include "src/Replay/Streaming/ReplayConnection.h"
#include "src/Replay/Runtime/ReplayFavorites.h"
#include "src/Settings/Settings.h"

namespace ReplayProduct {
    State state;
}

namespace {
    using Json = nlohmann::json;
    using ReplayProduct::state;

    namespace Keys {
        constexpr const char* kFeatures = "features";
        constexpr const char* kKeybinds = "keybinds";
        constexpr const char* kReplay = "replay";

        constexpr const char* kAutoRecord = "replayAutoRecord";
        constexpr const char* kShowStatus = "showReplayStatus";
        constexpr const char* kPauseOnJoin = "replayPauseOnJoin";
        constexpr const char* kKeepAttached = "replayKeepAttached";
        constexpr const char* kHideNametags = "replayHideNametags";
        constexpr const char* kFavoritesOnly = "replayFavoritesOnly";
        constexpr const char* kPlannedName = "replayPlannedName";
        constexpr const char* kStreamDelay = "replayStreamDelay";
        constexpr const char* kRecordRate = "replayRecordRate";
        constexpr const char* kFavorites = "favorites";
        constexpr const char* kWatchServer = "relayWatchServer";
        constexpr const char* kShareServer = "relayShareServer";
        constexpr const char* kShareKey = "relayShareKey";
        constexpr const char* kShareConnected = "relayShareConnected";
        constexpr const char* kRecordBind = "replayRecord";
        constexpr const char* kQuickControlsBind = "replayQuickControls";
        constexpr const char* kClipBind = "replayClip";
        constexpr const char* kRecentClipBind = "replayRecentClip";
    } // namespace Keys

    std::mutex g_plannedNameMutex;
    std::string g_plannedName;

    template<typename T>
    void ReadValue(const Json& object, const char* key, T& value) {
        try {
            if (object.contains(key)) value = object.at(key).get<T>();
        } catch (...) {
        }
    }

    void ReadFlag(const Json& object, const char* key, std::atomic_bool& value) {
        bool plain = value.load(std::memory_order_acquire);
        ReadValue(object, key, plain);
        value.store(plain, std::memory_order_release);
    }

    const Json* Section(const Json& root, const char* name) {
        if (!root.contains(name) || !root.at(name).is_object()) return nullptr;
        return &root.at(name);
    }

    void NormalizeKeybinds() {
        if (!InputBinding::IsValidCode(state.recordKey)) state.recordKey = InputBinding::Unbound;
        if (!InputBinding::IsValidCode(state.quickControlsKey)) state.quickControlsKey = InputBinding::Unbound;
        if (!InputBinding::IsValidCode(state.clipKey)) state.clipKey = InputBinding::Unbound;
        if (!InputBinding::IsValidCode(state.recentClipKey)) state.recentClipKey = InputBinding::Unbound;
    }

    void Reset() {
        state.autoRecord.store(false, std::memory_order_release);
        state.pauseOnJoin.store(false, std::memory_order_release);
        state.keepAttached.store(true, std::memory_order_release);
        state.hideNametags.store(false, std::memory_order_release);
        state.recordRate.store(ReplayProduct::kDefaultRecordRate, std::memory_order_release);
        state.showStatus = false;
        state.favoritesOnly = false;
        state.streamDelaySeconds = ReplayStreamValidation::DefaultDelaySeconds;
        state.recordKey = InputBinding::Unbound;
        state.quickControlsKey = VK_SPACE;
        state.clipKey = InputBinding::Unbound;
        state.recentClipKey = InputBinding::Unbound;
        state.quickControlsVisible.store(false, std::memory_order_release);
        ReplayProduct::SetPlannedRecordingName({});
        ReplayFavorites::Replace({});
        ReplayConnection::Restore({}, {}, false);
        ReplayConnection::RestoreWatchServer({});
    }

    void Load(const Json& root) {
        if (const Json* features = Section(root, Keys::kFeatures)) {
            ReadFlag(*features, Keys::kAutoRecord, state.autoRecord);
            ReadFlag(*features, Keys::kPauseOnJoin, state.pauseOnJoin);
            ReadFlag(*features, Keys::kKeepAttached, state.keepAttached);
            ReadFlag(*features, Keys::kHideNametags, state.hideNametags);
            ReadValue(*features, Keys::kShowStatus, state.showStatus);
            ReadValue(*features, Keys::kFavoritesOnly, state.favoritesOnly);
            ReadValue(*features, Keys::kStreamDelay, state.streamDelaySeconds);
            state.streamDelaySeconds = std::clamp(state.streamDelaySeconds, ReplayStreamValidation::MinDelaySeconds, ReplayStreamValidation::MaxDelaySeconds);
            int recordRate = ReplayProduct::kDefaultRecordRate;
            ReadValue(*features, Keys::kRecordRate, recordRate);
            state.recordRate.store(std::ranges::find(ReplayProduct::kRecordRates, recordRate) != std::end(ReplayProduct::kRecordRates) ? recordRate : ReplayProduct::kDefaultRecordRate, std::memory_order_release);

            std::string plannedName;
            ReadValue(*features, Keys::kPlannedName, plannedName);
            ReplayProduct::SetPlannedRecordingName(plannedName);
        }

        if (const Json* replay = Section(root, Keys::kReplay)) {
            std::string server;
            std::string sealedKey;
            bool connected = false;
            ReadValue(*replay, Keys::kShareServer, server);
            ReadValue(*replay, Keys::kShareKey, sealedKey);
            ReadValue(*replay, Keys::kShareConnected, connected);
            ReplayConnection::Restore(server, sealedKey, connected);

            std::string watchServer;
            ReadValue(*replay, Keys::kWatchServer, watchServer);
            ReplayConnection::RestoreWatchServer(watchServer);

            std::vector<std::string> favorites;
            ReadValue(*replay, Keys::kFavorites, favorites);
            ReplayFavorites::Replace(std::move(favorites));
        }

        if (const Json* binds = Section(root, Keys::kKeybinds)) {
            ReadValue(*binds, Keys::kRecordBind, state.recordKey);
            ReadValue(*binds, Keys::kQuickControlsBind, state.quickControlsKey);
            ReadValue(*binds, Keys::kClipBind, state.clipKey);
            ReadValue(*binds, Keys::kRecentClipBind, state.recentClipKey);
        }
        NormalizeKeybinds();
    }

    void Save(Json& root, Json& features, Json& binds) {
        features[Keys::kAutoRecord] = state.autoRecord.load(std::memory_order_acquire);
        features[Keys::kShowStatus] = state.showStatus;
        features[Keys::kPauseOnJoin] = state.pauseOnJoin.load(std::memory_order_acquire);
        features[Keys::kKeepAttached] = state.keepAttached.load(std::memory_order_acquire);
        features[Keys::kHideNametags] = state.hideNametags.load(std::memory_order_acquire);
        features[Keys::kRecordRate] = state.recordRate.load(std::memory_order_acquire);
        features[Keys::kFavoritesOnly] = state.favoritesOnly;
        features[Keys::kStreamDelay] = state.streamDelaySeconds;
        features[Keys::kPlannedName] = ReplayProduct::PlannedRecordingName();

        Json& replay = root[Keys::kReplay] = Json{{Keys::kFavorites, ReplayFavorites::Names()}};
        const std::string watchServer = ReplayConnection::WatchServer();
        if (!watchServer.empty()) replay[Keys::kWatchServer] = watchServer;
        const std::string server = ReplayConnection::Server();
        if (!server.empty()) replay[Keys::kShareServer] = server;
        const std::string sealedKey = ReplayConnection::SealedKey();
        if (!sealedKey.empty()) replay[Keys::kShareKey] = sealedKey;
        replay[Keys::kShareConnected] = ReplayConnection::Connected();

        binds[Keys::kRecordBind] = state.recordKey;
        binds[Keys::kQuickControlsBind] = state.quickControlsKey;
        binds[Keys::kClipBind] = state.clipKey;
        binds[Keys::kRecentClipBind] = state.recentClipKey;
    }
} // namespace

namespace ReplayProduct {
    std::string PlannedRecordingName() {
        std::scoped_lock lock(g_plannedNameMutex);
        return g_plannedName;
    }

    void SetPlannedRecordingName(const std::string_view name) {
        const std::string value(name.substr(0, kRecordingNameLimit - 1));
        std::memcpy(state.plannedRecordingName, value.c_str(), value.size() + 1);
        std::scoped_lock lock(g_plannedNameMutex);
        g_plannedName = value;
    }

    void RegisterSettings() {
        Settings::RegisterProduct({Reset, Load, Save});
    }
} // namespace ReplayProduct
