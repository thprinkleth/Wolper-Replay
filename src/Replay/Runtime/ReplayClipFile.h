#pragma once

#include <string>

// Cuts a frame range out of a finished .demo into a standalone demo. Pure file
// code: no UObjects, safe on a worker thread.
//
// A demo stream cannot simply start mid-match: the actors that exist at the cut
// were opened, and got their state, in earlier packets. A clip therefore starts
// with a preamble in frame 0 that replays the control channel and the whole
// history of every channel still open at the cut, with closed channels dropped
// and reliable sequences renumbered. Frame 1 is empty, so the player finishes
// the preamble before the first clip frame (FastForward), and the clip's own
// records follow from frame 2, byte for byte apart from packet ids and
// reliable sequences.
namespace ReplayClipFile {
    struct Result {
        bool written = false;
        std::string error;
        int frames = 0;
        double seconds = 0.0;
    };

    // `startFrame` and `endFrame` are the source's frame numbers, inclusive.
    // The clip is written next to `outputPath` and renamed into place.
    Result Write(const std::wstring& sourcePath, const std::wstring& outputPath, int startFrame, int endFrame);

    // True when the file begins with the clip marker, so its frame 0 is a
    // rebuilt preamble.
    bool IsClip(const std::wstring& path);
} // namespace ReplayClipFile
