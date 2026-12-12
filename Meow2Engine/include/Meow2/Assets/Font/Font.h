#pragma once

/// @file
/// @brief Fonts for game UI: TrueType/OpenType files cooked into a signed-distance-field atlas with glyph metrics and
///        kerning (FontData), the `.m2font` file that holds it, and the import settings in a font's `.meta`.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Assets
{
class AssetManager;

/// @brief The source file extensions of fonts, lowercase: TrueType and OpenType (with TrueType outlines).
inline constexpr std::array<std::string_view, 2> c_fontExtensions{".ttf", ".otf"};

/// @brief The cooked font file's extension.
inline constexpr std::string_view c_cookedFontExtension = ".m2font";

/// @brief Whether a file extension is a font's (case ignored).
/// @param extension With its dot, e.g. `".ttf"`.
/// @return True for c_fontExtensions.
[[nodiscard]] bool isFontExtension(std::string_view extension) noexcept;

/// @brief How a font is cooked: its `[font]` table in the `.meta`. Plain data.
///
/// Glyphs are drawn into the atlas `sdfSize` pixels tall (ascender to descender) and stored as distances to their
/// outline, up to `spread` pixels either side. Text is then drawn at any size from them: larger `sdfSize` keeps
/// sharper corners in very large text, a larger `spread` allows wider outlines, both at the cost of a larger atlas.
struct FontSettings
{
    float sdfSize = 48.0F;    ///< Pixel height of the glyphs in the atlas, 16..128.
    float spread = 8.0F;      ///< Pixels of distance stored either side of the outline, 2..32.
    std::string characters{}; ///< UTF-8: characters cooked besides printable ASCII and Latin-1 (e.g. "€—“”…").

    /// @brief Settings are equal when every field is.
    friend bool operator==(const FontSettings&, const FontSettings&) = default;
};

/// @brief Reads the settings from a `.meta`'s text.
/// @param metaText The `.meta` file's text.
/// @param path     For messages.
/// @return The settings (the defaults when it has no `[font]` table), or ParseError for bad TOML or a value out of
///         range.
[[nodiscard]] Result<FontSettings> parseFontSettings(std::string_view metaText, std::string_view path);

/// @brief The `.meta`'s text with these settings in its `[font]` table, the rest kept.
/// @param metaText The `.meta` file's text.
/// @param settings The settings.
/// @param path     For messages.
/// @return The new text, or ParseError.
[[nodiscard]] Result<std::string> withFontSettings(std::string_view metaText, const FontSettings& settings,
                                                   std::string_view path);

/// @brief Reads a font asset's settings from its `.meta`.
/// @param assets The asset manager.
/// @param id     The font.
/// @return The settings, NotFound for an unknown asset, or the read or parse error.
[[nodiscard]] Result<FontSettings> readFontSettings(const AssetManager& assets, AssetId id);

/// @brief Writes a font asset's settings into its `.meta`.
/// @param assets The asset manager.
/// @param id     The font.
/// @param settings The settings.
/// @return Nothing, or the error.
[[nodiscard]] Result<void> writeFontSettings(const AssetManager& assets, AssetId id, const FontSettings& settings);

/// @brief One character's glyph: where its image is in the atlas and how it sits on the line. Distances are in atlas
///        pixels (the font at FontData::sdfSize). Plain data.
struct FontGlyph
{
    char32_t codepoint = 0;   ///< The Unicode character.
    std::uint16_t x = 0;      ///< Its image's left edge in the atlas, pixels.
    std::uint16_t y = 0;      ///< Its image's top edge in the atlas, pixels.
    std::uint16_t width = 0;  ///< Its image's width; 0 for a character with no image (space).
    std::uint16_t height = 0; ///< Its image's height.
    float offsetX = 0.0F;     ///< From the pen on the baseline to the image's left edge.
    float offsetY = 0.0F;     ///< From the baseline down to the image's top edge (negative: above the baseline).
    float advance = 0.0F;     ///< How far the pen moves after it.

    /// @brief Glyphs are equal when every field is.
    friend bool operator==(const FontGlyph&, const FontGlyph&) = default;
};

/// @brief An adjustment of the space between two characters ("AV" closer together), in atlas pixels. Plain data.
struct FontKerning
{
    char32_t first = 0;  ///< The character on the left.
    char32_t second = 0; ///< The character on the right.
    float amount = 0.0F; ///< Added to the first's advance (usually negative).

    /// @brief Pairs are equal when every field is.
    friend bool operator==(const FontKerning&, const FontKerning&) = default;
};

/// @brief A cooked font: its glyphs' distance field in one atlas, their metrics and the kerning pairs. Plain data.
///
/// The atlas holds one byte per pixel: 128 on a glyph's outline, more inside, less outside, changing by
/// `128 / spread` per pixel (so 0 is `spread` pixels outside; values are clamped to 0..255).
struct FontData
{
    std::string family{};               ///< The font's family name ("Barlow Semi Condensed"), or the file's name.
    float sdfSize = 48.0F;              ///< The pixel height the atlas was drawn at (FontSettings::sdfSize).
    float spread = 8.0F;                ///< Pixels of distance either side of the outline (FontSettings::spread).
    float ascent = 0.0F;                ///< From the baseline up to the tallest letters, atlas pixels.
    float descent = 0.0F;               ///< From the baseline down to the lowest letters, atlas pixels (negative).
    float lineGap = 0.0F;               ///< Extra space the font asks for between lines.
    std::uint32_t atlasWidth = 0;       ///< In pixels.
    std::uint32_t atlasHeight = 0;      ///< In pixels.
    std::vector<std::uint8_t> atlas{};  ///< `atlasWidth × atlasHeight` distances, rows top to bottom.
    std::vector<FontGlyph> glyphs{};    ///< Sorted by codepoint.
    std::vector<FontKerning> kerning{}; ///< Sorted by first, then second; pairs that don't change spacing are left out.

    /// @brief Fonts are equal when every field is.
    friend bool operator==(const FontData&, const FontData&) = default;
};

/// @brief Reads the next character of UTF-8 text.
/// @param text   The text.
/// @param offset [in,out] The byte to read from; moved past the character. Must be below `text.size()`.
/// @return The character; U+FFFD for a malformed sequence (one byte is skipped, so decoding always moves on).
[[nodiscard]] char32_t nextCodepoint(std::string_view text, std::size_t& offset) noexcept;

/// @brief A character's glyph.
/// @param font      The font.
/// @param codepoint The character.
/// @return Its glyph, or null when the font wasn't cooked with it.
[[nodiscard]] const FontGlyph* findGlyph(const FontData& font, char32_t codepoint) noexcept;

/// @brief The kerning between two characters.
/// @param font   The font.
/// @param first  The character on the left.
/// @param second The one on the right.
/// @return The adjustment in atlas pixels, 0 when there's none.
[[nodiscard]] float kerningOf(const FontData& font, char32_t first, char32_t second) noexcept;

/// @brief The distance from one line's baseline to the next, in atlas pixels.
/// @param font The font.
/// @return `ascent − descent + lineGap`.
[[nodiscard]] float lineHeightOf(const FontData& font) noexcept;

/// @brief The characters a font is cooked with: printable ASCII (32–126), Latin-1 (160–255), `?` (the stand-in for
///        missing ones) and the settings' extra characters, sorted, each once.
/// @param settings The settings.
/// @return The codepoints.
[[nodiscard]] std::vector<char32_t> fontCharacters(const FontSettings& settings);

/// @brief Cooks a TrueType or OpenType font: draws each character's distance field, packs them into one atlas, and
///        reads the metrics and kerning.
/// @param fontFile The font file's bytes.
/// @param settings The settings.
/// @param name     The family name to use when the file has none, and for messages.
/// @return The font; ParseError for a file that isn't a font, or InvalidArgument when its glyphs don't fit a
///         4096-pixel atlas (too many characters, or `sdfSize` too large).
[[nodiscard]] Result<FontData> cookFont(std::span<const std::byte> fontFile, const FontSettings& settings,
                                        std::string_view name);

/// @brief The `.m2font` file of a cooked font: a header, the metrics, glyphs and kerning, then the atlas.
/// @param font The font.
/// @return The file's bytes.
[[nodiscard]] std::vector<std::byte> encodeM2Font(const FontData& font);

/// @brief Reads a `.m2font` file.
/// @param bytes The file's bytes.
/// @return The font, or ParseError for a file that isn't one, is of another version, or is cut short.
[[nodiscard]] Result<FontData> decodeM2Font(std::span<const std::byte> bytes);

/// @brief A font asset as the AssetManager loads it: its source file cooked with its `.meta`'s settings.
/// @par Thread safety
/// Immutable after loading.
struct FontAsset
{
    FontData data; ///< The cooked font.

    /// @brief Loads a font asset (AssetManager::load<FontAsset>()): reads the source and its settings, then cooks.
    /// @param assets The asset manager.
    /// @param id     The font's ID.
    /// @return The font, NotFound for an unknown asset, or the read, parse or cook error.
    [[nodiscard]] static Result<FontAsset> loadAsset(AssetManager& assets, AssetId id);
};
} // namespace Meow2::Assets
