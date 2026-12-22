#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayRecorderPanel {
    // Recording a match: what it is doing, the next recording's name, the
    // buttons that start and stop it, and how matches are recorded.
    void RenderRecording(const ReplayRuntime::Snapshot& snapshot);
    // How a replay is watched.
    void RenderWatching();

    // Asks for a new password for the running stream, under the item just
    // drawn.
    void OpenPasswordPrompt();
    // The prompt a stream starts with, or its password changes in, while open.
    void RenderPasswordPrompt(const ReplayRuntime::Snapshot& snapshot);
} // namespace ReplayRecorderPanel
