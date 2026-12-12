/// @file
/// @brief Tests for fonts: cooking a TrueType file into a distance-field atlas, kerning and the `?` fallback, and the
///        `.m2font` file. The font is the bundled Barlow Semi Condensed (MEOW2_TEST_FONT).

#include <Meow2/Assets/Font/Font.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Assets;

/// @brief The test font's bytes.
std::vector<std::byte> testFont()
{
    std::ifstream file{MEOW2_TEST_FONT, std::ios::binary};
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(chars.size());
    for (std::size_t i = 0; i < chars.size(); ++i)
    {
        bytes[i] = static_cast<std::byte>(chars[i]);
    }
    return bytes;
}

/// @brief The test font cooked with small settings (quick).
const FontData& cooked()
{
    // Cooked once for the whole suite: the tests only read it.
    static const FontData c_font = []
    {
        Result<FontData> font = cookFont(testFont(), FontSettings{.sdfSize = 24.0F, .spread = 4.0F}, "Barlow.ttf");
        return font ? *font : FontData{};
    }();
    return c_font;
}
} // namespace

// T1: printable ASCII has glyphs with sizes and advances, and the atlas holds inside and outside distances.
TEST(FontCook, SdfAtlas)
{
    const FontData& font = cooked();
    ASSERT_FALSE(font.glyphs.empty()) << "the test font didn't cook";
    EXPECT_FALSE(font.family.empty());
    EXPECT_FLOAT_EQ(font.sdfSize, 24.0F);
    EXPECT_GT(font.ascent, 0.0F);
    EXPECT_LT(font.descent, 0.0F);
    ASSERT_EQ(font.atlas.size(), static_cast<std::size_t>(font.atlasWidth) * font.atlasHeight);
    for (char32_t c = U'!'; c <= U'~'; ++c)
    {
        const FontGlyph* glyph = findGlyph(font, c);
        ASSERT_NE(glyph, nullptr) << static_cast<char>(c);
        EXPECT_GT(glyph->width, 0) << static_cast<char>(c);
        EXPECT_GT(glyph->height, 0) << static_cast<char>(c);
        EXPECT_GT(glyph->advance, 0.0F) << static_cast<char>(c);
        EXPECT_LE(glyph->x + glyph->width, font.atlasWidth);
        EXPECT_LE(glyph->y + glyph->height, font.atlasHeight);
    }
    const FontGlyph* space = findGlyph(font, U' ');
    ASSERT_NE(space, nullptr);
    EXPECT_EQ(space->width, 0) << "a space has nothing to draw";
    EXPECT_GT(space->advance, 0.0F);
    EXPECT_TRUE(std::ranges::is_sorted(font.glyphs, {}, &FontGlyph::codepoint));

    // The middle of an 'l' is inside the outline (> 128), its image's corner outside.
    const FontGlyph* l = findGlyph(font, U'l');
    const auto at = [&](std::uint32_t x, std::uint32_t y)
    {
        return font.atlas[y * font.atlasWidth + x];
    };
    EXPECT_GT(at(l->x + l->width / 2U, l->y + l->height / 2U), 128);
    EXPECT_LT(at(l->x, l->y), 128);
    EXPECT_GT(lineHeightOf(font), font.ascent - font.descent - 1e-3F);
}

// T2: kerned pairs report their kerning, other pairs none; a character the font lacks isn't cooked (text shows '?').
TEST(FontCook, Kerning)
{
    const FontData& font = cooked();
    ASSERT_FALSE(font.kerning.empty()) << "Barlow kerns pairs such as AV";
    for (const FontKerning& pair : font.kerning)
    {
        EXPECT_NE(pair.amount, 0.0F) << "pairs that don't change spacing are left out";
        EXPECT_FLOAT_EQ(kerningOf(font, pair.first, pair.second), pair.amount);
    }
    EXPECT_LT(kerningOf(font, U'A', U'V'), 0.0F) << "A and V move closer";
    EXPECT_FLOAT_EQ(kerningOf(font, U'l', U'l'), 0.0F);
    EXPECT_NE(findGlyph(font, U'?'), nullptr);
    EXPECT_EQ(findGlyph(font, U'\x4E2D'), nullptr) << "no CJK in Barlow, and not asked for";

    // Extra characters come only when asked for, and only if the font has them.
    const std::vector<char32_t> characters = fontCharacters(FontSettings{.characters = "\xE2\x82\xAC\xE2\x82\xAC"});
    EXPECT_EQ(std::ranges::count(characters, U'\x20AC'), 1) << "the euro sign once";
    EXPECT_EQ(characters.front(), U' ');

    EXPECT_FALSE(cookFont({}, FontSettings{}, "empty.ttf")) << "not a font";
}

// T3: a cooked font round-trips through `.m2font`; a damaged or foreign file is an error.
TEST(FontFile, RoundTrip)
{
    const FontData& font = cooked();
    ASSERT_FALSE(font.glyphs.empty());
    const std::vector<std::byte> bytes = encodeM2Font(font);
    const Result<FontData> read = decodeM2Font(bytes);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read, font);

    std::vector<std::byte> truncated(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() / 2));
    EXPECT_FALSE(decodeM2Font(truncated)) << "cut short";
    std::vector<std::byte> foreign = bytes;
    foreign[0] = std::byte{'X'};
    EXPECT_FALSE(decodeM2Font(foreign)) << "not a .m2font";
    std::vector<std::byte> newer = bytes;
    newer[4] = std::byte{99}; // the version after the magic
    EXPECT_FALSE(decodeM2Font(newer)) << "a version this build doesn't know";
}
