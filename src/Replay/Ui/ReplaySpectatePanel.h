#pragma once

#include <cstddef>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Replay/ReplayRuntime.h"

namespace ReplaySpectatePanel {
    // The player's own streaming: connecting a publisher key, and what the
    // stream is doing.
    void RenderPublishing(const ReplayRuntime::Snapshot& snapshot);

    // Reads the public live matches for this frame. Returns how many there
    // are, or -1 while that is unknown.
    int RefreshLiveMatches();
    // The server the live matches come from, or empty while one is chosen.
    std::string WatchServerLabel();
    void ChangeWatchServer();
    // The live matches `search` finds, each of which a click opens. While no
    // server is chosen it asks for one.
    void RenderLiveMatches(const ReplayRuntime::Snapshot& snapshot, char* search, std::size_t searchSize, const ImVec2& size);
} // namespace ReplaySpectatePanel
