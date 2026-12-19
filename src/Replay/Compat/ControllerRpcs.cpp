#include "src/Replay/Compat/ControllerRpcs.h"

#include "SDK.hpp"
#include "src/Replay/Compat/GameBuildLayout.h"

namespace ReplayCompat::ControllerRpcs {
    namespace {
        // The server counts down every round setup only through this RPC; the
        // spectator HUD shows the gate countdown from it unchanged.
        bool IsRoundSetupTimer(const void* function) {
            if (!function || !SDK::FName::GNames) return false;
            static const int roundSetupTimer = SDK::FName("ClientUpdateRoundSetupTimer").Index;
            const auto* const typedFunction = static_cast<const SDK::UFunction*>(function);
            return (typedFunction->FunctionFlags & kFunctionNet) != 0 && typedFunction->Name.Index == roundSetupTimer;
        }
    } // namespace

    bool IsReplayed(const void* function) {
        return Audio::IsSafeControllerPlaybackRpc(function) || IsRoundSetupTimer(function);
    }

    const void* PrepareRecordedParams(const void* function, const void* params, Audio::ControllerPlaybackParams* storage) {
        if (params && IsRoundSetupTimer(function)) return params;
        return Audio::PrepareControllerRecordingParams(function, params, storage);
    }

    const void* PreparePlaybackParams(const void* function, const void* params, SDK::APlayerController* spectator, Audio::ControllerPlaybackParams* storage) {
        if (params && IsRoundSetupTimer(function)) return params;
        return Audio::PrepareControllerPlaybackParams(function, params, spectator, storage);
    }
} // namespace ReplayCompat::ControllerRpcs
