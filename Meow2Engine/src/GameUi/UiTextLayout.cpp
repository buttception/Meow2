/// @file
/// @brief Laying out text (UiTextLayout.h).

#include <Meow2/GameUi/UiTextLayout.h>

#include <algorithm>

namespace Meow2::GameUi
{
namespace
{
/// @brief One character of the text, with the glyph it's drawn with.
struct Character
{
    char32_t codepoint = 0;           ///< What the text says (after `?` replaced a missing one).
    const Assets::FontGlyph* glyph{}; ///< Its glyph; null only for a font without `?` either.
};

/// @brief A line: a range of characters.
struct Line
{
    std::size_t begin = 0; ///< The first character.
    std::size_t end = 0;   ///< One past the last (trailing spaces excluded).
};

/// @brief The advance from character `i` to the next, kerning with the one before it included, in atlas pixels.
float advanceOf(const Assets::FontData& font, const std::vector<Character>& characters, std::size_t begin,
                std::size_t i)
{
    const Character& character = characters[i];
    float advance = character.glyph != nullptr ? character.glyph->advance : 0.0F;
    if (i > begin)
    {
        advance += Assets::kerningOf(font, characters[i - 1].codepoint, character.codepoint);
    }
    return advance;
}

/// @brief The width of characters `[begin, end)` on one line, atlas pixels.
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

/// @brief Drops spaces at a line's end, so they neither count for alignment nor wrap.
Line trimmed(const std::vector<Character>& characters, std::size_t begin, std::size_t end)
{
    while (end > begin && characters[end - 1].codepoint == U' ')
    {
        --end;
    }
    return {.begin = begin, .end = end};
}
} // namespace

void layoutText(const Assets::FontData& font, std::string_view text, const UiTextOptions& options, UiTextLayout& out)
{
    out.glyphs.clear();
    out.width = 0.0F;
    out.height = 0.0F;
    out.lines = 0;
    if (text.empty() || options.size <= 0.0F || font.sdfSize <= 0.0F)
    {
        return;
    }
    const float scale = options.size / font.sdfSize;
    const Assets::FontGlyph* missing = Assets::findGlyph(font, U'?');
    std::vector<Character> characters;
    characters.reserve(text.size());
    for (std::size_t offset = 0; offset < text.size();)
    {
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
        characters.push_back({.codepoint = codepoint, .glyph = glyph});
    }

    // Lines: measured in atlas pixels, so the box's width is divided by the scale once.
    const float limit = options.boxWidth / scale;
    std::vector<Line> lines;
    std::size_t begin = 0;
    float pen = 0.0F;
    std::size_t lastSpace = characters.size(); // none on this line yet
    for (std::size_t i = 0; i < characters.size(); ++i)
    {
        const char32_t codepoint = characters[i].codepoint;
        if (codepoint == U'\n')
        {
            lines.push_back(trimmed(characters, begin, i));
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
                lines.push_back(trimmed(characters, begin, lastSpace));
                begin = lastSpace + 1;
            }
            else
            {
                lines.push_back(trimmed(characters, begin, i)); // a word longer than the box: broken here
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
    lines.push_back(trimmed(characters, begin, characters.size()));

    const float lineHeight = Assets::lineHeightOf(font) * scale * options.lineSpacing;
    const float textHeight = static_cast<float>(lines.size() - 1) * lineHeight + (font.ascent - font.descent) * scale;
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
    for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex)
    {
        const Line& line = lines[lineIndex];
        const float width = widthOf(font, characters, line.begin, line.end) * scale;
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
        const float baseline = top + font.ascent * scale + static_cast<float>(lineIndex) * lineHeight;
        float penX = 0.0F; // atlas pixels from the line's start
        for (std::size_t i = line.begin; i < line.end; ++i)
        {
            penX +=
                i > line.begin ? Assets::kerningOf(font, characters[i - 1].codepoint, characters[i].codepoint) : 0.0F;
            const Assets::FontGlyph* glyph = characters[i].glyph;
            if (glyph == nullptr)
            {
                continue;
            }
            if (glyph->width != 0 && glyph->height != 0)
            {
                out.glyphs.push_back({.x = x + (penX + glyph->offsetX) * scale,
                                      .y = baseline + glyph->offsetY * scale,
                                      .width = static_cast<float>(glyph->width) * scale,
                                      .height = static_cast<float>(glyph->height) * scale,
                                      .u0 = static_cast<float>(glyph->x) / atlasWidth,
                                      .v0 = static_cast<float>(glyph->y) / atlasHeight,
                                      .u1 = static_cast<float>(glyph->x + glyph->width) / atlasWidth,
                                      .v1 = static_cast<float>(glyph->y + glyph->height) / atlasHeight});
            }
            penX += glyph->advance;
        }
    }
    out.height = textHeight;
    out.lines = static_cast<std::uint32_t>(lines.size());
}
} // namespace Meow2::GameUi
