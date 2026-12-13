/// @file
/// @brief Tests for the UTF-8 helpers.

#include <Meow2/Core/Text/Utf8.h>

#include <gtest/gtest.h>

#include <string>

using namespace Meow2::Text;

// Decoding and encoding round-trip every length; invalid bytes become U+FFFD one byte at a time.
TEST(Utf8, DecodeEncode)
{
    const std::u32string codepoints{U'A', 0xE9, 0x732B, 0x1F431};
    std::string text;
    for (const char32_t c : codepoints)
    {
        appendUtf8(c, text);
    }
    EXPECT_EQ(text, "A\xC3\xA9\xE7\x8C\xAB\xF0\x9F\x90\xB1");
    EXPECT_EQ(utf8Length(text), 4U);
    std::size_t offset = 0;
    for (const char32_t c : codepoints)
    {
        EXPECT_EQ(decodeUtf8(text, offset), c);
    }
    EXPECT_EQ(offset, text.size());

    // Stepping back lands on each code point's first byte.
    EXPECT_EQ(previousUtf8(text, text.size()), 6U);
    EXPECT_EQ(previousUtf8(text, 6), 3U);
    EXPECT_EQ(previousUtf8(text, 3), 1U);
    EXPECT_EQ(previousUtf8(text, 1), 0U);
    EXPECT_EQ(previousUtf8(text, 0), 0U);

    const std::string broken{"\x80\xC3"};
    offset = 0;
    EXPECT_EQ(decodeUtf8(broken, offset), c_replacementCharacter);
    EXPECT_EQ(offset, 1U);
    EXPECT_EQ(decodeUtf8(broken, offset), c_replacementCharacter);
    EXPECT_EQ(previousUtf8(broken, 2), 1U);
    offset = 0;
    EXPECT_EQ(decodeUtf8("\xC0\x80", offset), c_replacementCharacter) << "overlong";
    std::string surrogate;
    appendUtf8(0xD800, surrogate);
    EXPECT_EQ(surrogate, "\xEF\xBF\xBD");
}

// Simple case mapping for the ranges case-insensitive regexes use.
TEST(Utf8, CaseMapping)
{
    EXPECT_EQ(toLower(U'Q'), U'q');
    EXPECT_EQ(toUpper(U'q'), U'Q');
    EXPECT_EQ(toLower(0xC9), 0xE9U); // É é
    EXPECT_EQ(toUpper(0xE9), 0xC9U);
    EXPECT_EQ(toLower(0xD7), 0xD7U);   // × has no case
    EXPECT_EQ(toLower(0x100), 0x101U); // Ā ā
    EXPECT_EQ(toLower(0x139), 0x13AU); // Ĺ ĺ: pairs start on an odd code point here
    EXPECT_EQ(toUpper(0x13A), 0x139U);
    EXPECT_EQ(toLower(0x178), 0xFFU); // Ÿ ÿ
    EXPECT_EQ(toUpper(0xFF), 0x178U);
    EXPECT_EQ(toLower(0x3A3), 0x3C3U); // Σ σ
    EXPECT_EQ(toLower(0x401), 0x451U); // Ё ё
    EXPECT_EQ(toUpper(0x43A), 0x41AU); // к К
    EXPECT_EQ(toLower(0x732B), 0x732BU);
}
