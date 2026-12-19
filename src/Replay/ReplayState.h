#pragma once

#include <atomic>
#include <string>
#include <string_view>

#include <windows.h>

#include "src/Input/InputBinding.h"
#include "src/Replay/Streaming/ReplayStreamValidation.h"

namespace ReplayProduct {
    inline constexpr int kRecordingNameLimit = 65;
    // A rate no frame can outpace: the game records on every frame it runs,
    // since it records once 1 / rate seconds have passed since the last one.
    inline constexpr int kRecordEveryFrame = 1'000'000;
    // Frames a second a recording may hold; live streams always record at
    // the stream protocol's rate.
    inline constexpr int kRecordRates[] = {30, 60, 120, kRecordEveryFrame};
    inline constexpr int kDefaultRecordRate = 60;

    // The user's settings. Fields the game thread reads are atomic; the rest
    // belong to the interface thread.
    struct State {
        std::atomic_bool autoRecord{false};
        std::atomic_bool pauseOnJoin{false};
        std::atomic_bool keepAttached{true};
        std::atomic_bool hideNametags{false};
        std::atomic_int recordRate{kDefaultRecordRate};

        bool showStatus = false;
        bool favoritesOnly = false;

        // ImGui edit buffer; the game thread reads PlannedRecordingName().
        char plannedRecordingName[kRecordingNameLimit]{};
        // The last delay chosen when starting a stream.
        int streamDelaySeconds = ReplayStreamValidation::DefaultDelaySeconds;

        int recordKey = InputBinding::Unbound;
        int quickControlsKey = VK_SPACE;
        int clipKey = InputBinding::Unbound;
        int recentClipKey = InputBinding::Unbound;

        std::atomic_bool quickControlsVisible{false};
    };

    extern State state;

    std::string PlannedRecordingName();
    // Updates the edit buffer and the copy the game thread reads.
    void SetPlannedRecordingName(std::string_view name);

    void RegisterSettings();
} // namespace ReplayProduct
