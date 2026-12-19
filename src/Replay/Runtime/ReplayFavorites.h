#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ReplayFavorites {
    bool IsFavorite(std::string_view fileName);

    bool Toggle(std::string_view fileName);
    void Set(std::string_view fileName, bool favorite);

    void Rename(std::string_view oldFileName, std::string_view newFileName);

    std::vector<std::string> Names();
    void Replace(std::vector<std::string> names);
} // namespace ReplayFavorites
