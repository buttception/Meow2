#pragma once

/// @file
/// @brief Laying out text: UTF-8 broken into lines that fit a box, aligned, and turned into one rectangle per glyph
///        with its place in the font's atlas.
///
/// @par Thread safety
/// The functions keep no state and touch only their arguments (and what the callbacks they are given touch), so
/// any thread may call them on its own data.

#include <Meow2/Assets/Font/Font.h>
#include <Meow2/GameUi/UiComponents.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace Meow2::GameUi
{
/// @brief How text is fitted to its box. Sizes in pixels. Plain data.
struct UiTextOptions
{
    float size = 32.0F;               ///< Line height from ascender to descender, pixels; > 0.
    float boxWidth = 0.0F;            ///< The box's width, pixels (where lines wrap, and what alignment is across).
    float boxHeight = 0.0F;           ///< The box's height, pixels.
    UiAlignX alignX = UiAlignX::Left; ///< Across the box.
    UiAlignY alignY = UiAlignY::Top;  ///< Up and down it.
    bool wrap = true;                 ///< Break lines between words (or inside a word longer than the box).
    float lineSpacing = 1.0F;         ///< Multiplies the font's line height.
};

/// @brief One glyph to draw: its rectangle relative to the box's top-left corner (y down) and its part of the atlas.
///        Plain data.
struct UiGlyphQuad
{
    float x = 0.0F;      ///< Left edge, pixels.
    float y = 0.0F;      ///< Top edge, pixels.
    float width = 0.0F;  ///< Pixels.
    float height = 0.0F; ///< Pixels.
    float u0 = 0.0F;     ///< Atlas coordinate at the left edge, 0..1.
    float v0 = 0.0F;     ///< At the top edge.
    float u1 = 0.0F;     ///< At the right edge.
    float v1 = 0.0F;     ///< At the bottom edge.
};

/// @brief Laid-out text. Plain data.
struct UiTextLayout
{
    std::vector<UiGlyphQuad> glyphs{}; ///< In reading order; spaces and characters without an image have none.
    float width = 0.0F;                ///< The widest line, pixels (trailing spaces not counted).
    float height = 0.0F;               ///< From the first line's ascender to the last line's descender, pixels.
    std::uint32_t lines = 0;           ///< How many lines (an empty text has none).
};

/// @brief Lays out text in a box.
///
/// Characters the font lacks are drawn as `?`. A line ends at `\n` and, when wrapping, at the last space that keeps it
/// inside the box (spaces at a break aren't drawn); a word wider than the box is broken between characters. Kerning
/// between neighbours is applied.
/// @param font    The font.
/// @param text    UTF-8.
/// @param options Size, box and alignment.
/// @param[out] out Cleared, then filled.
void layoutText(const Assets::FontData& font, std::string_view text, const UiTextOptions& options, UiTextLayout& out);
} // namespace Meow2::GameUi
