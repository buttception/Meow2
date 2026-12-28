/// @file
/// @brief File name checks (FileNames.h).

#include "Meow2/Core/Text/FileNames.h"

#include "Meow2/Core/Text/Utf8.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>

namespace Meow2::Text
{
bool isUtf8(std::string_view text) noexcept
{
    for (std::size_t offset = 0; offset < text.size();)
    {
        const std::size_t start = offset;
        // The replacement character itself is three valid bytes; bytes that aren't UTF-8 move on by one.
        if (decodeUtf8(text, offset) == c_replacementCharacter && offset == start + 1)
        {
            return false;
        }
    }
    return true;
}

Result<void> checkFileName(std::string_view name)
{
    constexpr std::size_t c_longest = 100; // leaves room in Windows' 260-character paths
    if (name.empty() || name.size() > c_longest)
    {
        return fail(ErrorCode::InvalidArgument, "a name has 1 to 100 characters");
    }
    if (!isUtf8(name))
    {
        return fail(ErrorCode::InvalidArgument, "the name isn't valid UTF-8 text");
    }
    static constexpr std::string_view c_forbidden = "<>:\"/\\|?*";
    if (std::ranges::any_of(
            name, [](char c)
            { return static_cast<unsigned char>(c) < 0x20 || c_forbidden.find(c) != std::string_view::npos; }))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' can't name a file: leave out < > : \" / \\ | ? *", name));
    }
    if (name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ')
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' can't name a file: no dot or space at the start or end", name));
    }
    std::string stem{name.substr(0, name.find('.'))};
    std::ranges::transform(stem, stem.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; });
    const bool numbered = stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
                          stem.back() >= '0' && stem.back() <= '9';
    if (numbered || stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
    {
        return fail(ErrorCode::InvalidArgument, std::format("Windows keeps the name '{}' for a device", name));
    }
    return {};
}
} // namespace Meow2::Text
