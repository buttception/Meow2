/// @file
/// @brief Rich-text tags (UiRichText.h).

#include <Meow2/GameUi/UiRichText.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <utility>

namespace Meow2::GameUi
{
namespace
{
/// @brief A named colour, in sRGB as TextMeshPro defines them.
struct NamedColor
{
    std::string_view name;
    std::uint32_t rgb;
};

constexpr std::array<NamedColor, 13> c_namedColors{{{"black", 0x000000},
                                                    {"blue", 0x0000FF},
                                                    {"cyan", 0x00FFFF},
                                                    {"gray", 0x808080},
                                                    {"green", 0x00FF00},
                                                    {"grey", 0x808080},
                                                    {"magenta", 0xFF00FF},
                                                    {"orange", 0xFF8000},
                                                    {"purple", 0xA020F0},
                                                    {"red", 0xFF0000},
                                                    {"white", 0xFFFFFF},
                                                    {"yellow", 0xFFFF00},
                                                    {"lightblue", 0xADD8E6}}};

/// @brief Whether two styles look the same (Math::Color has no ==).
bool sameStyle(const UiTextStyle& a, const UiTextStyle& b) noexcept
{
    return a.color.r == b.color.r && a.color.g == b.color.g && a.color.b == b.color.b && a.color.a == b.color.a &&
           a.size == b.size && a.bold == b.bold && a.italic == b.italic && a.underline == b.underline &&
           a.strikethrough == b.strikethrough;
}

bool equalsIgnoringCase(std::string_view a, std::string_view b) noexcept
{
    return a.size() == b.size() &&
           std::equal(
               a.begin(), a.end(), b.begin(), [](char x, char y)
               { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

int hexValue(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

/// @brief Reads hex digits as one number; nothing when any isn't hex.
std::optional<std::uint32_t> readHex(std::string_view digits) noexcept
{
    std::uint32_t value = 0;
    for (const char c : digits)
    {
        const int digit = hexValue(c);
        if (digit < 0)
        {
            return std::nullopt;
        }
        value = (value << 4) | static_cast<std::uint32_t>(digit);
    }
    return value;
}

/// @brief A colour value: sRGB 0..255 channels, alpha only when given.
struct TagColor
{
    Math::Color8 color{};
    bool hasAlpha = false;
};

std::optional<TagColor> parseColor(std::string_view value) noexcept
{
    if (!value.empty() && value[0] == '#')
    {
        const std::string_view digits = value.substr(1);
        const std::optional<std::uint32_t> hex = readHex(digits);
        if (!hex)
        {
            return std::nullopt;
        }
        const auto channel = [&](int shift)
        {
            return static_cast<std::uint8_t>((*hex >> shift) & 0xFFU);
        };
        switch (digits.size())
        {
            case 3: // #rgb: each digit doubled
            {
                const auto doubled = [&](int shift)
                {
                    return static_cast<std::uint8_t>(((*hex >> shift) & 0xFU) * 0x11U);
                };
                return TagColor{{doubled(8), doubled(4), doubled(0), 255}, false};
            }
            case 6:
                return TagColor{{channel(16), channel(8), channel(0), 255}, false};
            case 8:
                return TagColor{{channel(24), channel(16), channel(8), channel(0)}, true};
            default:
                return std::nullopt;
        }
    }
    for (const NamedColor& named : c_namedColors)
    {
        if (equalsIgnoringCase(value, named.name))
        {
            return TagColor{{static_cast<std::uint8_t>(named.rgb >> 16), static_cast<std::uint8_t>(named.rgb >> 8),
                             static_cast<std::uint8_t>(named.rgb), 255},
                            false};
        }
    }
    return std::nullopt;
}

/// @brief Reads a size value against the current size: `24`, `150%`, `+4`, `-4`. Nothing when it isn't one, or
///        isn't above 0.
std::optional<float> parseSize(std::string_view value, float current) noexcept
{
    if (value.empty())
    {
        return std::nullopt;
    }
    const bool percent = value.back() == '%';
    if (percent)
    {
        value.remove_suffix(1);
    }
    const char sign = value[0] == '+' || value[0] == '-' ? value[0] : '\0';
    if (sign == '+')
    {
        value.remove_prefix(1); // from_chars takes '-' but not '+'
    }
    float number = 0.0F;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc{} || end != value.data() + value.size())
    {
        return std::nullopt;
    }
    float size = number;
    if (percent)
    {
        size = current * number / 100.0F;
    }
    else if (sign != '\0')
    {
        size = current + number;
    }
    if (!(size > 0.0F))
    {
        return std::nullopt;
    }
    return size;
}

/// @brief The parser's state: style stacks for the tags that hold a value, nesting counts for the others.
class RichTextParser
{
public:
    RichTextParser(const UiTextStyle& base, UiRichText& out)
        : m_base(base)
        , m_out(out)
    {
    }

    void parse(std::string_view text)
    {
        m_out.plain.clear();
        m_out.runs.clear();
        m_out.runs.push_back({.begin = 0, .style = m_base});
        std::size_t i = 0;
        while (i < text.size())
        {
            if (text[i] == '<')
            {
                const std::size_t close = text.find('>', i + 1);
                if (close != std::string_view::npos)
                {
                    const std::string_view tag = text.substr(i + 1, close - i - 1);
                    if (m_noParse)
                    {
                        if (equalsIgnoringCase(tag, "/noparse"))
                        {
                            m_noParse = false;
                            i = close + 1;
                            continue;
                        }
                    }
                    else if (apply(tag))
                    {
                        i = close + 1;
                        continue;
                    }
                }
            }
            m_out.plain.push_back(text[i]);
            ++i;
        }
        // A run that starts at the end has nothing in it (a tag closed last); drop it, but keep at least one.
        while (m_out.runs.size() > 1 && m_out.runs.back().begin >= m_out.plain.size())
        {
            m_out.runs.pop_back();
        }
    }

private:
    /// @brief Applies one tag's text (between `<` and `>`); false when it isn't a tag we know, so it's drawn.
    bool apply(std::string_view tag)
    {
        const bool closing = !tag.empty() && tag[0] == '/';
        if (closing)
        {
            tag.remove_prefix(1);
        }
        std::string_view name = tag;
        std::string_view value;
        if (const std::size_t equals = tag.find('='); equals != std::string_view::npos)
        {
            name = tag.substr(0, equals);
            value = tag.substr(equals + 1);
            if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            {
                value = value.substr(1, value.size() - 2);
            }
        }
        if (closing && !value.empty())
        {
            return false;
        }
        UiTextStyle style = current();
        if (equalsIgnoringCase(name, "noparse") && value.empty())
        {
            if (closing)
            {
                return true; // a stray </noparse> outside one: nothing to undo
            }
            m_noParse = true;
            return true;
        }
        if (equalsIgnoringCase(name, "br") && value.empty() && !closing)
        {
            m_out.plain.push_back('\n');
            return true;
        }
        if (equalsIgnoringCase(name, "color"))
        {
            if (closing)
            {
                pop(m_colors);
                style.color = m_colors.empty() ? m_base.color : m_colors.back();
                return push(style);
            }
            const std::optional<TagColor> color = parseColor(value);
            if (!color)
            {
                return false;
            }
            const Math::Color linear = Math::toLinear(color->color);
            style.color = {linear.r, linear.g, linear.b, color->hasAlpha ? linear.a * m_base.color.a : style.color.a};
            m_colors.push_back(style.color);
            return push(style);
        }
        if (equalsIgnoringCase(name, "alpha"))
        {
            if (closing)
            {
                style.color.a = m_colors.empty() ? m_base.color.a : m_colors.back().a;
                return push(style);
            }
            if (value.size() != 3 || value[0] != '#')
            {
                return false;
            }
            const std::optional<std::uint32_t> alpha = readHex(value.substr(1));
            if (!alpha)
            {
                return false;
            }
            style.color.a = static_cast<float>(*alpha) / 255.0F * m_base.color.a;
            return push(style);
        }
        if (equalsIgnoringCase(name, "size"))
        {
            if (closing)
            {
                pop(m_sizes);
                style.size = m_sizes.empty() ? m_base.size : m_sizes.back();
                return push(style);
            }
            const std::optional<float> size = parseSize(value, style.size);
            if (!size)
            {
                return false;
            }
            style.size = *size;
            m_sizes.push_back(*size);
            return push(style);
        }
        if (!value.empty())
        {
            return false;
        }
        int* count = nullptr;
        if (equalsIgnoringCase(name, "b"))
        {
            count = &m_bold;
        }
        else if (equalsIgnoringCase(name, "i"))
        {
            count = &m_italic;
        }
        else if (equalsIgnoringCase(name, "u"))
        {
            count = &m_underline;
        }
        else if (equalsIgnoringCase(name, "s"))
        {
            count = &m_strike;
        }
        if (count == nullptr)
        {
            return false;
        }
        *count = closing ? std::max(0, *count - 1) : *count + 1;
        style.bold = m_base.bold || m_bold > 0;
        style.italic = m_base.italic || m_italic > 0;
        style.underline = m_base.underline || m_underline > 0;
        style.strikethrough = m_base.strikethrough || m_strike > 0;
        return push(style);
    }

    template <typename T>
    static void pop(std::vector<T>& stack)
    {
        if (!stack.empty())
        {
            stack.pop_back();
        }
    }

    [[nodiscard]] const UiTextStyle& current() const noexcept
    {
        return m_out.runs.back().style;
    }

    /// @brief Starts a run with @p style where the plain text is now (or restyles an empty run). Always true.
    bool push(const UiTextStyle& style)
    {
        UiTextRun& last = m_out.runs.back();
        if (last.begin == m_out.plain.size())
        {
            last.style = style; // nothing was written with the last style yet
            if (m_out.runs.size() > 1 && sameStyle(m_out.runs[m_out.runs.size() - 2].style, style))
            {
                m_out.runs.pop_back(); // back to what the run before had: one run again
            }
            return true;
        }
        if (!sameStyle(last.style, style))
        {
            m_out.runs.push_back({.begin = m_out.plain.size(), .style = style});
        }
        return true;
    }

    const UiTextStyle& m_base;
    UiRichText& m_out;
    std::vector<Math::Color> m_colors;
    std::vector<float> m_sizes;
    int m_bold = 0;
    int m_italic = 0;
    int m_underline = 0;
    int m_strike = 0;
    bool m_noParse = false;
};
} // namespace

void parseRichText(std::string_view text, const UiTextStyle& base, UiRichText& out)
{
    RichTextParser{base, out}.parse(text);
}

const UiTextStyle& styleAt(const UiRichText& text, std::size_t offset) noexcept
{
    const auto it = std::upper_bound(text.runs.begin(), text.runs.end(), offset,
                                     [](std::size_t value, const UiTextRun& run) { return value < run.begin; });
    return it == text.runs.begin() ? text.runs.front().style : std::prev(it)->style;
}

std::size_t plainOffset(std::string_view text, std::size_t offset)
{
    UiRichText parsed;
    parseRichText(text.substr(0, std::min(offset, text.size())), {}, parsed);
    return parsed.plain.size();
}

std::string stripRichText(std::string_view text)
{
    UiRichText parsed;
    parseRichText(text, {}, parsed);
    return std::move(parsed.plain);
}
} // namespace Meow2::GameUi
