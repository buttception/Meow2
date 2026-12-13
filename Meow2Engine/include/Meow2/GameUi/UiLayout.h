#pragma once

/// @file
/// @brief Laying out the game UI: every canvas's elements turned into screen rectangles, in drawing order.
///
/// @par Thread safety
/// The functions keep no state. layoutUi reads the scene, so it runs where the scene may be read (the main thread, or
/// a job while nothing changes the scene); the rest touch only their arguments.

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <vector>

namespace Meow2::GameUi
{
/// @brief A rectangle in screen pixels: (x, y) its top-left corner, x right and y down. Plain data.
struct UiBox
{
    float x = 0.0F;      ///< Left edge, pixels from the screen's left.
    float y = 0.0F;      ///< Top edge, pixels from the screen's top.
    float width = 0.0F;  ///< Pixels across.
    float height = 0.0F; ///< Pixels down.

    /// @brief Boxes are equal when every field is.
    friend bool operator==(const UiBox&, const UiBox&) = default;
};

/// @brief A rectangle in a parent's canvas units: (x, y) its bottom-left corner, y up. Plain data.
struct UiUnitRect
{
    float x = 0.0F;      ///< Left edge.
    float y = 0.0F;      ///< Bottom edge.
    float width = 0.0F;  ///< Across.
    float height = 0.0F; ///< Up.

    /// @brief Rectangles are equal when every field is.
    friend bool operator==(const UiUnitRect&, const UiUnitRect&) = default;
};

/// @brief One laid-out element: where it is on screen and what clips it. Plain data.
struct UiElement
{
    entt::entity entity = entt::null; ///< The element (a canvas, or an entity with a UiRect under one).
    entt::entity canvas = entt::null; ///< The canvas it's in.
    UiBox box{};                      ///< Its rectangle on screen.
    UiBox clip{};                     ///< What it may draw in: the screen, or less inside a clipping parent.
    float scale = 1.0F;               ///< Screen pixels per canvas unit (canvasScale()).
    std::uint32_t depth = 0;          ///< 0 for a canvas, 1 for its children, and so on.
    /// @brief Whether it's a pop-up's root (an open drop-down's list), drawn after the rest of its canvas: the elements
    ///        before it aren't its parents, whatever their depth.
    bool popup = false;
};

/// @brief A canvas's pixels per unit on a screen of this size.
/// @param canvas The canvas.
/// @param screenWidth  Pixels.
/// @param screenHeight Pixels.
/// @return `scale` (ConstantPixelSize) or the reference resolution's fit (ScaleWithScreen); always > 0.
[[nodiscard]] float canvasScale(const UiCanvas& canvas, float screenWidth, float screenHeight) noexcept;

/// @brief Where a UiRect is in its parent: the anchors, pivot, offset and size applied (see UiRect).
/// @param rect   The element's rectangle.
/// @param parent The parent's rectangle, in the same units.
/// @return The element's rectangle in those units.
[[nodiscard]] UiUnitRect placeRect(const UiRect& rect, const UiUnitRect& parent) noexcept;

/// @brief A layout group's children placed inside it (see UiLayoutGroup).
/// @param group    The group.
/// @param parent   The group's rectangle.
/// @param children Each child's own rectangle (its UiRect placed as if not in a group, for its size) and its
///                 UiLayoutElement or null, in order.
/// @return Their rectangles, in the same order.
[[nodiscard]] std::vector<UiUnitRect>
arrangeGroup(const UiLayoutGroup& group, const UiUnitRect& parent,
             const std::vector<std::pair<UiUnitRect, const UiLayoutElement*>>& children);

/// @brief Lays out every visible canvas of a scene and the elements under it, in drawing order: canvases by sort order
///        (then EntityId), each canvas first and its children after it, siblings by UiRect::order (then EntityId),
///        each element before its children.
///
/// A canvas is an entity with a UiCanvas (and no parent with one); its box is the whole screen. Its elements are the
/// descendants with a UiRect reached through others with a UiRect: an entity without one breaks the chain. A text that
/// clips (UiOverflow::Clip) clips only itself. An open drop-down's list (UiDropdown::list) is the exception to the
/// order: it and everything under it come after the rest of its canvas, unclipped by masks, so the list is drawn and
/// hit on top.
/// @param scene        The scene.
/// @param screenWidth  Pixels.
/// @param screenHeight Pixels.
/// @param[out] out     Cleared, then filled.
void layoutUi(const Scene::Scene& scene, float screenWidth, float screenHeight, std::vector<UiElement>& out);
} // namespace Meow2::GameUi
