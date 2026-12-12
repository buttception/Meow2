/// @file
/// @brief UTF-8 helpers: decoding and encoding code points, stepping back, and simple case mapping.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace Meow2::Text
{
/// @brief The code point that stands in for bytes that aren't valid UTF-8 (U+FFFD).
inline constexpr char32_t c_replacementCharacter = 0xFFFD;

/// @brief Reads the code point at @p offset and moves @p offset past it.
///
/// Bytes that aren't valid UTF-8 (a stray continuation byte, a cut-off sequence, an overlong form, a surrogate,
/// a value past U+10FFFF) give c_replacementCharacter and move on by one byte, so a loop always ends.
/// @param text   The text.
/// @param offset [in,out] A byte offset below `text.size()`; moved to the next code point.
/// @return The code point.
[[nodiscard]] char32_t decodeUtf8(std::string_view text, std::size_t& offset) noexcept;

/// @brief The byte offset where the code point before @p offset starts.
/// @param text   The text.
/// @param offset A byte offset at most `text.size()`.
/// @return The start of the previous code point; 0 when @p offset is 0.
[[nodiscard]] std::size_t previousUtf8(std::string_view text, std::size_t offset) noexcept;

/// @brief Appends @p codepoint to @p out as UTF-8.
/// @param codepoint A code point; surrogates and values past U+10FFFF are written as c_replacementCharacter.
/// @param out       [in,out] The string to append to.
void appendUtf8(char32_t codepoint, std::string& out);

/// @brief The number of code points in @p text (an invalid byte counts as one).
/// @param text The text.
/// @return How many code points decodeUtf8() would read.
[[nodiscard]] std::size_t utf8Length(std::string_view text) noexcept;

/// @brief The lower-case form of a letter, for case-insensitive matching.
///
/// Simple one-to-one mapping for ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic; other code points are
/// returned unchanged. Not a full Unicode case fold (no `ß` → `ss`).
/// @param codepoint A code point.
/// @return Its lower-case form, or itself.
[[nodiscard]] char32_t toLower(char32_t codepoint) noexcept;

/// @brief The upper-case form of a letter: the inverse of toLower() over the same ranges.
/// @param codepoint A code point.
/// @return Its upper-case form, or itself.
[[nodiscard]] char32_t toUpper(char32_t codepoint) noexcept;
} // namespace Meow2::Text
