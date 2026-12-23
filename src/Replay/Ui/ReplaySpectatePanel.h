#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplaySpectatePanel {
    // Optional publisher key connection and publishing status.
    void RenderConnection(const ReplayRuntime::Snapshot& snapshot);
    // Current public live-match count; -1 while unavailable.
    int LiveMatchCount();
    // Live matches whose name contains `search`, with Watch buttons. Fills the
    // remaining height.
    void RenderLiveMatches(const ReplayRuntime::Snapshot& snapshot, const char* search);
} // namespace ReplaySpectatePanel
