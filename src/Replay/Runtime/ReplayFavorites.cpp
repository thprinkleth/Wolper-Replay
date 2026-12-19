#include "src/Replay/Runtime/ReplayFavorites.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mutex>
#include <utility>

namespace ReplayFavorites {
    namespace {
        constexpr std::size_t kMaximumFavorites = 512;

        std::mutex g_mutex;
        std::vector<std::string> g_names;

        bool SameName(const std::string_view left, const std::string_view right) {
            if (left.size() != right.size()) return false;
            return std::equal(left.begin(), left.end(), right.begin(), [](const unsigned char a, const unsigned char b) { return std::tolower(a) == std::tolower(b); });
        }

        std::vector<std::string>::iterator Find(const std::string_view fileName) {
            return std::find_if(g_names.begin(), g_names.end(), [&](const std::string& stored) { return SameName(stored, fileName); });
        }
    } // namespace

    bool IsFavorite(const std::string_view fileName) {
        if (fileName.empty()) return false;
        std::scoped_lock lock(g_mutex);
        return Find(fileName) != g_names.end();
    }

    void Set(const std::string_view fileName, const bool favorite) {
        if (fileName.empty()) return;

        std::scoped_lock lock(g_mutex);
        const auto existing = Find(fileName);
        if (favorite) {
            if (existing == g_names.end() && g_names.size() < kMaximumFavorites) {
                g_names.emplace_back(fileName);
            }
        } else if (existing != g_names.end()) {
            g_names.erase(existing);
        }
    }

    bool Toggle(const std::string_view fileName) {
        if (fileName.empty()) return false;

        std::scoped_lock lock(g_mutex);
        const auto existing = Find(fileName);
        if (existing != g_names.end()) {
            g_names.erase(existing);
            return false;
        }
        if (g_names.size() < kMaximumFavorites) g_names.emplace_back(fileName);
        return true;
    }

    void Rename(const std::string_view oldFileName, const std::string_view newFileName) {
        if (oldFileName.empty() || newFileName.empty()) return;

        std::scoped_lock lock(g_mutex);
        const auto existing = Find(oldFileName);
        if (existing == g_names.end()) return;
        if (Find(newFileName) != g_names.end()) {
            g_names.erase(existing);
            return;
        }
        existing->assign(newFileName);
    }

    std::vector<std::string> Names() {
        std::scoped_lock lock(g_mutex);
        return g_names;
    }

    void Replace(std::vector<std::string> names) {
        if (names.size() > kMaximumFavorites) names.resize(kMaximumFavorites);
        std::scoped_lock lock(g_mutex);
        g_names = std::move(names);
    }
} // namespace ReplayFavorites
