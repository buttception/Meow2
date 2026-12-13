#pragma once

/// @file
/// @brief The game UI components (Unity's uGUI model): a UiCanvas at the root, UiRect on every element (anchors,
///        pivot, size), UiImage and UiText to draw, UiLayoutGroup and UiLayoutElement to arrange children, and the
///        widgets: UiButton, UiToggle, UiSlider, UiProgressBar, tinted by UiColorTint.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace Meow2::GameUi
{
/// @brief How a canvas maps its units to screen pixels.
enum class UiScaleMode : std::uint8_t
{
    ConstantPixelSize, ///< One unit is `scale` pixels, whatever the screen's size.
    ScaleWithScreen,   ///< Laid out for the reference resolution, scaled to fit the screen (see UiCanvas::match).
};

/// @brief How an image fills its rectangle.
enum class UiImageMode : std::uint8_t
{
    Simple, ///< The region stretched over the rectangle.
    Sliced, ///< 9-slice: the borders keep their pixel size, the edges stretch one way and the middle both.
};

/// @brief Where text sits across its rectangle.
enum class UiAlignX : std::uint8_t
{
    Left,   ///< Lines start at the left edge.
    Center, ///< Lines are centred.
    Right,  ///< Lines end at the right edge.
};

/// @brief Where text sits up and down its rectangle.
enum class UiAlignY : std::uint8_t
{
    Top,    ///< The first line at the top.
    Middle, ///< The block of lines centred.
    Bottom, ///< The last line at the bottom.
};

/// @brief What happens to text that doesn't fit its rectangle.
enum class UiOverflow : std::uint8_t
{
    Overflow, ///< Drawn past the edges.
    Clip,     ///< Cut off at the edges.
};

/// @brief How a UiLayoutGroup arranges its children.
enum class UiLayoutKind : std::uint8_t
{
    Horizontal, ///< In a row, left to right.
    Vertical,   ///< In a column, top to bottom.
    Grid,       ///< In cells of one size, left to right, then down.
};

/// @brief Where a layout group puts its children when they don't fill it: a corner, an edge's middle or the centre.
enum class UiAlignment : std::uint8_t
{
    TopLeft,      ///< Top left.
    TopCenter,    ///< Top, centred across.
    TopRight,     ///< Top right.
    MiddleLeft,   ///< Left, centred up and down.
    MiddleCenter, ///< The centre.
    MiddleRight,  ///< Right, centred up and down.
    BottomLeft,   ///< Bottom left.
    BottomCenter, ///< Bottom, centred across.
    BottomRight,  ///< Bottom right.
};

/// @brief Which way a slider's or progress bar's value grows.
enum class UiDirection : std::uint8_t
{
    LeftToRight, ///< The minimum at the left.
    RightToLeft, ///< The minimum at the right.
    BottomToTop, ///< The minimum at the bottom.
    TopToBottom, ///< The minimum at the top.
};

/// @brief The root of a UI: its children with a UiRect are laid out over the whole screen and drawn on top of the
///        scene, in screen space. A component: plain data.
///
/// The canvas's size in units is the screen's size divided by its scale. With ScaleWithScreen the scale is
/// `2^lerp(log2(screenWidth / referenceWidth), log2(screenHeight / referenceHeight), match)`: a UI made at
/// 1920 × 1080 keeps its proportions at any resolution, following the width (match 0), the height (1) or between.
struct UiCanvas
{
    UiScaleMode scaleMode = UiScaleMode::ScaleWithScreen; ///< How units map to pixels.
    float referenceWidth = 1920.0F;                       ///< ScaleWithScreen: the width the UI was made for; > 0.
    float referenceHeight = 1080.0F;                      ///< ScaleWithScreen: the height it was made for; > 0.
    float match = 0.5F;                                   ///< ScaleWithScreen: 0 follows the width, 1 the height, 0..1.
    float scale = 1.0F;                                   ///< ConstantPixelSize: pixels per unit; > 0.
    std::int32_t sortOrder = 0;                           ///< Canvases are drawn in this order, higher on top.
};

/// @brief A UI element's rectangle, relative to its parent's (Unity's RectTransform). A component: plain data.
///
/// Units are canvas units, y up, (0, 0) the parent's bottom-left corner:
/// - **Anchors** (0..1 across and up the parent) give a point or, when min and max differ, a stretch: the
///   rectangle's size is `(anchorMax − anchorMin) × parent size + (width, height)`. So anchors (0, 0)–(1, 1) with a
///   size of (−20, −20) fill the parent with a 10-unit margin, and (0.5, 0.5) with (200, 50) is a 200 × 50 box at its
///   centre that keeps its size.
/// - **Pivot** (0..1 across and up the rectangle) is the point placed at the anchors' reference point plus (x, y).
struct UiRect
{
    float anchorMinX = 0.5F; ///< Left anchor, 0..1 across the parent.
    float anchorMinY = 0.5F; ///< Bottom anchor, 0..1 up the parent.
    float anchorMaxX = 0.5F; ///< Right anchor.
    float anchorMaxY = 0.5F; ///< Top anchor.
    float pivotX = 0.5F;     ///< The rectangle's own reference point across it, 0..1.
    float pivotY = 0.5F;     ///< Up it, 0..1.
    float x = 0.0F;          ///< The pivot's offset from the anchors' point, units right.
    float y = 0.0F;          ///< Units up.
    float width = 100.0F;    ///< Added to the anchors' stretch across (the whole width when they meet).
    float height = 100.0F;   ///< Added to the anchors' stretch up.
    std::int32_t order = 0;  ///< Siblings are drawn (and laid out) in this order, later on top.
    bool visible = true;     ///< Hidden, it and everything under it is neither drawn nor laid out.
};

/// @brief Draws a solid colour or a texture over the element's rectangle. A component: plain data.
struct UiImage
{
    AssetId texture{};                         ///< The texture; none draws a solid rectangle of `color`.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear tint (or the colour), `a` its opacity.
    UiImageMode mode = UiImageMode::Simple;    ///< Stretched or 9-sliced.
    std::int32_t borderLeft = 0;               ///< Sliced: the left column's width, texture pixels.
    std::int32_t borderRight = 0;              ///< Sliced: the right column's width.
    std::int32_t borderTop = 0;                ///< Sliced: the top row's height.
    std::int32_t borderBottom = 0;             ///< Sliced: the bottom row's height.
    float borderScale = 1.0F;                  ///< Sliced: canvas units per border pixel; > 0.
    bool preserveAspect = false;               ///< Simple: shrunk to keep the region's proportions, centred.
    std::int32_t regionX = 0;                  ///< The region's left edge in the texture, pixels.
    std::int32_t regionY = 0;                  ///< The region's top edge, pixels.
    std::int32_t regionWidth = 0;              ///< The region's width; 0: the whole texture.
    std::int32_t regionHeight = 0;             ///< The region's height; 0: the whole texture.
};

/// @brief Draws text in the element's rectangle, sharp at any size (a signed-distance-field font). A component:
///        plain data.
struct UiText
{
    AssetId font{};                             ///< The font asset (`.ttf`, `.otf`); none: the engine's default font.
    std::string text{};                         ///< UTF-8; `\n` starts a new line.
    float size = 32.0F;                         ///< Line height from ascender to descender, canvas units; > 0.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F};  ///< Linear colour and opacity.
    UiAlignX alignX = UiAlignX::Left;           ///< Across the rectangle.
    UiAlignY alignY = UiAlignY::Top;            ///< Up and down it.
    bool wrap = true;                           ///< Lines break between words to fit the width.
    UiOverflow overflow = UiOverflow::Overflow; ///< Whether text past the rectangle is cut off.
    float lineSpacing = 1.0F;                   ///< Multiplies the font's line height; > 0.
    float outlineWidth = 0.0F;                  ///< Canvas units of outline around the letters; 0 none.
    Math::Color outlineColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< The outline's colour.
    float shadowX = 0.0F;                             ///< A drop shadow's offset right, canvas units; 0 and 0: none.
    float shadowY = 0.0F;                             ///< Its offset up (negative: below).
    Math::Color shadowColor{0.0F, 0.0F, 0.0F, 0.5F};  ///< The shadow's colour.
    bool richText = true; ///< Read TextMeshPro-style tags (`<color>`, `<b>`, `<size>`, …; UiRichText.h) in the text.
};

/// @brief Arranges the element's children (those with a UiRect) in a row, a column or a grid, replacing their own
///        placement. A component: plain data.
///
/// A child's size along the row (or column) is its UiLayoutElement's preferred size, or its UiRect's width (or
/// height); space left over goes to children with a flexible size, in proportion. Across, children keep their size,
/// or are stretched to the group's inside when `expandWidth` (a column) or `expandHeight` (a row) is set.
struct UiLayoutGroup
{
    UiLayoutKind kind = UiLayoutKind::Vertical;        ///< Row, column or grid.
    float paddingLeft = 0.0F;                          ///< Units kept free inside the left edge.
    float paddingRight = 0.0F;                         ///< Inside the right edge.
    float paddingTop = 0.0F;                           ///< Inside the top edge.
    float paddingBottom = 0.0F;                        ///< Inside the bottom edge.
    float spacing = 0.0F;                              ///< Units between children (both ways in a grid).
    float cellWidth = 100.0F;                          ///< Grid: each cell's width; > 0.
    float cellHeight = 100.0F;                         ///< Grid: each cell's height; > 0.
    std::int32_t columns = 0;                          ///< Grid: cells per row; 0: as many as fit.
    UiAlignment childAlignment = UiAlignment::TopLeft; ///< Where children go when they don't fill the group.
    bool expandWidth = true;                           ///< Column: children as wide as the group's inside.
    bool expandHeight = true;                          ///< Row: children as tall as the group's inside.
};

/// @brief How an element is sized by the layout group it's in. A component: plain data.
struct UiLayoutElement
{
    float preferredWidth = 0.0F;  ///< Width in a row; 0: its UiRect's width.
    float preferredHeight = 0.0F; ///< Height in a column; 0: its UiRect's height.
    float flexibleWidth = 0.0F;   ///< Share of a row's spare width (relative to the others'); 0: none.
    float flexibleHeight = 0.0F;  ///< Share of a column's spare height; 0: none.
    bool ignoreLayout = false;    ///< Placed by its own UiRect, as if not in the group.
};

/// @brief A button: a click (a press and release on it, or submit while it has focus) calls `onClick()` in its
///        entity's scripts. A component: plain data.
struct UiButton
{
    bool interactable = true; ///< Off, it ignores the pointer and focus and is drawn with its tint's disabled colour.
};

/// @brief An on/off switch: a click flips `isOn`, shows or hides the checkmark and calls `onValueChanged(value)`
///        (1 or 0) in its scripts. A component: plain data.
struct UiToggle
{
    bool isOn = false;                   ///< Whether it's on.
    bool interactable = true;            ///< Off, it ignores the pointer and focus.
    entt::entity checkmark = entt::null; ///< Shown (UiRect::visible) while on; none: nothing to show.
};

/// @brief A slider: dragging along it, or left and right (up and down) while it has focus, sets `value` and calls
///        `onValueChanged(value)` in its scripts. A component: plain data.
///
/// The fill's anchors are set to cover the slider from the minimum end to the value, and the handle's anchors to
/// the value's point (applyUiWidgets()), as Unity's Slider drives them.
struct UiSlider
{
    float value = 0.0F;                               ///< In minValue..maxValue.
    float minValue = 0.0F;                            ///< The lowest value.
    float maxValue = 1.0F;                            ///< The highest value; > minValue.
    bool wholeNumbers = false;                        ///< Values are whole numbers.
    UiDirection direction = UiDirection::LeftToRight; ///< Which way the value grows.
    entt::entity fill = entt::null;                   ///< Stretched from the minimum end to the value; none: no fill.
    entt::entity handle = entt::null;                 ///< Anchored at the value; none: no handle.
    bool interactable = true;                         ///< Off, it ignores the pointer and focus.
};

/// @brief A bar that shows a value, 0..1 (health, loading): its fill covers that much of it. Not interactive. A
///        component: plain data.
struct UiProgressBar
{
    float value = 0.0F;                               ///< 0..1.
    UiDirection direction = UiDirection::LeftToRight; ///< Which way it fills.
    entt::entity fill = entt::null;                   ///< Stretched over the filled part; none: nothing to show.
};

/// @brief Tints an image by its widget's state, multiplied with the image's own colour (Unity's Color Tint
///        transition). Goes on the widget (a UiButton, UiToggle or UiSlider). A component: plain data.
struct UiColorTint
{
    entt::entity target = entt::null;           ///< The element whose UiImage is tinted; none: the widget's own.
    Math::Color normal{1.0F, 1.0F, 1.0F, 1.0F}; ///< Nothing happening.
    Math::Color highlighted{0.96F, 0.96F, 0.96F, 1.0F}; ///< The pointer over it.
    Math::Color pressed{0.78F, 0.78F, 0.78F, 1.0F};     ///< Held down.
    Math::Color selected{0.96F, 0.96F, 0.96F, 1.0F};    ///< It has the focus (keyboard and gamepad).
    Math::Color disabled{0.78F, 0.78F, 0.78F, 0.5F};    ///< Not interactable.
    float fadeDuration = 0.1F; ///< Seconds a click (pointer, Enter, gamepad) keeps showing `pressed`, 0..1.
};

/// @brief Registers the UI components with a component registry, for scene files, the inspector and MCP.
/// @param registry The registry.
void registerUiComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::GameUi

/// @brief Names of GameUi::UiScaleMode's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiScaleMode>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"constantPixelSize", "scaleWithScreen"};
};

/// @brief Names of GameUi::UiImageMode's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiImageMode>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"simple", "sliced"};
};

/// @brief Names of GameUi::UiAlignX's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiAlignX>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"left", "center", "right"};
};

/// @brief Names of GameUi::UiAlignY's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiAlignY>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"top", "middle", "bottom"};
};

/// @brief Names of GameUi::UiOverflow's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiOverflow>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"overflow", "clip"};
};

/// @brief Names of GameUi::UiLayoutKind's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiLayoutKind>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"horizontal", "vertical", "grid"};
};

/// @brief Names of GameUi::UiDirection's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiDirection>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 4> c_names{"leftToRight", "rightToLeft", "bottomToTop",
                                                             "topToBottom"};
};

/// @brief Names of GameUi::UiAlignment's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiAlignment>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 9> c_names{"topLeft",    "topCenter",    "topRight",
                                                             "middleLeft", "middleCenter", "middleRight",
                                                             "bottomLeft", "bottomCenter", "bottomRight"};
};
