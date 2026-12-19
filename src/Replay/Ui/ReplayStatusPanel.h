#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayStatusPanel {
    void RenderCard(const ReplayRuntime::Snapshot& snapshot);

    void RenderOverlay(const ReplayRuntime::OverlaySnapshot& snapshot);
} // namespace ReplayStatusPanel
