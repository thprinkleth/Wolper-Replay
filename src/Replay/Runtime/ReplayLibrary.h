#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "SDK.hpp"

// The .demo files on disk: pure filesystem and string code. Nothing here
// touches UObjects or changes demo serialization.
namespace ReplayLibrary {
    // Cumulative seconds at each demo frame, parsed from the .demo stream.
    struct Timeline {
        std::vector<double> frameSeconds;
    };

    struct ReplayFile {
        std::string fileName;
        std::string displayName;
        std::string recordedAt;
        std::uint64_t sizeBytes = 0;
        std::uint64_t lastWriteTimeTicks = 0;
        // Negative until parsed, or when parsing failed.
        int durationSeconds = -1;
        std::shared_ptr<const Timeline> timeline;
        bool favorite = false;
    };

    // Paladins' demo folder for this game instance (Tempest selects one per
    // instance through -homedir).
    std::wstring Directory();
    void OpenDirectory();

    // Directory rows without durations, starred files first, newest first.
    std::vector<ReplayFile> ReadCatalog(std::string& directoryUtf8);
    // Parses the file's frame table into durationSeconds and timeline.
    void LoadDetails(ReplayFile& file);

    bool IsSafeFileName(std::string_view fileName);
    // The file's path in Directory(), or empty for an unsafe file name.
    std::wstring PathFor(std::string_view fileName);
    std::string DisplayName(std::string_view fileName);
    // The name DEMOPLAY accepts, or empty for an unsafe file name.
    std::wstring ToCommandName(std::string_view fileName);

    std::string SanitizeName(std::string_view source);
    // The sanitized request, or <champion>_<map>_<timestamp> when it is empty.
    std::string MakeRecordingName(std::string_view requestedName, AWorldInfo* world, std::string_view championName);
    std::string MakeGeneratedName(AWorldInfo* world, std::string_view championName);
    // <source>_clip_<mm>m<ss>s-<mm>m<ss>s.demo with the clip's start and end in
    // the source, numbered when that file already exists.
    std::string MakeClipFileName(std::string_view sourceFileName, int startSeconds, int endSeconds);

    bool RenameRecording(std::string_view fileName, std::string_view newName, std::string& resultFileName);
    // Moves the file into the archived subfolder.
    bool DeleteRecording(std::string_view fileName);
} // namespace ReplayLibrary
