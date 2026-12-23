#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayLibraryPanel {
    bool Render(const ReplayRuntime::Snapshot& snapshot, float listHeight = 260.0f);
}
