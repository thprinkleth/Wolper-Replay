#pragma once

#include "SDK.hpp"

namespace ReplayObjectiveAlerts {
    // Shows the point-capture banner, which the server sends only to each
    // player's controller, when the replicated objective state shows a capture.
    void Update(ATgDemoRecSpectator* demoController, AWorldInfo* world);
} // namespace ReplayObjectiveAlerts
