#include "src/Replay/Runtime/ReplayText.h"

#include <cstdint>
#include <cstring>
#include <string>

#include <windows.h>

#include "src/Replay/Support/ReplayMemory.h"

namespace {
    struct FStringLayout {
        const wchar_t* data = nullptr;
        std::int32_t count = 0;
        std::int32_t capacity = 0;
    };

    static_assert(sizeof(FStringLayout) == sizeof(FString));
    constexpr std::int32_t kMaximumFStringCharacters = 1024 * 1024;

    bool CopyWideCharacters(const wchar_t* source, wchar_t* destination, const std::size_t count) noexcept {
#if defined(_MSC_VER)
        __try {
            std::memcpy(destination, source, count * sizeof(wchar_t));
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
#else
        std::memcpy(destination, source, count * sizeof(wchar_t));
        return true;
#endif
    }
} // namespace

namespace ReplayText {
    std::string WideToUtf8(const std::wstring_view value) {
        if (value.empty()) return {};

        const int required = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (required <= 0) return {};

        std::string result(static_cast<std::size_t>(required), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), required, nullptr, nullptr);
        return result;
    }

    std::wstring Utf8ToWide(const std::string_view value) {
        if (value.empty()) return {};

        const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
        if (required <= 0) return {};

        std::wstring result(static_cast<std::size_t>(required), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), required);
        return result;
    }

    std::string FStringToUtf8(const FString& value) {
        FStringLayout snapshot;
        if (!ReplayMemory::IsReadable(&value, sizeof(value))) return {};
        std::memcpy(&snapshot, &value, sizeof(snapshot));

        if (!snapshot.data || snapshot.count <= 0 || snapshot.capacity < snapshot.count || snapshot.capacity > kMaximumFStringCharacters) {
            return {};
        }

        const auto count = static_cast<std::size_t>(snapshot.count);
        if (!ReplayMemory::IsReadable(snapshot.data, count * sizeof(wchar_t))) return {};

        std::wstring copy(count, L'\0');
        if (!CopyWideCharacters(snapshot.data, copy.data(), count)) return {};
        if (!copy.empty() && copy.back() == L'\0') copy.pop_back();
        return WideToUtf8(copy);
    }
} // namespace ReplayText
