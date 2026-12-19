#pragma once

#include <string>

// Clip marks for the replay being watched and the worker that cuts the clip
// out of its file (ReplayClipFile). Marks are set on the game thread; the
// worker only reads and writes files.
namespace ReplayClips {
    struct Status {
        bool marking = false;
        int startFrame = 0;
        float startSeconds = 0.0f;
        bool saving = false;
        // The last save's file name or error, for a few seconds after it finished.
        std::string savedFileName;
        float savedSeconds = 0.0f;
        std::string error;
    };

    // Starts a clip at `frame`, or ends the open one there and saves the
    // frames between both marks next to the source. Ending needs CanEnd.
    void Mark(const std::string& sourceFileName, int frame);
    // True when the open clip may end at `frame`: at least a second after its
    // start. Before the start, only Cancel applies.
    bool CanEnd(int frame);
    // Saves the seconds of replay before `frame`, independent of any open
    // mark. Near the start of the replay the clip is shorter.
    inline constexpr int kRecentClipSeconds = 30;
    void SaveRecent(const std::string& sourceFileName, int frame);
    bool CanSaveRecent(int frame);
    // Drops an open mark. A save in progress still finishes.
    void Cancel();
    // Game thread: refreshes the replay list once a save finished.
    void Update();

    Status GetStatus();
} // namespace ReplayClips
