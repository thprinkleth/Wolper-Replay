#pragma once

#include "SDK.hpp"

namespace ReplayCompat::Audio {
    struct ControllerPlaybackParams {
        SDK::APlayerController_WwiseClientHearSound_Params wwise{};
        SDK::APlayerController_ClientHearSound_Params soundCue{};
    };

    struct LocalPlaybackRpc {
        enum class Kind {
            None,
            Wwise,
            SoundCue,
        };

        Kind kind = Kind::None;
        SDK::UFunction* function = nullptr;
        ControllerPlaybackParams params{};
    };

    void RefreshRecordingFunctions();

    bool IsSafeControllerPlaybackRpc(const void* function);

    // Keeps the sound's source actor and stores an actor-positioned sound's location.
    const void* PrepareControllerRecordingParams(const void* function, const void* params, ControllerPlaybackParams* storage);

    // Posts each sound on a live demo actor heard by the listener: the recorded
    // source, or the pawn standing at the recorded location.
    const void* PrepareControllerPlaybackParams(const void* function, const void* params, SDK::APlayerController* listener, ControllerPlaybackParams* storage);

    bool BuildLocalPlaybackRpc(void* object, const void* function, const void* params, LocalPlaybackRpc* out);
} // namespace ReplayCompat::Audio
