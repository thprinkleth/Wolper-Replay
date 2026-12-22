#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayPlaybackPanel {
    // The page while a replay is open.
    void RenderPage(const ReplayRuntime::Snapshot& snapshot);

    // The player menu over the game.
    void RenderQuickControls(const ReplayRuntime::Snapshot& snapshot);
} // namespace ReplayPlaybackPanel
