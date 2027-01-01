#pragma once

/// @file
/// @brief Turning laid-out UI elements into rectangles to draw (UiQuad), which the renderer's UiPass draws on top of
///        the scene.
///
/// @par Thread safety
/// The functions keep no state and touch only their arguments (and what the callbacks they are given touch), so
/// any thread may call them on its own data.

#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiTextLayout.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <bit>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace Meow2::GameUi
{
struct UiStates;

/// @brief What a UiQuad draws.
enum class UiQuadKind : std::uint32_t
{
    Solid, ///< Its colour.
    Image, ///< Its texture's part, tinted.
    Text,  ///< A glyph from a distance-field atlas: coverage from the distance, with an optional outline.
    Arc,   ///< A ring, a part of one or a pie, from a formula (UiQuad::arc).
};

/// @brief A canvas's UiEffects at one moment, as the shaders read them (UiShapes.hlsli). Plain data.
struct UiQuadEffect
{
    Math::Vec2 page{};        ///< The page's width and height, pixels.
    float fringe = 0.0F;      ///< Red and blue apart at the corners, pixels.
    float split = 0.0F;       ///< Red and blue apart sideways, pixels.
    float lens = 0.0F;        ///< Bulge (> 0) or pinch (< 0).
    float wave = 0.0F;        ///< Sway, pixels.
    float waveNumber = 0.0F;  ///< Radians per pixel down the page.
    float wavePhase = 0.0F;   ///< Radians.
    float glitch = 0.0F;      ///< Strips' jump, pixels.
    float glitchSeed = 0.0F;  ///< A whole number that changes with each jump.
    float glitchSlice = 1.0F; ///< A strip's height, pixels; > 0.
    float padding = 0.0F;     ///< To a multiple of 16 bytes.

    /// @brief Whether red, green and blue are in different places, so each is drawn on its own.
    /// @return True if so.
    [[nodiscard]] constexpr bool colorsApart() const noexcept
    {
        return fringe != 0.0F || split != 0.0F || glitch > 0.0F;
    }
    /// @brief Whether it does anything.
    /// @return True if so.
    [[nodiscard]] constexpr bool any() const noexcept
    {
        return colorsApart() || lens != 0.0F || wave > 0.0F;
    }
    /// @brief Effects are equal when every field has the same bits.
    /// @param other The other.
    /// @return True if so.
    [[nodiscard]] constexpr bool operator==(const UiQuadEffect& other) const noexcept
    {
        using Bits = std::array<std::uint32_t, 12>;
        return std::bit_cast<Bits>(*this) == std::bit_cast<Bits>(other);
    }
};

/// @brief One rectangle on screen. Plain data.
struct UiQuad
{
    UiBox box{};                                      ///< Where, in screen pixels.
    Math::Vec2 uv0{};                                 ///< Texture coordinates at the top-left corner.
    Math::Vec2 uv1{};                                 ///< At the bottom-right corner.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F};        ///< Linear colour (or tint) and opacity.
    std::uint32_t texture = 0;                        ///< Image and Text: the texture's bindless heap index.
    UiQuadKind kind = UiQuadKind::Solid;              ///< What it draws.
    float distanceScale = 0.0F;                       ///< Text: screen pixels per unit of the atlas's value (0..1).
    float outlineWidth = 0.0F;                        ///< Text: outline width, screen pixels; 0 none.
    Math::Color outlineColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Text: the outline's colour.
    UiBox clip{};                                     ///< Nothing is drawn outside this, screen pixels.
    std::uint32_t entity = 0;                         ///< The element's runtime number (for picking).
    float dilate = 0.0F;   ///< Text: how far the letters' edge moves out, screen pixels (bold); 0 none.
    float slant = 0.0F;    ///< Text: horizontal shift per pixel above the baseline (italic); 0 upright.
    float baseline = 0.0F; ///< Text: the baseline's height on screen, pixels (what italic slants around).
    /// @brief Arc: the inner and outer radius in pixels, where it starts (radians clockwise from the top) and how far
    ///        it goes (radians, > 0). Its uv0 and uv1 are then the corners' offsets from the centre, in pixels.
    Math::Vec4 arc{};
    UiQuadEffect effect{}; ///< Its canvas's UiEffects (applyUiEffects()); none by default.
};

/// @brief A texture as the UI sees it: where shaders find it and its size. Plain data.
struct UiTexture
{
    std::uint32_t heapIndex = 0; ///< Its bindless index.
    std::uint32_t width = 0;     ///< Pixels.
    std::uint32_t height = 0;    ///< Pixels.
};

/// @brief A font ready to draw with: its cooked data and its atlas on the GPU. Plain data.
struct UiFont
{
    const Assets::FontData* data = nullptr; ///< The cooked font; valid until the lookup is next called for it.
    std::uint32_t heapIndex = 0;            ///< The atlas's bindless index.
};

/// @brief Finds a texture asset's GPU texture; empty when it can't be had (the image isn't drawn).
using UiTextureLookup = std::function<std::optional<UiTexture>(AssetId)>;

/// @brief Finds a font asset's font, or the default font for an empty ID; empty when it can't be had (the text isn't
///        drawn).
using UiFontLookup = std::function<std::optional<UiFont>(AssetId)>;

/// @brief The distance in the atlas, in screen pixels, per unit of the atlas's stored value, for text of a size.
/// @param font       The font.
/// @param pixelSize  The text's size in screen pixels.
/// @return `255 / 128 × spread × pixelSize / sdfSize` (the shader's scale from the sampled value to pixels).
[[nodiscard]] float textDistanceScale(const Assets::FontData& font, float pixelSize) noexcept;

/// @brief Lays out an element's text exactly as buildUiQuads() draws it (its size, box, alignment and rich text).
/// @param text     The element's text.
/// @param element  The element, laid out.
/// @param fonts    Finds the text's font.
/// @param[out] out The layout, relative to the element's top-left corner; cleared first.
/// @return False when the font can't be had (`out` is then empty).
bool layoutElementText(const UiText& text, const UiElement& element, const UiFontLookup& fonts, UiTextLayout& out);

/// @brief The quads that draw the elements, in their order: for each, its UiImage, its UiArc, its UiBrackets, then its
/// UiText (shadow first,
///        then the glyphs; underlines and strikethroughs after their glyphs). The text element of the input field
///        being edited also gets its selection (behind the text) and its blinking caret (UiStates::editing).
/// @param scene    The scene the elements are from.
/// @param elements From layoutUi().
/// @param textures Finds images' textures.
/// @param fonts    Finds texts' fonts.
/// @param states   Where the pointer and focus are: each UiColorTint multiplies its target's image colour by its
///                 state's colour (UiInteraction::states()); null: tints show their normal (or disabled) colour.
/// @param[out] out Cleared, then filled. Quads whose clip leaves nothing are left out.
void buildUiQuads(const Scene::Scene& scene, std::span<const UiElement> elements, const UiTextureLookup& textures,
                  const UiFontLookup& fonts, std::vector<UiQuad>& out, const UiStates* states = nullptr);

/// @brief The topmost element under a screen point: the last drawn whose box (inside its clip) holds it.
/// @param elements From layoutUi(), in drawing order.
/// @param x        Screen pixels from the left.
/// @param y        From the top.
/// @return The element's entity, or null when none (canvases themselves don't count).
[[nodiscard]] entt::entity elementAt(std::span<const UiElement> elements, float x, float y) noexcept;
} // namespace Meow2::GameUi
