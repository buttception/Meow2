/// @file
/// @brief Rich text: TextMeshPro-style tags in a UiText turned into plain text and style runs.
///
/// Tags (names in any case; they nest, and each closing tag undoes its own kind):
/// - `<color=#rgb>`, `#rrggbb`, `#rrggbbaa` (sRGB, as designers pick them) or a name (`red`, `green`, `blue`,
///   `yellow`, `orange`, `purple`, `cyan`, `magenta`, `white`, `black`, `grey`/`gray`), `</color>`;
/// - `<alpha=#aa>`, `</alpha>`: opacity only;
/// - `<b>`, `<i>`, `<u>`, `<s>` and their closing tags: bold, italic, underline, strikethrough;
/// - `<size=24>` (canvas units), `<size=150%>`, `<size=+4>` / `<size=-4>`, `</size>`;
/// - `<br>`: a line break; `<noparse>…</noparse>`: tags inside are drawn as text.
///
/// Anything else that looks like a tag (an unknown name, a bad value, no closing `>`) is drawn as text, so a stray
/// `<` never hides what follows it.

#pragma once

#include <Meow2/Math/Color.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::GameUi
{
/// @brief How a stretch of text looks. Plain data.
struct UiTextStyle
{
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour and opacity.
    float size = 32.0F;                        ///< Line height, in the same units as the base size given to the parser.
    bool bold = false;                         ///< Thicker letters, a little wider apart.
    bool italic = false;                       ///< Slanted letters.
    bool underline = false;                    ///< A line under the text.
    bool strikethrough = false;                ///< A line through the text.
};

/// @brief A stretch of the plain text with one style. Plain data.
struct UiTextRun
{
    std::size_t begin = 0; ///< First byte in the plain text; the run lasts until the next run's begin.
    UiTextStyle style{};   ///< How it looks.
};

/// @brief Text with its tags taken out. Plain data.
struct UiRichText
{
    std::string plain{};           ///< The text to lay out and draw.
    std::vector<UiTextRun> runs{}; ///< In order, the first at 0; neighbouring runs always differ. Never empty.
};

/// @brief Parses @p text's tags into plain text and runs.
/// @param text The text with tags.
/// @param base The style outside any tag (the UiText's colour and size).
/// @param out  [out] The result; its buffers are reused.
void parseRichText(std::string_view text, const UiTextStyle& base, UiRichText& out);

/// @brief The style of the plain text's byte @p offset.
/// @param text   Parsed text.
/// @param offset A byte offset into `text.plain`.
/// @return The style of the run that holds it.
[[nodiscard]] const UiTextStyle& styleAt(const UiRichText& text, std::size_t offset) noexcept;

/// @brief Turns a rich-text byte offset into the matching offset in the plain text, for carets in tagged text.
/// @param text   The text with tags.
/// @param offset A byte offset into it.
/// @return The plain-text offset of the first character at or after @p offset.
[[nodiscard]] std::size_t plainOffset(std::string_view text, std::size_t offset);

/// @brief Takes the tags out of @p text, keeping what's drawn.
/// @param text The text with tags.
/// @return The plain text.
[[nodiscard]] std::string stripRichText(std::string_view text);
} // namespace Meow2::GameUi
