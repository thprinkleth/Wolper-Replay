#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayRecorderPanel {
    void RenderSettings();
    void RenderNextRecording(const ReplayRuntime::Snapshot& snapshot);
} // namespace ReplayRecorderPanel
