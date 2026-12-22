#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayStatusPanel {
    // What is recording or playing, at the top of the screen over the game.
    void RenderOverlay(const ReplayRuntime::OverlaySnapshot& snapshot);
} // namespace ReplayStatusPanel
