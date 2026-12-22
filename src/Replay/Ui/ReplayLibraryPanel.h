#pragma once

#include "src/Replay/ReplayRuntime.h"

namespace ReplayLibraryPanel {
    // The player's recordings, or the matches others stream, with what finds
    // one on the line above. Fills the width it is drawn in and `height`; the
    // search is at most `searchWidth` wide. True when a replay was opened.
    bool Render(const ReplayRuntime::Snapshot& snapshot, float searchWidth, float height);
} // namespace ReplayLibraryPanel
