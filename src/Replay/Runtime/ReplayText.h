#pragma once

#include <string>
#include <string_view>

#include "SDK.hpp"

namespace ReplayText {
    std::string WideToUtf8(std::wstring_view value);
    std::wstring Utf8ToWide(std::string_view value);
    std::string FStringToUtf8(const FString& value);
} // namespace ReplayText
