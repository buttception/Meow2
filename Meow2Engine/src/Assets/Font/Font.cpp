/// @file
/// @brief Font cooking through stb_truetype, the `.m2font` file and font import settings (Font.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <stb_truetype.h>
#include <toml++/toml.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <sstream>

namespace Meow2::Assets
{
namespace
{
/// @brief The table the settings live in.
constexpr std::string_view c_table = "font";
/// @brief The first four bytes of every `.m2font` file.
constexpr std::array<char, 4> c_magic{'M', '2', 'F', 'N'};
/// @brief Version of the `.m2font` layout.
constexpr std::uint32_t c_fileVersion = 1;
/// @brief The widest and tallest atlas cooking may make, pixels.
constexpr std::uint32_t c_maxAtlasSize = 4096;
/// @brief Empty pixels between glyphs in the atlas, so bilinear filtering never reads a neighbour.
constexpr std::uint32_t c_glyphGap = 1;
/// @brief The allowed FontSettings::sdfSize range.
constexpr float c_minSdfSize = 16.0F;
constexpr float c_maxSdfSize = 128.0F; ///< @copydoc c_minSdfSize
/// @brief The allowed FontSettings::spread range.
constexpr float c_minSpread = 2.0F;
constexpr float c_maxSpread = 32.0F; ///< @copydoc c_minSpread
/// @brief The character drawn for one the font wasn't cooked with.
constexpr char32_t c_missing = U'?';
/// @brief Unicode's replacement character, for malformed UTF-8.
constexpr char32_t c_replacement = 0xFFFD;

/// @brief The `.meta` record of a font asset.
Result<AssetRecord> fontRecord(const AssetManager& assets, AssetId id)
{
    std::optional<AssetRecord> record = assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no font {}", id.uuid().toString()));
    }
    return *record;
}

/// @brief Appends a value's bytes.
template <class T>
void write(std::vector<std::byte>& out, const T& value)
{
    const auto* bytes = reinterpret_cast<const std::byte*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

/// @brief Reads values from the front of a byte span, failing instead of reading past its end.
class Reader
{
public:
    /// @brief Reads from `bytes`, which must outlive the reader.
    explicit Reader(std::span<const std::byte> bytes)
        : m_bytes(bytes)
    {
    }

    /// @brief Reads one value; false when too few bytes are left.
    template <class T>
    bool read(T& value)
    {
        if (m_bytes.size() < sizeof(T))
        {
            return false;
        }
        std::memcpy(&value, m_bytes.data(), sizeof(T));
        m_bytes = m_bytes.subspan(sizeof(T));
        return true;
    }

    /// @brief Takes the next `count` bytes; nullopt when too few are left.
    std::optional<std::span<const std::byte>> take(std::uint64_t count)
    {
        if (m_bytes.size() < count)
        {
            return std::nullopt;
        }
        std::span<const std::byte> taken = m_bytes.first(static_cast<std::size_t>(count));
        m_bytes = m_bytes.subspan(static_cast<std::size_t>(count));
        return taken;
    }

    /// @brief Whether every byte has been read.
    [[nodiscard]] bool empty() const noexcept
    {
        return m_bytes.empty();
    }

private:
    std::span<const std::byte> m_bytes; ///< What's left.
};

/// @brief A float setting from the table, checked against its range.
Result<void> readFloat(const toml::table& table, std::string_view key, float minimum, float maximum, float& value,
                       std::string_view path)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return {};
    }
    const std::optional<double> number = node->value<double>(); // integers too
    if (!number || *number < static_cast<double>(minimum) || *number > static_cast<double>(maximum))
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: {}.{}: expected a number from {} to {}", path, c_table, key, minimum, maximum));
    }
    value = static_cast<float>(*number);
    return {};
}

/// @brief A glyph's distance field before packing.
struct GlyphImage
{
    FontGlyph glyph{};                ///< Its metrics; x and y filled in by packing.
    std::vector<std::uint8_t> pixels; ///< `width × height` distances.
};

/// @brief Places the glyphs in rows ("shelves"), tallest first, in an atlas `width` pixels wide.
/// @return The atlas height, or nullopt when it would be taller than c_maxAtlasSize.
std::optional<std::uint32_t> packShelves(std::vector<GlyphImage*>& byHeight, std::uint32_t width)
{
    std::uint32_t x = c_glyphGap;
    std::uint32_t y = c_glyphGap;
    std::uint32_t shelfHeight = 0;
    for (GlyphImage* image : byHeight)
    {
        FontGlyph& glyph = image->glyph;
        if (glyph.width == 0)
        {
            continue;
        }
        if (glyph.width + 2 * c_glyphGap > width)
        {
            return std::nullopt;
        }
        if (x + glyph.width + c_glyphGap > width)
        {
            x = c_glyphGap;
            y += shelfHeight + c_glyphGap;
            shelfHeight = 0;
        }
        glyph.x = static_cast<std::uint16_t>(x);
        glyph.y = static_cast<std::uint16_t>(y);
        x += glyph.width + c_glyphGap;
        shelfHeight = std::max<std::uint32_t>(shelfHeight, glyph.height);
    }
    const std::uint32_t height = y + shelfHeight + c_glyphGap;
    if (height > c_maxAtlasSize)
    {
        return std::nullopt;
    }
    return height;
}

/// @brief The font's family name (name ID 1) from its Windows Unicode name record, or `fallback`.
std::string familyName(const stbtt_fontinfo& info, std::string_view fallback)
{
    int length = 0;
    // Platform 3 (Microsoft), encoding 1 (Unicode BMP), language 0x409 (English, US): UTF-16 big-endian.
    const char* name = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MICROSOFT, STBTT_MS_EID_UNICODE_BMP,
                                               STBTT_MS_LANG_ENGLISH, 1);
    if (name == nullptr || length < 2)
    {
        return std::string{fallback};
    }
    std::string family;
    for (int i = 0; i + 1 < length; i += 2)
    {
        const auto unit =
            static_cast<char32_t>((static_cast<unsigned char>(name[i]) << 8) | static_cast<unsigned char>(name[i + 1]));
        // Names outside ASCII are rare; show them as '?' rather than carry a UTF-16 → UTF-8 encoder for them.
        family.push_back(unit < 0x80 ? static_cast<char>(unit) : '?');
    }
    return family;
}
} // namespace

bool isFontExtension(std::string_view extension) noexcept
{
    return std::ranges::any_of(
        c_fontExtensions,
        [extension](std::string_view known)
        {
            return std::ranges::equal(
                extension, known, [](char a, char b)
                { return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b); });
        });
}

Result<FontSettings> parseFontSettings(std::string_view metaText, std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    FontSettings settings;
    const toml::table* table = parsed.table()[c_table].as_table();
    if (table == nullptr)
    {
        return settings; // never configured: the defaults
    }
    if (Result<void> read = readFloat(*table, "sdfSize", c_minSdfSize, c_maxSdfSize, settings.sdfSize, path); !read)
    {
        return Unexpected<Error>{read.error()};
    }
    if (Result<void> read = readFloat(*table, "spread", c_minSpread, c_maxSpread, settings.spread, path); !read)
    {
        return Unexpected<Error>{read.error()};
    }
    if (const toml::node* characters = table->get("characters"))
    {
        const std::optional<std::string> text = characters->value_exact<std::string>();
        if (!text)
        {
            return fail(ErrorCode::ParseError, std::format("{}: {}.characters: expected a string", path, c_table));
        }
        settings.characters = *text;
    }
    return settings;
}

Result<std::string> withFontSettings(std::string_view metaText, const FontSettings& settings, std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    toml::table table = std::move(parsed.table());
    toml::table font;
    font.insert("sdfSize", static_cast<double>(settings.sdfSize));
    font.insert("spread", static_cast<double>(settings.spread));
    font.insert("characters", settings.characters);
    table.insert_or_assign(c_table, std::move(font));
    // toml++ writes keys in its own sorted layout, the same every time (as SoundSettings does).
    std::ostringstream out;
    out << table << '\n';
    return out.str();
}

Result<FontSettings> readFontSettings(const AssetManager& assets, AssetId id)
{
    Result<AssetRecord> record = fontRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return parseFontSettings(*text, record->metaPath);
}

Result<void> writeFontSettings(const AssetManager& assets, AssetId id, const FontSettings& settings)
{
    Result<AssetRecord> record = fontRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    Result<std::string> updated = withFontSettings(*text, settings, record->metaPath);
    if (!updated)
    {
        return Unexpected<Error>{updated.error()};
    }
    return assets.files().writeText(record->metaPath, *updated);
}

char32_t nextCodepoint(std::string_view text, std::size_t& offset) noexcept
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
        return c_replacement;
    }
    if (offset + length > text.size())
    {
        ++offset;
        return c_replacement;
    }
    for (std::size_t i = 1; i < length; ++i)
    {
        const auto next = static_cast<unsigned char>(text[offset + i]);
        if ((next & 0xC0U) != 0x80U)
        {
            ++offset;
            return c_replacement;
        }
        codepoint = (codepoint << 6) | (next & 0x3FU);
    }
    // Overlong forms, surrogates and values past U+10FFFF aren't characters.
    constexpr std::array<char32_t, 5> c_smallest{0, 0, 0x80, 0x800, 0x10000};
    if (codepoint < c_smallest[length] || (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF)
    {
        ++offset;
        return c_replacement;
    }
    offset += length;
    return codepoint;
}

const FontGlyph* findGlyph(const FontData& font, char32_t codepoint) noexcept
{
    const auto found = std::ranges::lower_bound(font.glyphs, codepoint, {}, &FontGlyph::codepoint);
    return found != font.glyphs.end() && found->codepoint == codepoint ? &*found : nullptr;
}

float kerningOf(const FontData& font, char32_t first, char32_t second) noexcept
{
    const auto found = std::ranges::lower_bound(font.kerning, std::pair{first, second}, {}, [](const FontKerning& pair)
                                                { return std::pair{pair.first, pair.second}; });
    return found != font.kerning.end() && found->first == first && found->second == second ? found->amount : 0.0F;
}

float lineHeightOf(const FontData& font) noexcept
{
    return font.ascent - font.descent + font.lineGap;
}

std::vector<char32_t> fontCharacters(const FontSettings& settings)
{
    std::vector<char32_t> characters;
    characters.reserve(95 + 96 + settings.characters.size());
    for (char32_t c = 32; c <= 126; ++c)
    {
        characters.push_back(c);
    }
    for (char32_t c = 160; c <= 255; ++c)
    {
        characters.push_back(c);
    }
    for (std::size_t offset = 0; offset < settings.characters.size();)
    {
        const char32_t c = nextCodepoint(settings.characters, offset);
        if (c >= 32 && c != c_replacement) // control characters are never drawn
        {
            characters.push_back(c);
        }
    }
    std::ranges::sort(characters);
    const auto duplicates = std::ranges::unique(characters);
    characters.erase(duplicates.begin(), duplicates.end());
    return characters;
}

Result<FontData> cookFont(std::span<const std::byte> fontFile, const FontSettings& settings, std::string_view name)
{
    Memory::MemTagScope tag{Memory::MemTag::Assets};
    const auto* data = reinterpret_cast<const unsigned char*>(fontFile.data());
    // stb_truetype trusts the file's offsets; a file too short for its header tables is refused before it reads them.
    const int offset = fontFile.size() >= 12 ? stbtt_GetFontOffsetForIndex(data, 0) : -1;
    stbtt_fontinfo info{};
    if (offset < 0 || stbtt_InitFont(&info, data, offset) == 0)
    {
        return fail(ErrorCode::ParseError, std::format("{}: not a TrueType or OpenType font", name));
    }

    FontData font;
    font.family = familyName(info, name);
    font.sdfSize = settings.sdfSize;
    font.spread = settings.spread;
    const float scale = stbtt_ScaleForPixelHeight(&info, settings.sdfSize);
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
    font.ascent = static_cast<float>(ascent) * scale;
    font.descent = static_cast<float>(descent) * scale;
    font.lineGap = static_cast<float>(lineGap) * scale;

    // The distance field: 128 on the outline, changing by 128 / spread per pixel, with `spread` pixels of room around
    // each glyph so the field fades out before its image's edge.
    const int padding = static_cast<int>(std::ceil(settings.spread));
    const float pixelDistScale = 128.0F / settings.spread;
    std::vector<GlyphImage> images;
    std::vector<int> glyphIndices;
    for (const char32_t codepoint : fontCharacters(settings))
    {
        const int index = stbtt_FindGlyphIndex(&info, static_cast<int>(codepoint));
        if (index == 0 && codepoint != c_missing)
        {
            continue; // the font hasn't got it: text shows '?' instead
        }
        int advance = 0;
        int leftBearing = 0;
        stbtt_GetGlyphHMetrics(&info, index, &advance, &leftBearing);
        GlyphImage image{.glyph = {.codepoint = codepoint, .advance = static_cast<float>(advance) * scale},
                         .pixels = {}};
        int width = 0;
        int height = 0;
        int xOffset = 0;
        int yOffset = 0;
        unsigned char* sdf =
            stbtt_GetGlyphSDF(&info, scale, index, padding, 128, pixelDistScale, &width, &height, &xOffset, &yOffset);
        if (sdf != nullptr)
        {
            const std::unique_ptr<unsigned char, void (*)(unsigned char*)> owned{sdf, [](unsigned char* bitmap)
                                                                                 {
                                                                                     stbtt_FreeSDF(bitmap, nullptr);
                                                                                 }};
            if (width > static_cast<int>(c_maxAtlasSize) || height > static_cast<int>(c_maxAtlasSize))
            {
                return fail(ErrorCode::InvalidArgument, std::format("{}: glyph U+{:04X} is too large for the atlas",
                                                                    name, static_cast<std::uint32_t>(codepoint)));
            }
            image.glyph.width = static_cast<std::uint16_t>(width);
            image.glyph.height = static_cast<std::uint16_t>(height);
            image.glyph.offsetX = static_cast<float>(xOffset);
            image.glyph.offsetY = static_cast<float>(yOffset);
            image.pixels.assign(sdf, sdf + static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        }
        images.push_back(std::move(image));
        glyphIndices.push_back(index);
    }

    // Pack: tallest first fills shelves evenly. Widths from 256 up, until the atlas is no taller than it is wide.
    std::vector<GlyphImage*> byHeight;
    byHeight.reserve(images.size());
    for (GlyphImage& image : images)
    {
        byHeight.push_back(&image);
    }
    std::ranges::stable_sort(byHeight, std::greater{}, [](const GlyphImage* image) { return image->glyph.height; });
    std::optional<std::uint32_t> height;
    std::uint32_t width = 256;
    for (; width <= c_maxAtlasSize; width *= 2)
    {
        height = packShelves(byHeight, width);
        if (height && *height <= width)
        {
            break;
        }
    }
    if (!height || width > c_maxAtlasSize)
    {
        return fail(ErrorCode::InvalidArgument, std::format("{}: {} glyphs at {} pixels don't fit a {}-pixel atlas",
                                                            name, images.size(), settings.sdfSize, c_maxAtlasSize));
    }
    font.atlasWidth = width;
    font.atlasHeight = *height;
    font.atlas.assign(static_cast<std::size_t>(width) * *height, 0);
    font.glyphs.reserve(images.size());
    for (const GlyphImage& image : images)
    {
        const FontGlyph& glyph = image.glyph;
        for (std::uint32_t row = 0; row < glyph.height; ++row)
        {
            std::memcpy(&font.atlas[(static_cast<std::size_t>(glyph.y) + row) * width + glyph.x],
                        &image.pixels[static_cast<std::size_t>(row) * glyph.width], glyph.width);
        }
        font.glyphs.push_back(glyph); // already in codepoint order
    }

    // Kerning for every pair: a few hundred characters make tens of thousands of lookups, a few milliseconds.
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        for (std::size_t j = 0; j < images.size(); ++j)
        {
            const int kern = stbtt_GetGlyphKernAdvance(&info, glyphIndices[i], glyphIndices[j]);
            if (kern != 0)
            {
                font.kerning.push_back({.first = images[i].glyph.codepoint,
                                        .second = images[j].glyph.codepoint,
                                        .amount = static_cast<float>(kern) * scale});
            }
        }
    }
    return font;
}

std::vector<std::byte> encodeM2Font(const FontData& font)
{
    std::vector<std::byte> out;
    out.reserve(64 + font.family.size() + font.glyphs.size() * sizeof(FontGlyph) +
                font.kerning.size() * sizeof(FontKerning) + font.atlas.size());
    write(out, c_magic);
    write(out, c_fileVersion);
    write(out, static_cast<std::uint32_t>(font.family.size()));
    const auto* family = reinterpret_cast<const std::byte*>(font.family.data());
    out.insert(out.end(), family, family + font.family.size());
    for (const float value : {font.sdfSize, font.spread, font.ascent, font.descent, font.lineGap})
    {
        write(out, value);
    }
    write(out, font.atlasWidth);
    write(out, font.atlasHeight);
    write(out, static_cast<std::uint32_t>(font.glyphs.size()));
    write(out, static_cast<std::uint32_t>(font.kerning.size()));
    // Field by field rather than whole structs, so padding bytes never reach the file.
    for (const FontGlyph& glyph : font.glyphs)
    {
        write(out, static_cast<std::uint32_t>(glyph.codepoint));
        write(out, glyph.x);
        write(out, glyph.y);
        write(out, glyph.width);
        write(out, glyph.height);
        write(out, glyph.offsetX);
        write(out, glyph.offsetY);
        write(out, glyph.advance);
    }
    for (const FontKerning& pair : font.kerning)
    {
        write(out, static_cast<std::uint32_t>(pair.first));
        write(out, static_cast<std::uint32_t>(pair.second));
        write(out, pair.amount);
    }
    const auto* atlas = reinterpret_cast<const std::byte*>(font.atlas.data());
    out.insert(out.end(), atlas, atlas + font.atlas.size());
    return out;
}

Result<FontData> decodeM2Font(std::span<const std::byte> bytes)
{
    Reader reader{bytes};
    std::array<char, 4> magic{};
    std::uint32_t version = 0;
    if (!reader.read(magic) || magic != c_magic)
    {
        return fail(ErrorCode::ParseError, "Not a .m2font file");
    }
    if (!reader.read(version) || version != c_fileVersion)
    {
        return fail(ErrorCode::ParseError, std::format(".m2font version {} isn't supported", version));
    }
    FontData font;
    std::uint32_t familySize = 0;
    std::uint32_t glyphCount = 0;
    std::uint32_t kerningCount = 0;
    if (!reader.read(familySize) || familySize > 1024)
    {
        return fail(ErrorCode::ParseError, "Bad .m2font header");
    }
    const auto family = reader.take(familySize);
    if (!family)
    {
        return fail(ErrorCode::ParseError, "Truncated .m2font file");
    }
    font.family.assign(reinterpret_cast<const char*>(family->data()), family->size());
    const bool headerOk = reader.read(font.sdfSize) && reader.read(font.spread) && reader.read(font.ascent) &&
                          reader.read(font.descent) && reader.read(font.lineGap) && reader.read(font.atlasWidth) &&
                          reader.read(font.atlasHeight) && reader.read(glyphCount) && reader.read(kerningCount);
    if (!headerOk || font.atlasWidth > c_maxAtlasSize || font.atlasHeight > c_maxAtlasSize)
    {
        return fail(ErrorCode::ParseError, "Bad .m2font header");
    }
    // Each glyph takes 24 bytes and each pair 12, so counts larger than the file are refused before reserving.
    if (glyphCount > bytes.size() / 24 || kerningCount > bytes.size() / 12)
    {
        return fail(ErrorCode::ParseError, "Truncated .m2font file");
    }
    font.glyphs.resize(glyphCount);
    for (FontGlyph& glyph : font.glyphs)
    {
        std::uint32_t codepoint = 0;
        const bool ok = reader.read(codepoint) && reader.read(glyph.x) && reader.read(glyph.y) &&
                        reader.read(glyph.width) && reader.read(glyph.height) && reader.read(glyph.offsetX) &&
                        reader.read(glyph.offsetY) && reader.read(glyph.advance);
        // A glyph outside the atlas would make text read past the texture.
        if (!ok || std::uint32_t{glyph.x} + glyph.width > font.atlasWidth ||
            std::uint32_t{glyph.y} + glyph.height > font.atlasHeight)
        {
            return fail(ErrorCode::ParseError, "Bad .m2font glyph");
        }
        glyph.codepoint = codepoint;
    }
    font.kerning.resize(kerningCount);
    for (FontKerning& pair : font.kerning)
    {
        std::uint32_t first = 0;
        std::uint32_t second = 0;
        if (!reader.read(first) || !reader.read(second) || !reader.read(pair.amount))
        {
            return fail(ErrorCode::ParseError, "Truncated .m2font file");
        }
        pair.first = first;
        pair.second = second;
    }
    const auto atlas = reader.take(std::uint64_t{font.atlasWidth} * font.atlasHeight);
    if (!atlas)
    {
        return fail(ErrorCode::ParseError, "Truncated .m2font file");
    }
    font.atlas.resize(atlas->size());
    std::memcpy(font.atlas.data(), atlas->data(), atlas->size());
    if (!reader.empty())
    {
        return fail(ErrorCode::ParseError, "Unexpected bytes after the .m2font atlas");
    }
    return font;
}

Result<FontAsset> FontAsset::loadAsset(AssetManager& assets, AssetId id)
{
    Result<AssetRecord> record = fontRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<FontSettings> settings = readFontSettings(assets, id);
    if (!settings)
    {
        return Unexpected<Error>{settings.error()};
    }
    Result<std::vector<std::byte>> file = assets.files().readFile(record->sourcePath);
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }
    Result<FontData> font = cookFont(*file, *settings, record->sourcePath);
    if (!font)
    {
        return Unexpected<Error>{font.error()};
    }
    return FontAsset{.data = std::move(*font)};
}
} // namespace Meow2::Assets
