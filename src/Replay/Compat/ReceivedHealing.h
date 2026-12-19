#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace SDK {
    class ATgDemoRecSpectator;
    class UUIWorldOverlay;
} // namespace SDK

namespace ReplayCompat::ReceivedHealing {
    // Playback owns the healing-number writer: native calls are dropped and
    // Present replays the replicated healing events of the viewed champion.
    const HookGroup& Group();

    void Present(SDK::ATgDemoRecSpectator* controller, SDK::UUIWorldOverlay* overlay);
    void Reset();
    void OnSeek();
} // namespace ReplayCompat::ReceivedHealing
