/// @file
/// @brief UTF-8 helpers.

#include <Meow2/Core/Text/Utf8.h>

#include <array>

namespace Meow2::Text
{
char32_t decodeUtf8(std::string_view text, std::size_t& offset) noexcept
{
    const auto lead = static_cast<unsigned char>(text[offset]);
    std::size_t length = 0;
    char32_t codepoint = 0;
    if (lead < 0x80)
    {
        ++offset;
        return lead;
    }
    if ((lead & 0xE0U) == 0xC0U)
    {
        length = 2;
        codepoint = lead & 0x1FU;
    }
    else if ((lead & 0xF0U) == 0xE0U)
    {
        length = 3;
        codepoint = lead & 0x0FU;
    }
    else if ((lead & 0xF8U) == 0xF0U)
    {
        length = 4;
        codepoint = lead & 0x07U;
    }
    else
    {
        ++offset; // a continuation byte or 0xF8..0xFF where a character should start
        return c_replacementCharacter;
    }
    if (offset + length > text.size())
    {
        ++offset;
        return c_replacementCharacter;
    }
    for (std::size_t i = 1; i < length; ++i)
    {
        const auto next = static_cast<unsigned char>(text[offset + i]);
        if ((next & 0xC0U) != 0x80U)
        {
            ++offset;
            return c_replacementCharacter;
        }
        codepoint = (codepoint << 6) | (next & 0x3FU);
    }
    // Overlong forms, surrogates and values past U+10FFFF aren't characters.
    constexpr std::array<char32_t, 5> c_smallest{0, 0, 0x80, 0x800, 0x10000};
    if (codepoint < c_smallest[length] || (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF)
    {
        ++offset;
        return c_replacementCharacter;
    }
    offset += length;
    return codepoint;
}

std::size_t previousUtf8(std::string_view text, std::size_t offset) noexcept
{
    if (offset == 0)
    {
        return 0;
    }
    // Step back over at most three continuation bytes to a lead byte, then check that decoding from it really ends
    // at offset; otherwise the byte just before offset stood alone (decodeUtf8 reads it as one replacement).
    std::size_t start = offset - 1;
    for (int i = 0; i < 3 && start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0U) == 0x80U; ++i)
    {
        --start;
    }
    std::size_t end = start;
    (void)decodeUtf8(text, end);
    return end == offset ? start : offset - 1;
}

void appendUtf8(char32_t codepoint, std::string& out)
{
    if ((codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF)
    {
        codepoint = c_replacementCharacter;
    }
    if (codepoint < 0x80)
    {
        out.push_back(static_cast<char>(codepoint));
    }
    else if (codepoint < 0x800)
    {
        out.push_back(static_cast<char>(0xC0U | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    }
    else if (codepoint < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0U | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0U | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 12) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((codepoint >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    }
}

std::size_t utf8Length(std::string_view text) noexcept
{
    std::size_t count = 0;
    for (std::size_t offset = 0; offset < text.size(); ++count)
    {
        (void)decodeUtf8(text, offset);
    }
    return count;
}

char32_t toLower(char32_t c) noexcept
{
    if (c >= U'A' && c <= U'Z')
    {
        return c + 32;
    }
    if (c < 0xC0)
    {
        return c;
    }
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F))
    {
        return c + 32; // Latin-1, Greek and Cyrillic capitals sit 32 below their small letters
    }
    if (c >= 0x400 && c <= 0x40F)
    {
        return c + 80; // Cyrillic Ѐ..Џ
    }
    if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F)
    {
        // Latin Extended-A pairs capital and small letters; the pairs start on an even code point up to U+0137 and
        // on an odd one from U+0139 to U+0148, then on an even one again (U+014A..U+0177), then odd (U+0179..).
        const bool evenCapitals = c < 0x138 || (c >= 0x14A && c <= 0x177);
        const bool isCapital = evenCapitals ? (c % 2 == 0) : (c % 2 == 1);
        if (c == 0x178)
        {
            return 0xFF; // Ÿ
        }
        return isCapital ? c + 1 : c;
    }
    return c;
}

char32_t toUpper(char32_t c) noexcept
{
    if (c >= U'a' && c <= U'z')
    {
        return c - 32;
    }
    if (c < 0xE0)
    {
        return c;
    }
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3CB && c != 0x3C2) || (c >= 0x430 && c <= 0x44F))
    {
        return c - 32;
    }
    if (c == 0xFF)
    {
        return 0x178;
    }
    if (c >= 0x450 && c <= 0x45F)
    {
        return c - 80;
    }
    if (c >= 0x101 && c <= 0x17E && c != 0x131 && c != 0x138 && c != 0x149)
    {
        const char32_t capital = c - 1;
        return toLower(capital) == c ? capital : c;
    }
    return c;
}
} // namespace Meow2::Text
