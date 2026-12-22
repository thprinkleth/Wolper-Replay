#include "src/Replay/Ui/ReplayTitle.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <unordered_map>

#include "src/Game/ChampionNames.h"
#include "src/Game/MapNames.h"
#include "src/Replay/Runtime/ReplayLibrary.h"
#include "src/Replay/Ui/ReplayUiTheme.h"

namespace {
    // Takes "_clip_05m12s-05m42s", with a number after it for another clip of
    // the same part, off the end.
    std::string TakeClip(std::string& name) {
        constexpr std::string_view kMark = "_clip_";
        const std::size_t at = name.rfind(kMark);
        if (at == std::string::npos) return {};

        const char* rest = name.c_str() + at + kMark.size();
        unsigned startMinutes = 0, startSeconds = 0, endMinutes = 0, endSeconds = 0;
        int read = 0;
        if (sscanf_s(rest, "%um%us-%um%us%n", &startMinutes, &startSeconds, &endMinutes, &endSeconds, &read) != 4) return {};
        const std::string number = rest + read;
        if (!number.empty() && number.front() != '_') return {};

        std::string clip = ReplayUiTheme::DurationLabel(static_cast<int>(startMinutes * 60 + startSeconds)) + " to " + ReplayUiTheme::DurationLabel(static_cast<int>(endMinutes * 60 + endSeconds));
        if (!number.empty()) clip += " (" + number.substr(1) + ")";
        name.resize(at);
        return clip;
    }

    // Takes the "_20261222_213400" a generated name ends in off it.
    bool TakeTimestamp(std::string& name) {
        constexpr std::string_view kPattern = "########_######";
        if (name.size() < kPattern.size()) return false;
        const std::size_t start = name.size() - kPattern.size();
        for (std::size_t index = 0; index < kPattern.size(); ++index) {
            const char character = name[start + index];
            if (kPattern[index] == '#' ? !std::isdigit(static_cast<unsigned char>(character)) : character != kPattern[index]) return false;
        }
        if (start > 0 && name[start - 1] != '_') return false;
        name.resize(start > 0 ? start - 1 : 0);
        return true;
    }

    // Takes the champion a generated name starts with off it.
    std::string TakeChampion(std::string& name) {
        std::string champion;
        std::size_t length = 0;
        for (const ChampionNames::PawnChampion& entry : ChampionNames::kPawnChampions) {
            const std::string written = ReplayLibrary::SanitizeName(entry.champion);
            if (written.size() <= length || !name.starts_with(written)) continue;
            if (name.size() > written.size() && name[written.size()] != '_') continue;
            champion = entry.champion;
            length = written.size();
        }
        if (length > 0) name.erase(0, length + 1);
        return champion;
    }

    ReplayTitle Read(const std::string& source) {
        std::string name = ReplayLibrary::DisplayName(source);
        ReplayTitle title;
        title.clip = TakeClip(name);

        std::string generated = name;
        if (TakeTimestamp(generated)) {
            title.champion = TakeChampion(generated);
            if (!title.champion.empty() || generated.empty()) {
                title.name = generated.empty() ? "Match" : MapNames::Display(generated);
                return title;
            }
        }
        std::replace(name.begin(), name.end(), '_', ' ');
        title.name = std::move(name);
        return title;
    }
} // namespace

std::string ReplayTitle::Subject() const {
    return champion.empty() ? name : champion + " on " + name;
}

std::string ReplayTitle::Line() const {
    return clip.empty() ? Subject() : Subject() + ", " + clip;
}

ReplayTitle ReplayTitle::Of(const std::string& name) {
    constexpr std::size_t kMostKept = 1024;
    static std::unordered_map<std::string, ReplayTitle> kept;
    const auto found = kept.find(name);
    if (found != kept.end()) return found->second;
    if (kept.size() >= kMostKept) kept.clear();
    return kept.emplace(name, Read(name)).first->second;
}
