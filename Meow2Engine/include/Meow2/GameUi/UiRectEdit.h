#pragma once

/// @file
/// @brief Editing a UiRect by what it looks like: a rectangle moved or resized on screen turned back into its fields,
///        anchor presets (Unity's anchor grid), and the conversions between screen pixels and canvas units.
///
/// The editor's Rect tool and its `ui.setRect` and `ui.anchorPreset` commands use these; they're in the engine so
/// the maths is tested once, without Qt.
/// @par Thread safety
/// The functions keep no state and touch only their arguments, except uiParentOf(), which reads the scene (see
/// layoutUi()).

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiLayout.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace Meow2::Scene
{
class Scene;
} // namespace Meow2::Scene

namespace Meow2::GameUi
{
/// @brief An anchor preset's horizontal part: Unity's anchor grid's columns.
enum class UiAnchorX : std::uint8_t
{
    Left,    ///< Both anchors at the parent's left edge (0).
    Center,  ///< Both in its middle (0.5).
    Right,   ///< Both at its right edge (1).
    Stretch, ///< One at each edge (0 and 1): the element stretches with the parent's width.
};

/// @brief An anchor preset's vertical part: the anchor grid's rows.
enum class UiAnchorY : std::uint8_t
{
    Top,     ///< Both anchors at the parent's top edge (1).
    Middle,  ///< Both in its middle (0.5).
    Bottom,  ///< Both at its bottom edge (0).
    Stretch, ///< One at each edge (0 and 1): the element stretches with the parent's height.
};

/// @brief A screen rectangle in canvas units.
/// @param box          Screen pixels, y down from the top.
/// @param scale        Screen pixels per canvas unit (UiElement::scale); > 0.
/// @param screenHeight The screen's height in pixels.
/// @return The rectangle in canvas units, y up from the bottom.
[[nodiscard]] UiUnitRect boxToUnits(const UiBox& box, float scale, float screenHeight) noexcept;

/// @brief A rectangle in canvas units on screen (the inverse of boxToUnits()).
/// @param rect         Canvas units, y up from the bottom.
/// @param scale        Screen pixels per canvas unit; > 0.
/// @param screenHeight The screen's height in pixels.
/// @return The rectangle in screen pixels, y down from the top.
[[nodiscard]] UiBox unitsToBox(const UiUnitRect& rect, float scale, float screenHeight) noexcept;

/// @brief The UiRect that puts an element at a rectangle: its anchors, pivot, order and visibility kept, its offset
///        (`x`, `y`) and size (`width`, `height`) solved so that placeRect() gives `placed`.
/// @param rect   The element's rectangle settings now.
/// @param placed Where it should be, in the parent's units.
/// @param parent The parent's rectangle, in the same units.
/// @return `rect` with x, y, width and height changed.
[[nodiscard]] UiRect fitRect(UiRect rect, const UiUnitRect& placed, const UiUnitRect& parent) noexcept;

/// @brief Applies an anchor preset, as Unity's anchor grid does.
///
/// The anchors are set from the preset. Without `setPosition` the element stays where it is on screen (its offset
/// and size are solved again, fitRect()); with it, it moves to the anchors: offset 0, and along a stretched axis its
/// size 0, so it fills the parent (Alt in the grid). With `setPivot` the pivot moves to the preset's point too
/// (0, 0.5 or 1; 0.5 along a stretched axis; Shift in the grid).
/// @param rect        The element's rectangle settings now.
/// @param anchorX     The preset's column.
/// @param anchorY     The preset's row.
/// @param parent      The parent's rectangle, in units.
/// @param setPivot    Also move the pivot.
/// @param setPosition Also move the element to the anchors.
/// @return The new settings.
[[nodiscard]] UiRect applyAnchorPreset(UiRect rect, UiAnchorX anchorX, UiAnchorY anchorY, const UiUnitRect& parent,
                                       bool setPivot, bool setPosition) noexcept;

/// @brief The anchor preset a rectangle's anchors match, if any.
/// @param rect The settings.
/// @return The column and row, or nothing when the anchors are elsewhere (custom).
[[nodiscard]] std::optional<std::pair<UiAnchorX, UiAnchorY>> anchorPresetOf(const UiRect& rect) noexcept;

/// @brief A column's name for commands: `left`, `center`, `right` or `stretch`.
/// @param anchorX The column.
/// @return Its name.
[[nodiscard]] std::string_view anchorXName(UiAnchorX anchorX) noexcept;

/// @brief A row's name for commands: `top`, `middle`, `bottom` or `stretch`.
/// @param anchorY The row.
/// @return Its name.
[[nodiscard]] std::string_view anchorYName(UiAnchorY anchorY) noexcept;

/// @brief The column named (anchorXName()).
/// @param name The name.
/// @return The column, or nothing for an unknown name.
[[nodiscard]] std::optional<UiAnchorX> anchorXFromName(std::string_view name) noexcept;

/// @brief The row named (anchorYName()).
/// @param name The name.
/// @return The row, or nothing for an unknown name.
[[nodiscard]] std::optional<UiAnchorY> anchorYFromName(std::string_view name) noexcept;

/// @brief Where an element's parent is, for editing it. Plain data.
struct UiParentInfo
{
    UiUnitRect rect{};          ///< The parent's rectangle in canvas units (the whole screen for a canvas).
    float scale = 1.0F;         ///< Screen pixels per canvas unit.
    bool placedByGroup = false; ///< A layout group places the element: its own rectangle settings are ignored.
};

/// @brief The parent of a laid-out element.
/// @param scene        The scene layoutUi() read.
/// @param elements     From layoutUi(), with the element and its parent in it.
/// @param entity       The element (an entity with a UiRect under a canvas, not a canvas).
/// @param screenHeight The screen's height layoutUi() used, pixels.
/// @return Its parent's rectangle and scale, or nothing when it isn't laid out (hidden, not under a canvas, a canvas).
[[nodiscard]] std::optional<UiParentInfo> uiParentOf(const Scene::Scene& scene, std::span<const UiElement> elements,
                                                     entt::entity entity, float screenHeight);
} // namespace Meow2::GameUi
