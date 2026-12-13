/// @file
/// @brief Laying out text (UiTextLayout.h).

#include <Meow2/GameUi/UiTextLayout.h>

#include <algorithm>
#include <array>

namespace Meow2::GameUi
{
namespace
{
/// @brief Bold letters get this much more room, as a share of their size (TextMeshPro's default is about 7 %).
constexpr float c_boldSpacing = 0.05F;

/// @brief One character of the text, with the glyph it's drawn with and its run's size.
struct Character
{
    char32_t codepoint = 0;           ///< What the text says (after `?` replaced a missing one).
    const Assets::FontGlyph* glyph{}; ///< Its glyph; null only for a line break or a font without `?` either.
    std::size_t offset = 0;           ///< Its first byte in the text.
    std::uint32_t run = 0;            ///< Its style run.
    float scale = 1.0F;               ///< Screen pixels per atlas pixel (its size / the font's SDF size).
    float size = 0.0F;                ///< Its size, pixels.
    float extra = 0.0F;               ///< Extra advance, pixels (bold).
};

/// @brief A line: a range of characters.
struct Line
{
    std::size_t begin = 0;  ///< The first character.
    std::size_t end = 0;    ///< One past the last (trailing spaces excluded).
    std::size_t rawEnd = 0; ///< One past the last, trailing spaces included (the break itself not).
    float scale = 0.0F;     ///< Its largest character's scale.
};

/// @brief The advance from character `i` to the next, kerning with the one before it included, in pixels.
float advanceOf(const Assets::FontData& font, const std::vector<Character>& characters, std::size_t begin,
                std::size_t i)
{
    const Character& character = characters[i];
    float advance = character.glyph != nullptr ? (character.glyph->advance * character.scale) + character.extra : 0.0F;
    if (i > begin)
    {
        advance += Assets::kerningOf(font, characters[i - 1].codepoint, character.codepoint) * character.scale;
    }
    return advance;
}

/// @brief The width of characters `[begin, end)` on one line, pixels.
float widthOf(const Assets::FontData& font, const std::vector<Character>& characters, std::size_t begin,
              std::size_t end)
{
    float width = 0.0F;
    for (std::size_t i = begin; i < end; ++i)
    {
        width += advanceOf(font, characters, begin, i);
    }
    return width;
}

/// @brief Makes a line of `[begin, end)`, its trailing spaces dropped so they neither count for alignment nor wrap.
///        Its scale is its largest character's, the break's own if it's empty, or @p fallback at the very end.
Line makeLine(const std::vector<Character>& characters, std::size_t begin, std::size_t end, float fallback)
{
    Line line{.begin = begin, .end = end, .rawEnd = end};
    while (line.end > begin && characters[line.end - 1].codepoint == U' ')
    {
        --line.end;
    }
    for (std::size_t i = begin; i < end; ++i)
    {
        line.scale = std::max(line.scale, characters[i].scale);
    }
    if (line.scale <= 0.0F)
    {
        line.scale = end < characters.size() ? characters[end].scale : fallback;
    }
    return line;
}

/// @brief The run holding byte @p offset, by index, moving @p run forward (offsets only grow).
std::uint32_t runAt(std::span<const UiTextRun> runs, std::size_t offset, std::uint32_t run) noexcept
{
    while (run + 1 < runs.size() && runs[run + 1].begin <= offset)
    {
        ++run;
    }
    return run;
}
} // namespace

void layoutText(const Assets::FontData& font, std::string_view text, const UiTextOptions& options, UiTextLayout& out,
                std::span<const UiTextRun> runs)
{
    out.glyphs.clear();
    out.decorations.clear();
    out.characters.clear();
    out.lineBoxes.clear();
    out.width = 0.0F;
    out.height = 0.0F;
    out.lines = 0;
    if (text.empty() || options.size <= 0.0F || font.sdfSize <= 0.0F)
    {
        return;
    }
    const float baseScale = options.size / font.sdfSize;
    const Assets::FontGlyph* missing = Assets::findGlyph(font, U'?');
    std::vector<Character> characters;
    characters.reserve(text.size());
    std::uint32_t run = 0;
    for (std::size_t offset = 0; offset < text.size();)
    {
        const std::size_t start = offset;
        char32_t codepoint = Assets::nextCodepoint(text, offset);
        if (codepoint == U'\r')
        {
            continue; // "\r\n" is one line break
        }
        const Assets::FontGlyph* glyph = codepoint == U'\n' ? nullptr : Assets::findGlyph(font, codepoint);
        if (glyph == nullptr && codepoint != U'\n')
        {
            glyph = missing;
            codepoint = U'?';
        }
        Character character{
            .codepoint = codepoint, .glyph = glyph, .offset = start, .scale = baseScale, .size = options.size};
        if (!runs.empty())
        {
            run = runAt(runs, start, run);
            const UiTextStyle& style = runs[run].style;
            character.run = run;
            character.size = style.size > 0.0F ? style.size : options.size;
            character.scale = character.size / font.sdfSize;
            character.extra = style.bold && codepoint != U' ' ? c_boldSpacing * character.size : 0.0F;
        }
        characters.push_back(character);
    }

    // Lines, measured in pixels.
    const float limit = options.boxWidth;
    std::vector<Line> lines;
    std::size_t begin = 0;
    float pen = 0.0F;
    std::size_t lastSpace = characters.size(); // none on this line yet
    const float lastScale = characters.empty() ? baseScale : characters.back().scale;
    for (std::size_t i = 0; i < characters.size(); ++i)
    {
        const char32_t codepoint = characters[i].codepoint;
        if (codepoint == U'\n')
        {
            lines.push_back(makeLine(characters, begin, i, lastScale));
            begin = i + 1;
            pen = 0.0F;
            lastSpace = characters.size();
            continue;
        }
        const float advance = advanceOf(font, characters, begin, i);
        // A visible character that would end past the box starts a new line, at the last space if there is one.
        if (options.wrap && codepoint != U' ' && i > begin && pen + advance > limit)
        {
            if (lastSpace < characters.size())
            {
                lines.push_back(makeLine(characters, begin, lastSpace, lastScale));
                begin = lastSpace + 1;
            }
            else
            {
                lines.push_back(makeLine(characters, begin, i, lastScale)); // a word longer than the box: broken here
                begin = i;
            }
            lastSpace = characters.size();
            pen = widthOf(font, characters, begin, i);
        }
        if (codepoint == U' ')
        {
            lastSpace = i;
        }
        pen += advanceOf(font, characters, begin, i);
    }
    lines.push_back(makeLine(characters, begin, characters.size(), lastScale));

    // Baselines: the first sits an ascender below the top; each next one is a line height further, the line height
    // of the larger of the two lines, so big text never overlaps the line above. Uniform text gives the same spacing
    // as before rich text.
    const float lineHeight = Assets::lineHeightOf(font) * options.lineSpacing;
    std::vector<float> baselines(lines.size());
    baselines[0] = font.ascent * lines[0].scale;
    for (std::size_t k = 1; k < lines.size(); ++k)
    {
        baselines[k] = baselines[k - 1] + (lineHeight * std::max(lines[k - 1].scale, lines[k].scale));
    }
    const float textHeight = baselines.back() - (font.descent * lines.back().scale);
    float top = 0.0F;
    if (options.alignY == UiAlignY::Middle)
    {
        top = (options.boxHeight - textHeight) * 0.5F;
    }
    else if (options.alignY == UiAlignY::Bottom)
    {
        top = options.boxHeight - textHeight;
    }
    const float atlasWidth = static_cast<float>(std::max(font.atlasWidth, 1U));
    const float atlasHeight = static_cast<float>(std::max(font.atlasHeight, 1U));
    const auto runIsDecorated = [&](std::uint32_t index, bool underline)
    {
        return !runs.empty() && (underline ? runs[index].style.underline : runs[index].style.strikethrough);
    };
    for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex)
    {
        const Line& line = lines[lineIndex];
        const float width = widthOf(font, characters, line.begin, line.end);
        out.width = std::max(out.width, width);
        float x = 0.0F;
        if (options.alignX == UiAlignX::Center)
        {
            x = (options.boxWidth - width) * 0.5F;
        }
        else if (options.alignX == UiAlignX::Right)
        {
            x = options.boxWidth - width;
        }
        const float baseline = top + baselines[lineIndex];
        const float lineTop = baseline - (font.ascent * line.scale);
        out.lineBoxes.push_back(
            {.top = lineTop,
             .height = (font.ascent - font.descent) * line.scale,
             .baseline = baseline,
             .x = x,
             .width = width,
             .endOffset = line.rawEnd < characters.size() ? characters[line.rawEnd].offset : text.size()});
        float penX = 0.0F; // pixels from the line's start
        // Each decoration kind is drawn as one bar per stretch of neighbouring characters of the same run.
        std::array<std::size_t, 2> barStart{characters.size(), characters.size()};
        std::array<float, 2> barX{};
        const auto closeBars = [&](std::size_t i, float endX, bool force)
        {
            for (int kind = 0; kind < 2; ++kind)
            {
                const std::size_t open = barStart[static_cast<std::size_t>(kind)];
                if (open >= characters.size())
                {
                    continue;
                }
                const bool same = !force && i < line.end && characters[i].run == characters[open].run;
                if (same)
                {
                    continue;
                }
                float size = 0.0F;
                for (std::size_t j = open; j < std::min(i, line.end); ++j)
                {
                    size = std::max(size, characters[j].size);
                }
                const float thickness = std::max(1.0F, size * 0.06F);
                const float y =
                    kind == 0 ? baseline + (size * 0.1F) : baseline - (font.ascent * (size / font.sdfSize) * 0.35F);
                out.decorations.push_back({.x = x + barX[static_cast<std::size_t>(kind)],
                                           .y = y - (thickness * 0.5F),
                                           .width = endX - barX[static_cast<std::size_t>(kind)],
                                           .height = thickness,
                                           .run = characters[open].run});
                barStart[static_cast<std::size_t>(kind)] = characters.size();
            }
        };
        for (std::size_t i = line.begin; i < line.rawEnd; ++i)
        {
            const Character& character = characters[i];
            const float kerning =
                i > line.begin
                    ? Assets::kerningOf(font, characters[i - 1].codepoint, character.codepoint) * character.scale
                    : 0.0F;
            if (i < line.end)
            {
                closeBars(i, penX, false);
            }
            penX += kerning;
            const float advance =
                character.glyph != nullptr ? (character.glyph->advance * character.scale) + character.extra : 0.0F;
            out.characters.push_back({.offset = character.offset,
                                      .x = x + penX,
                                      .advance = advance,
                                      .line = static_cast<std::uint32_t>(lineIndex)});
            if (i < line.end)
            {
                for (int kind = 0; kind < 2; ++kind)
                {
                    if (barStart[static_cast<std::size_t>(kind)] >= characters.size() &&
                        runIsDecorated(character.run, kind == 0))
                    {
                        barStart[static_cast<std::size_t>(kind)] = i;
                        barX[static_cast<std::size_t>(kind)] = penX;
                    }
                }
            }
            const Assets::FontGlyph* glyph = character.glyph;
            if (glyph != nullptr && glyph->width != 0 && glyph->height != 0 && i < line.end)
            {
                const float s = character.scale;
                out.glyphs.push_back({.x = x + penX + (glyph->offsetX * s),
                                      .y = baseline + (glyph->offsetY * s),
                                      .width = static_cast<float>(glyph->width) * s,
                                      .height = static_cast<float>(glyph->height) * s,
                                      .u0 = static_cast<float>(glyph->x) / atlasWidth,
                                      .v0 = static_cast<float>(glyph->y) / atlasHeight,
                                      .u1 = static_cast<float>(glyph->x + glyph->width) / atlasWidth,
                                      .v1 = static_cast<float>(glyph->y + glyph->height) / atlasHeight,
                                      .run = character.run,
                                      .size = character.size,
                                      .baseline = baseline});
            }
            penX += advance;
            if (i + 1 == line.end)
            {
                closeBars(line.end, penX, true);
            }
        }
        // The line break or the space a wrap broke at (if any) is a character too, at the line's end, so a caret
        // can sit on it.
        if (line.rawEnd < characters.size() &&
            (characters[line.rawEnd].codepoint == U'\n' || characters[line.rawEnd].codepoint == U' '))
        {
            out.characters.push_back({.offset = characters[line.rawEnd].offset,
                                      .x = x + penX,
                                      .advance = 0.0F,
                                      .line = static_cast<std::uint32_t>(lineIndex)});
        }
    }
    out.height = textHeight;
    out.lines = static_cast<std::uint32_t>(lines.size());
}
} // namespace Meow2::GameUi
