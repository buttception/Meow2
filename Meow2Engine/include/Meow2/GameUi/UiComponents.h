#pragma once

/// @file
/// @brief The game UI components (Unity's uGUI model): a UiCanvas at the root, UiRect on every element (anchors,
///        pivot, size), UiImage, UiText, UiArc and UiBrackets to draw, UiLayoutGroup and UiLayoutElement to arrange
///        children, and the widgets: UiButton, UiToggle, UiSlider, UiProgressBar, tinted by UiColorTint. A
///        UiWorldCanvas puts a canvas in the world, UiEffects distorts it; a UiFollow keeps an element on an entity.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

/// @brief Which way a canvas in the world faces.
enum class UiFacing : std::uint8_t
{
    Fixed,         ///< As its entity is turned.
    Camera,        ///< Always flat towards whichever camera draws it (a health bar over a character).
    CameraUpright, ///< Turned towards the camera, but kept upright (a sign that stays standing).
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

/// @brief Beside a UiCanvas: the canvas is a panel in the world instead of over the screen. A component: plain data.
///
/// The panel is centred on its entity, in the entity's XY plane, and is read looking along +Z (as sprites are); from
/// behind it shows mirrored. The canvas's own scaling is ignored: the page is always `width × unitsPerMeter` by
/// `height × unitsPerMeter` units. What's in front of it in the scene hides it. Widgets on it work with the pointer.
struct UiWorldCanvas
{
    float width = 1.6F;                ///< Metres across, along the bend when curved; > 0. The entity's scale counts.
    float height = 0.9F;               ///< Metres up; > 0.
    float unitsPerMeter = 1000.0F;     ///< Canvas units in a metre: how big the same elements come out; > 0.
    float curve = 0.0F;                ///< Degrees of bend around the vertical axis, −350..350: 0 flat; positive
                                       ///< brings the sides towards the reader, as a cockpit's screens do.
    UiFacing facing = UiFacing::Fixed; ///< Whether it turns to the camera.
    bool onTop = false;                ///< Drawn over the scene instead of hidden by what's in front of it.
    float brightness = 1.0F;           ///< Multiplies its colours; above 1 it glows, with the scene's bloom; ≥ 0.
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

/// @brief Draws a ring, a part of one or a pie, in the largest circle that fits the element's rectangle. A component:
///        plain data.
///
/// As a slider's or progress bar's fill it's filled by the value (its `fill`) instead of being stretched.
struct UiArc
{
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour and opacity.
    float startAngle = 0.0F;                   ///< Where it starts, degrees clockwise from the top.
    float sweep = 360.0F;                      ///< How far it goes, −360..360 degrees; negative: anticlockwise.
    float thickness = 10.0F;                   ///< The ring's width inwards, canvas units; 0: a pie.
    float fill = 1.0F;                         ///< How much of the sweep is drawn, from its start, 0..1.
};

/// @brief Beside a UiCanvas: distorts its picture, on the screen or in the world. A component: plain data.
///
/// Only the picture: layout and scripts see the canvas as if it weren't there, and the pointer is moved back through
/// the bulge, so a button is clicked where it shows. Waves and glitches move while the game runs.
struct UiEffects
{
    float colorFringe = 0.0F;  ///< Chromatic aberration: how far red and blue come apart at the corners, canvas units;
                               ///< none in the middle, as through a lens.
    float colorSplit = 0.0F;   ///< The same everywhere and only sideways, canvas units.
    float lens = 0.0F;         ///< Above 0 the picture bulges like an old screen, below it's pinched; −0.3..1.
    float waveSize = 0.0F;     ///< How far rows sway sideways, canvas units; ≥ 0.
    float waveLength = 200.0F; ///< From one wave to the next, down the canvas, canvas units; > 0.
    float waveSpeed = 0.5F;    ///< Waves that pass in a second; negative: the other way.
    float glitch = 0.0F;       ///< How far random strips jump sideways, 12 times a second, canvas units; ≥ 0.
};

/// @brief Draws the four corners of a frame around the element's rectangle, as around a target. A component: plain
///        data.
struct UiBrackets
{
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour and opacity.
    float length = 24.0F;                      ///< Each arm's length, canvas units; at most a third of its side.
    float thickness = 3.0F;                    ///< Each arm's width, canvas units.
};

/// @brief Keeps an element of a screen canvas where an entity is on screen: a name over a character, brackets around a
///        target, an arrow at the edge towards something out of view. A component: plain data.
///
/// The element's pivot goes to the target's place; its anchors and x, y are ignored. Nothing is written to the element:
/// where it goes is worked out each frame for the camera that shows the game. Without a target it stays where its
/// UiRect puts it while editing, and is hidden while the game runs.
struct UiFollow
{
    entt::entity target = entt::null;  ///< The entity; none: nothing to follow.
    Math::Vec3 offset{};               ///< Added to the target's place, metres along the world's axes (up: above it).
    bool fit = false;                  ///< Sized to the target's meshes as seen; its middle is then their middle.
    float padding = 12.0F;             ///< Fit: canvas units kept free on each side.
    float minSize = 48.0F;             ///< Fit: the least width and height, canvas units.
    float maxDistance = 0.0F;          ///< Hidden further from the camera than this, metres; 0: never.
    bool stayOnScreen = false;         ///< Out of view it waits at the screen's edge instead of being hidden.
    float edgeMargin = 60.0F;          ///< StayOnScreen: how far inside the edge, canvas units.
    entt::entity frame = entt::null;   ///< An element under it shown only while the target is in view; optional.
    entt::entity pointer = entt::null; ///< One shown only at the edge, whose UiArc is turned so the top of the circle
                                       ///< points to the target; optional.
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

/// @brief Clips everything under its element to the element's rectangle (Unity's RectMask2D): a scroll view's
///        viewport, a panel whose children shouldn't spill out. A component: plain data.
struct UiMask
{
    bool enabled = true; ///< Off, children draw outside it again.
};

/// @brief Where the focus goes from a widget on left, right, up and down, instead of the nearest widget that way.
///        A component on the widget: plain data.
struct UiNavigation
{
    entt::entity up = entt::null;    ///< Up; none: the nearest widget above.
    entt::entity down = entt::null;  ///< Down; none: the nearest below.
    entt::entity left = entt::null;  ///< Left; none: the nearest to the left.
    entt::entity right = entt::null; ///< Right; none: the nearest to the right.
};

/// @brief What an input field accepts as it's typed.
enum class UiContentType : std::uint8_t
{
    Standard,     ///< Anything.
    Integer,      ///< Digits, with a '-' first.
    Decimal,      ///< Digits, one '.', with a '-' first.
    Alphanumeric, ///< ASCII letters and digits.
    Password,     ///< Anything, drawn as '*'.
    Pin,          ///< Digits, drawn as '*'.
};

/// @brief Lines in an input field.
enum class UiLineType : std::uint8_t
{
    SingleLine, ///< Enter submits (scripts' `onSubmit(text)`).
    MultiLine,  ///< Enter starts a new line; the field submits when it loses the focus.
};

/// @brief A text box the player types into. It shows `text` in its text element (or the placeholder while empty),
///        and calls `onTextChanged(text)` on each edit and `onSubmit(text)` on Enter in its scripts. A component:
///        plain data.
///
/// Focusing it (a click, or submit while focused) starts editing: typing, Backspace and Delete, the arrows, Home and
/// End, Shift to select, Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V; a click places the caret, dragging selects; Escape puts
/// back the text it had when editing started.
struct UiInputField
{
    std::string text{};                                  ///< What's typed, UTF-8.
    entt::entity textElement = entt::null;               ///< Its UiText shows the text (with rich text off).
    entt::entity placeholder = entt::null;               ///< Shown while the text is empty; none: nothing.
    UiContentType contentType = UiContentType::Standard; ///< What may be typed.
    UiLineType lineType = UiLineType::SingleLine;        ///< One line or several.
    std::int32_t characterLimit = 0;                     ///< Most characters (code points); 0: no limit.
    std::string characterPattern{}; ///< A regex every typed character must match (e.g. `[a-f0-9]`); empty: any.
    std::string validPattern{};     ///< A regex the whole text must match for `valid`; empty: always valid.
    bool valid = true;              ///< Whether the text matches `validPattern` (kept up to date).
    bool readOnly = false;          ///< Can be focused, selected and copied, not changed.
    bool interactable = true;       ///< Off, it ignores the pointer and focus.
    Math::Color caretColor{1.0F, 1.0F, 1.0F, 1.0F};       ///< The caret's colour.
    Math::Color selectionColor{0.65F, 0.8F, 1.0F, 0.75F}; ///< Behind selected text.
};

/// @brief Scrolls a content element inside a masked viewport, by dragging, the mouse wheel, scrollbars (sliders) and
///        the focus moving onto a hidden widget. A component: plain data.
///
/// The content's UiRect is moved; its scrollable size is the box around it and everything under it, so a layout
/// group's children count. Put a UiMask on the viewport.
struct UiScrollRect
{
    entt::entity content = entt::null;       ///< What moves; anchor it to the viewport's top-left.
    entt::entity viewport = entt::null;      ///< What it's seen through; none: the scroll rect itself.
    bool horizontal = false;                 ///< Scrolls left and right.
    bool vertical = true;                    ///< Scrolls up and down.
    float scrollX = 0.0F;                    ///< How far it's scrolled right, canvas units (0 at the left).
    float scrollY = 0.0F;                    ///< How far it's scrolled down, canvas units (0 at the top).
    float wheelSpeed = 40.0F;                ///< Canvas units per notch of the mouse wheel.
    entt::entity horizontalBar = entt::null; ///< A UiSlider (0..1) kept in step both ways; none: no bar.
    entt::entity verticalBar = entt::null;   ///< A UiSlider (0..1; 1 at the top, BottomToTop) kept in step; none.
};

/// @brief A drop-down: a button showing the chosen option that opens a list of the others. Choosing one sets
///        `value` and calls `onValueChanged(index)` in its scripts. A component: plain data.
///
/// The list is the `list` element (hidden while closed); on opening, one item per option is made from
/// `itemTemplate` (a hidden child of the list with a UiButton, and a UiText on it or a child), placed one under the
/// other and removed on closing. The template's own UiRect gives each item's height.
struct UiDropdown
{
    std::vector<std::string> options{};     ///< The choices, in order.
    std::int32_t value = 0;                 ///< The chosen option's index.
    entt::entity caption = entt::null;      ///< Its UiText shows the chosen option; none: nothing.
    entt::entity list = entt::null;         ///< Shown while open.
    entt::entity itemTemplate = entt::null; ///< Copied per option.
    bool interactable = true;               ///< Off, it ignores the pointer and focus.
};

/// @brief One item of an open drop-down's list (or a part of one, such as its label), made from the template while
///        the list is open. Never saved, and outside the transform hierarchy: `parent` is its place in the UI
///        tree instead of a Scene::Parent. A component: plain data.
struct UiDropdownItem
{
    entt::entity dropdown = entt::null; ///< Its drop-down.
    std::int32_t index = 0;             ///< Which option it is.
    entt::entity parent = entt::null;   ///< The element it's under: the list, or (for a part) its item.
};

/// @brief Registers the UI components with a component registry, for scene files, the inspector and MCP.
/// @param registry The registry.
void registerUiComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::GameUi

/// @brief Names of GameUi::UiContentType's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiContentType>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 6> c_names{"standard",     "integer",  "decimal",
                                                             "alphanumeric", "password", "pin"};
};

/// @brief Names of GameUi::UiLineType's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiLineType>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"singleLine", "multiLine"};
};

/// @brief Names of GameUi::UiFacing's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::GameUi::UiFacing>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"fixed", "camera", "cameraUpright"};
};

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
