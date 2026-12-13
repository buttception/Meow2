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
#include <Meow2/GameUi/UiRichText.h>

#include <cstddef>
#include <cstdint>
#include <span>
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
    float x = 0.0F;        ///< Left edge, pixels.
    float y = 0.0F;        ///< Top edge, pixels.
    float width = 0.0F;    ///< Pixels.
    float height = 0.0F;   ///< Pixels.
    float u0 = 0.0F;       ///< Atlas coordinate at the left edge, 0..1.
    float v0 = 0.0F;       ///< At the top edge.
    float u1 = 0.0F;       ///< At the right edge.
    float v1 = 0.0F;       ///< At the bottom edge.
    std::uint32_t run = 0; ///< The style run it belongs to (an index into the runs given to layoutText(); 0 without).
    float size = 0.0F;     ///< Its text size, pixels (the run's, or the options' size).
    float baseline = 0.0F; ///< Its line's baseline, pixels from the box's top (where italic letters slant from).
};

/// @brief A line drawn under or through a stretch of text. Plain data.
struct UiTextDecoration
{
    float x = 0.0F;        ///< Left edge, pixels from the box's left.
    float y = 0.0F;        ///< Top edge, pixels from the box's top.
    float width = 0.0F;    ///< Pixels.
    float height = 0.0F;   ///< Thickness, pixels.
    std::uint32_t run = 0; ///< The style run whose colour it takes.
};

/// @brief Where one character of the text sits, for carets and clicks. Plain data.
struct UiTextCharacter
{
    std::size_t offset = 0; ///< Its first byte in the laid-out text.
    float x = 0.0F;         ///< Its left edge (the caret before it), pixels from the box's left.
    float advance = 0.0F;   ///< How far the pen moves past it, pixels (0 for a line break).
    std::uint32_t line = 0; ///< Its line.
};

/// @brief One line's box and where its text sits across. Plain data.
struct UiTextLine
{
    float top = 0.0F;          ///< Pixels from the box's top.
    float height = 0.0F;       ///< Its ascender to descender, pixels.
    float baseline = 0.0F;     ///< Pixels from the box's top.
    float x = 0.0F;            ///< Where its first character starts, pixels from the box's left.
    float width = 0.0F;        ///< Its text's width, trailing spaces not counted.
    std::size_t endOffset = 0; ///< The byte after its last character (a caret at the line's end goes here).
};

/// @brief Laid-out text. Plain data.
struct UiTextLayout
{
    std::vector<UiGlyphQuad> glyphs{}; ///< In reading order; spaces and characters without an image have none.
    float width = 0.0F;                ///< The widest line, pixels (trailing spaces not counted).
    float height = 0.0F;               ///< From the first line's ascender to the last line's descender, pixels.
    std::uint32_t lines = 0;           ///< How many lines (an empty text has none).
    std::vector<UiTextDecoration> decorations{}; ///< Underlines and strikethroughs, from rich text's runs.
    std::vector<UiTextCharacter> characters{};   ///< Every character in order, spaces and line breaks included.
    std::vector<UiTextLine> lineBoxes{};         ///< One per line.
};

/// @brief Lays out text in a box.
///
/// Characters the font lacks are drawn as `?`. A line ends at `\n` and, when wrapping, at the last space that keeps it
/// inside the box (spaces at a break aren't drawn); a word wider than the box is broken between characters. Kerning
/// between neighbours is applied.
///
/// With style runs (rich text), each character takes its run's size, and bold letters a little more room; a line is
/// as tall as its largest text, and lines are spaced by the larger of two neighbours. Underlined and struck runs add
/// decorations.
/// @param font    The font.
/// @param text    UTF-8 (rich text's plain text).
/// @param options Size, box and alignment.
/// @param[out] out Cleared, then filled.
/// @param runs    Style runs over @p text (UiRichText::runs) with sizes in pixels; empty: one run of options.size.
void layoutText(const Assets::FontData& font, std::string_view text, const UiTextOptions& options, UiTextLayout& out,
                std::span<const UiTextRun> runs = {});
} // namespace Meow2::GameUi
