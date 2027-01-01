#pragma once

/// @file
/// @brief What a canvas's UiEffects do to its picture: colours that come apart, a bulge or pinch, waves and glitches.
///
/// Nothing is drawn into a texture first. Each quad is drawn over the area it can end up in, and every pixel looks up
/// the place of the page it shows (`effectSource` in shaders/UiShapes.hlsli), so text stays sharp. The functions here
/// work out that area, and where on the page the pointer is.
/// @par Thread safety
/// The functions keep no state; those taking a Scene read it, so they run where it may be read.
/// @see docs/wiki/GameUi.md

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <span>

namespace Meow2::GameUi
{
/// @brief A canvas's effects as they are at one moment, in page pixels.
/// @param effects The component; values out of range are limited.
/// @param page    The page's width and height.
/// @param scale   Page pixels per canvas unit.
/// @param seconds The time waves and glitches are at.
/// @return The effects for its quads.
[[nodiscard]] UiQuadEffect makeUiEffect(const UiEffects& effects, const Math::Vec2& page, float scale,
                                        float seconds) noexcept;

/// @brief A canvas's bulge or pinch, limited to what the picture can show.
/// @param scene  The scene.
/// @param canvas The canvas.
/// @return −0.3..1; 0: none.
[[nodiscard]] float canvasLens(const Scene::Scene& scene, entt::entity canvas);

/// @brief Which place of the page shows at a place of the picture, for the bulge or pinch alone.
/// @param lens canvasLens().
/// @param page The page's width and height.
/// @param at   The place in the picture, from the top-left corner.
/// @return The place on the page.
[[nodiscard]] Math::Vec2 lensSource(float lens, const Math::Vec2& page, const Math::Vec2& at) noexcept;

/// @brief The area a rectangle of the page can show in, with all the effects. Never too small; a little too large.
/// @param effect The effects.
/// @param box    The rectangle on the page.
/// @return The area in the picture.
[[nodiscard]] UiBox effectBounds(const UiQuadEffect& effect, const UiBox& box) noexcept;

/// @brief The area a quad with effects can show in: effectBounds() of what its clip leaves, leaning letters included.
/// @param quad The quad.
/// @return The area in the picture.
[[nodiscard]] UiBox shownArea(const UiQuad& quad) noexcept;

/// @brief The number that tells the UI's shaders a draw's effect and colour (effectOffset() in UiShapes.hlsli).
/// @param offset  The effect's byte offset in the draw's buffer, a multiple of 16; 0: none.
/// @param channel 0 for all colours at once, or 1, 2, 3 for red, green, blue.
/// @return The number.
[[nodiscard]] constexpr std::uint32_t packEffect(std::uint32_t offset, std::uint32_t channel) noexcept
{
    return offset | channel;
}

/// @brief Gives the quads of canvases with UiEffects their effects.
/// @param scene    The scene.
/// @param elements What the quads were made from, canvases included.
/// @param seconds  The time waves and glitches are at.
/// @param quads    The quads; those of other canvases are left alone.
void applyUiEffects(const Scene::Scene& scene, std::span<const UiElement> elements, float seconds,
                    std::span<UiQuad> quads);
} // namespace Meow2::GameUi
