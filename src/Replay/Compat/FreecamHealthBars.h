#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace SDK {
    class ATgDemoRecSpectator;
    class UUIWorldOverlay;
} // namespace SDK

namespace ReplayCompat::FreecamHealthBars {
    // Native freecam marks every player friendly; colour overhead bars and
    // names by task force instead.
    const HookGroup& Group();

    bool NeedsSync(SDK::ATgDemoRecSpectator* controller);
    void Sync(SDK::ATgDemoRecSpectator* controller, SDK::UUIWorldOverlay* scene);
    void Reset();
} // namespace ReplayCompat::FreecamHealthBars
