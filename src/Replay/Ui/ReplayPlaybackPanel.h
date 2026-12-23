#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayPlaybackPanel {
    // The Replay tab while a replay is open.
    void RenderPage(const ReplayRuntime::Snapshot& snapshot);

    void RenderQuickControls(const ReplayRuntime::Snapshot& snapshot);
} // namespace ReplayPlaybackPanel
