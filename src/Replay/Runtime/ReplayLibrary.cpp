#include "src/Replay/Runtime/ReplayLibrary.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <system_error>

#include <windows.h>
#include <ShlObj.h>
#include <shellapi.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayFavorites.h"
#include "src/Replay/Runtime/ReplayText.h"

namespace ReplayLibrary {
    namespace {
        constexpr std::size_t kMaximumNameLength = 64;
        constexpr std::size_t kTimestampLength = 15;
        constexpr std::string_view kExtension = ".demo";
        constexpr std::size_t kDemoHeaderBytes = sizeof(std::int32_t) * 4;
        constexpr std::size_t kDemoRecordHeaderBytes = sizeof(float) + sizeof(std::int32_t) + sizeof(std::uint32_t);

        struct CatalogEntry {
            ReplayFile file;
            ULARGE_INTEGER writeTime{};
        };

        template<typename T>
        T ReadUnaligned(const std::uint8_t* bytes, const std::size_t offset) {
            T value{};
            std::memcpy(&value, bytes + offset, sizeof(value));
            return value;
        }

        std::shared_ptr<const Timeline> ParseDemoTimeline(const std::uint8_t* bytes, const std::size_t byteCount) {
            if (!bytes || byteCount < kDemoHeaderBytes) return {};

            const std::int32_t declaredFrames = ReadUnaligned<std::int32_t>(bytes, sizeof(std::int32_t) * 2);
            if (declaredFrames < -1) return {};

            auto timeline = std::make_shared<Timeline>();
            timeline->frameSeconds.push_back(0.0);
            if (declaredFrames >= 0) {
                const std::size_t maximumRecords = (byteCount - kDemoHeaderBytes) / kDemoRecordHeaderBytes;
                if (static_cast<std::uint64_t>(declaredFrames) > maximumRecords) return {};
                timeline->frameSeconds.reserve(static_cast<std::size_t>(declaredFrames) + 1);
            }

            std::size_t offset = kDemoHeaderBytes;
            std::int32_t lastFrame = 0;
            std::int32_t uniqueFrames = 0;
            double durationSeconds = 0.0;
            bool incompleteTail = false;

            while (offset < byteCount) {
                if (byteCount - offset < kDemoRecordHeaderBytes) {
                    incompleteTail = true;
                    break;
                }

                const float deltaSeconds = ReadUnaligned<float>(bytes, offset);
                const std::int32_t frame = ReadUnaligned<std::int32_t>(bytes, offset + sizeof(float));
                const std::uint32_t packetBytes = ReadUnaligned<std::uint32_t>(bytes, offset + sizeof(float) + sizeof(std::int32_t));
                offset += kDemoRecordHeaderBytes;

                if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f || frame < lastFrame) return {};
                if (packetBytes > byteCount - offset) {
                    incompleteTail = true;
                    break;
                }

                if (frame > lastFrame) {
                    if (frame != lastFrame + 1) return {};
                    durationSeconds += static_cast<double>(deltaSeconds);
                    timeline->frameSeconds.push_back(durationSeconds);
                    lastFrame = frame;
                    ++uniqueFrames;
                }
                offset += static_cast<std::size_t>(packetBytes);
            }

            if (declaredFrames >= 0) {
                if (incompleteTail || offset != byteCount || lastFrame != declaredFrames || uniqueFrames != declaredFrames) return {};
            } else if (lastFrame == 0 && incompleteTail) {
                return {};
            }

            if (!std::isfinite(durationSeconds)) return {};
            return timeline;
        }

        std::shared_ptr<const Timeline> ReadDemoTimeline(const std::wstring& path) {
            const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};

            LARGE_INTEGER fileSize{};
            if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart < static_cast<LONGLONG>(kDemoHeaderBytes) || static_cast<unsigned long long>(fileSize.QuadPart) > static_cast<unsigned long long>((std::numeric_limits<std::size_t>::max)())) {
                CloseHandle(file);
                return {};
            }

            const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
            CloseHandle(file);
            if (!mapping) return {};

            const std::size_t byteCount = static_cast<std::size_t>(fileSize.QuadPart);
            const auto* bytes = static_cast<const std::uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, byteCount));
            if (!bytes) {
                CloseHandle(mapping);
                return {};
            }

            std::shared_ptr<const Timeline> timeline = ParseDemoTimeline(bytes, byteCount);
            UnmapViewOfFile(bytes);
            CloseHandle(mapping);
            return timeline;
        }

        std::string FormatFileTime(const FILETIME& utc) {
            FILETIME local{};
            SYSTEMTIME time{};
            if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &time)) {
                return {};
            }

            char buffer[32]{};
            sprintf_s(buffer, "%04u-%02u-%02u %02u:%02u", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute);
            return buffer;
        }

        std::string SanitizeNamePart(const std::string_view source, const std::size_t maximumLength) {
            std::string result;
            result.reserve((std::min)(source.size(), maximumLength));
            for (const unsigned char character : source) {
                if (result.size() >= maximumLength) break;

                const bool allowed = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') || character == '-' || character == '_';
                if (allowed) {
                    result.push_back(static_cast<char>(character));
                } else if (character == ' ' && !result.empty() && result.back() != '_') {
                    result.push_back('_');
                }
            }
            while (!result.empty() && result.back() == '_')
                result.pop_back();
            return result;
        }

        void AppendPart(std::string& target, const std::string_view part, const std::size_t budget) {
            const std::string sanitized = SanitizeNamePart(part, budget);
            if (sanitized.empty()) return;
            if (!target.empty()) target.push_back('_');
            target += sanitized;
        }
    } // namespace

    std::wstring Directory() {
        wchar_t documents[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents))) {
            return {};
        }

        int argumentCount = 0;
        std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &argumentCount), &LocalFree);
        if (!arguments) return {};

        // Tempest selects a separate game user-data folder for each instance.
        std::wstring home = L"Paladins";
        constexpr wchar_t prefix[] = L"-homedir=";
        for (int index = 1; index < argumentCount; ++index) {
            const wchar_t* argument = arguments.get()[index];
            if (_wcsnicmp(argument, prefix, std::size(prefix) - 1) != 0) continue;
            home = argument + std::size(prefix) - 1;
            break;
        }
        return std::wstring(documents) + L"\\My Games\\" + home + L"\\ChaosGame\\Demos";
    }

    void OpenDirectory() {
        const std::wstring directory = Directory();
        if (directory.empty()) return;

        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (!error) ShellExecuteW(nullptr, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    std::vector<ReplayFile> ReadCatalog(std::string& directoryUtf8) {
        const std::wstring directory = Directory();
        directoryUtf8 = ReplayText::WideToUtf8(directory);
        if (directory.empty()) return {};

        WIN32_FIND_DATAW data{};
        const HANDLE search = FindFirstFileW((directory + L"\\*.demo").c_str(), &data);
        if (search == INVALID_HANDLE_VALUE) return {};

        std::vector<CatalogEntry> entries;
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;

            CatalogEntry entry;
            entry.file.fileName = ReplayText::WideToUtf8(data.cFileName);
            entry.file.displayName = DisplayName(entry.file.fileName);
            entry.file.recordedAt = FormatFileTime(data.ftLastWriteTime);
            entry.file.sizeBytes = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32u) | data.nFileSizeLow;
            entry.file.favorite = ReplayFavorites::IsFavorite(entry.file.fileName);
            entry.writeTime.HighPart = data.ftLastWriteTime.dwHighDateTime;
            entry.writeTime.LowPart = data.ftLastWriteTime.dwLowDateTime;
            entry.file.lastWriteTimeTicks = entry.writeTime.QuadPart;
            entries.push_back(std::move(entry));
        } while (FindNextFileW(search, &data));
        FindClose(search);

        std::sort(entries.begin(), entries.end(), [](const CatalogEntry& left, const CatalogEntry& right) {
            if (left.file.favorite != right.file.favorite) return left.file.favorite;
            return left.writeTime.QuadPart > right.writeTime.QuadPart;
        });

        std::vector<ReplayFile> result;
        result.reserve(entries.size());
        for (CatalogEntry& entry : entries) {
            result.push_back(std::move(entry.file));
        }
        return result;
    }

    void LoadDetails(ReplayFile& file) {
        file.durationSeconds = -1;
        file.timeline.reset();
        const std::wstring path = PathFor(file.fileName);
        if (path.empty()) return;
        file.timeline = ReadDemoTimeline(path);
        if (!file.timeline || file.timeline->frameSeconds.empty()) return;

        const double durationSeconds = file.timeline->frameSeconds.back();
        constexpr double kLargestRoundedInt = static_cast<double>((std::numeric_limits<int>::max)()) - 0.5;
        if (durationSeconds > kLargestRoundedInt) {
            file.timeline.reset();
            return;
        }
        file.durationSeconds = static_cast<int>(std::floor(durationSeconds + 0.5));
    }

    bool IsSafeFileName(const std::string_view fileName) {
        if (fileName.size() <= kExtension.size() || fileName.size() > MAX_PATH) return false;

        const std::string extension(fileName.substr(fileName.size() - kExtension.size()));
        if (_stricmp(extension.c_str(), ".demo") != 0) return false;
        return fileName.find_first_of("\\/\";|\r\n") == std::string_view::npos;
    }

    std::wstring PathFor(const std::string_view fileName) {
        if (!IsSafeFileName(fileName)) return {};
        const std::wstring directory = Directory();
        const std::wstring wideName = ReplayText::Utf8ToWide(fileName);
        if (directory.empty() || wideName.empty()) return {};
        return directory + L"\\" + wideName;
    }

    std::string DisplayName(const std::string_view fileName) {
        if (fileName.size() <= kExtension.size()) return std::string(fileName);

        const std::string extension(fileName.substr(fileName.size() - kExtension.size()));
        if (_stricmp(extension.c_str(), ".demo") != 0) return std::string(fileName);
        return std::string(fileName.substr(0, fileName.size() - kExtension.size()));
    }

    std::wstring ToCommandName(const std::string_view fileName) {
        if (!IsSafeFileName(fileName)) return {};
        return ReplayText::Utf8ToWide(fileName.substr(0, fileName.size() - kExtension.size()));
    }

    std::string SanitizeName(const std::string_view source) {
        return SanitizeNamePart(source, kMaximumNameLength);
    }

    std::string MakeGeneratedName(AWorldInfo* world, const std::string_view championName) {
        SYSTEMTIME time{};
        GetLocalTime(&time);
        char timestamp[32]{};
        sprintf_s(timestamp, "%04u%02u%02u_%02u%02u%02u", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);

        constexpr std::size_t kBudget = kMaximumNameLength - kTimestampLength - 1;
        constexpr std::size_t kChampionBudget = 20;

        std::string result;
        AppendPart(result, championName, kChampionBudget);
        if (world) {
            const std::size_t remaining = result.size() < kBudget ? kBudget - result.size() - (result.empty() ? 0u : 1u) : 0u;
            AppendPart(result, ReplayText::FStringToUtf8(world->GetMapName(false)), remaining);
        }

        if (!result.empty()) result.push_back('_');
        result += timestamp;
        return result;
    }

    std::string MakeClipFileName(const std::string_view sourceFileName, const int startSeconds, const int endSeconds) {
        const int start = (std::max)(0, startSeconds);
        const int end = (std::max)(start, endSeconds);
        char suffix[48]{};
        sprintf_s(suffix, "_clip_%02dm%02ds-%02dm%02ds", start / 60, start % 60, end / 60, end % 60);

        std::string base = SanitizeNamePart(DisplayName(sourceFileName), kMaximumNameLength);
        if (base.empty()) base = "replay";
        base += suffix;

        std::string candidate = base + std::string(kExtension);
        for (int number = 2; number < 1000; ++number) {
            const std::wstring path = PathFor(candidate);
            if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) break;
            candidate = base + "_" + std::to_string(number) + std::string(kExtension);
        }
        return candidate;
    }

    std::string MakeRecordingName(const std::string_view requestedName, AWorldInfo* world, const std::string_view championName) {
        const std::string result = SanitizeNamePart(requestedName, kMaximumNameLength);
        return result.empty() ? MakeGeneratedName(world, championName) : result;
    }

    bool RenameRecording(const std::string_view fileName, const std::string_view newName, std::string& resultFileName) {
        resultFileName.clear();
        if (!IsSafeFileName(fileName)) return false;

        const std::string sanitized = SanitizeNamePart(newName, kMaximumNameLength);
        if (sanitized.empty()) return false;

        const std::string target = sanitized + std::string(kExtension);
        if (_stricmp(target.c_str(), std::string(fileName).c_str()) == 0) {
            resultFileName = target;
            return true;
        }

        const std::wstring directory = Directory();
        if (directory.empty()) return false;

        const std::wstring source = directory + L"\\" + ReplayText::Utf8ToWide(fileName);
        const std::wstring destination = directory + L"\\" + ReplayText::Utf8ToWide(target);
        if (GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
            DebugLog::Print("replay rename refused: %s already exists", target.c_str());
            return false;
        }

        const DWORD attributes = GetFileAttributesW(source.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
            SetFileAttributesW(source.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
        }
        if (!MoveFileW(source.c_str(), destination.c_str())) {
            DebugLog::Print("replay rename failed: %s (error=%lu)", target.c_str(), static_cast<unsigned long>(GetLastError()));
            return false;
        }

        ReplayFavorites::Rename(fileName, target);
        resultFileName = target;
        return true;
    }

    bool DeleteRecording(const std::string_view fileName) {
        const std::wstring directory = Directory();
        const std::wstring wideName = ReplayText::Utf8ToWide(fileName);
        if (directory.empty() || wideName.empty() || !IsSafeFileName(fileName)) return false;

        const std::wstring fullPath = directory + L"\\" + wideName;
        const DWORD attributes = GetFileAttributesW(fullPath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
            SetFileAttributesW(fullPath.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
        }

        const std::wstring archiveDirectory = directory + L"\\archived";
        const DWORD archiveAttributes = GetFileAttributesW(archiveDirectory.c_str());
        if (archiveAttributes == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(archiveDirectory.c_str(), nullptr)) {
                const DWORD error = GetLastError();
                if (error != ERROR_ALREADY_EXISTS) {
                    DebugLog::Print("replay archive directory creation failed (error=%lu)", static_cast<unsigned long>(error));
                    return false;
                }
            }
        } else if ((archiveAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            DebugLog::Print("replay archive path is not a directory");
            return false;
        }

        const std::wstring archivePath = archiveDirectory + L"\\" + wideName;
        if (MoveFileW(fullPath.c_str(), archivePath.c_str())) {
            ReplayFavorites::Set(fileName, false);
            return true;
        }

        const std::string name(fileName);
        DebugLog::Print("replay archive failed: %s (error=%lu)", name.c_str(), static_cast<unsigned long>(GetLastError()));
        return false;
    }
} // namespace ReplayLibrary
