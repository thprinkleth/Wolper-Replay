#pragma once

#include "src/Replay/Compat/AudioModel.h"

namespace ReplayCompat::ControllerRpcs {
    // Server RPCs on the recording player's controller that the recorder mirrors
    // into the demo and playback dispatches on the demo spectator instead.
    bool IsReplayed(const void* function);

    // The parameters to write into the demo, or nullptr to drop the call.
    const void* PrepareRecordedParams(const void* function, const void* params, Audio::ControllerPlaybackParams* storage);

    // The parameters to dispatch on the demo spectator, or nullptr to drop the call.
    const void* PreparePlaybackParams(const void* function, const void* params, SDK::APlayerController* spectator, Audio::ControllerPlaybackParams* storage);
} // namespace ReplayCompat::ControllerRpcs
