#pragma once

/// @file
/// @brief Whether a name someone typed (a game's, a saved game's) can name a file on every platform.
/// @par Thread safety
/// Thread-safe: a function of its argument.

#include <Meow2/Core/Result.h>

#include <string_view>

namespace Meow2::Text
{
/// @brief Checks that a name can name a file or folder on Windows, the strictest platform, so that what's made on one
///        PC works on another: 1 to 100 bytes of UTF-8, none of `< > : " / \ | ? *` or control characters, no dot or
///        space at the start or end, and not a device's name (`con`, `lpt1`).
/// @param name The name, without a folder.
/// @return Nothing, or ErrorCode::InvalidArgument with what's wrong.
[[nodiscard]] Result<void> checkFileName(std::string_view name);

/// @brief Whether a text is valid UTF-8.
/// @param text The text.
/// @return False when any byte isn't part of a valid character.
[[nodiscard]] bool isUtf8(std::string_view text) noexcept;
} // namespace Meow2::Text
