#pragma once

/// @file
/// @brief The UI view's page (the game screen shown in the editor viewport, zoomed and panned) and the Rect tool:
///        Unity's handles for moving, resizing, re-pivoting and re-anchoring a UI element. Plain maths, no Qt and no
///        GPU; the handles are drawn as UI quads.

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
/// @brief How the UI view shows the game screen (the "page") in the editor viewport. Plain data.
///
/// Page pixels are the game screen's (y down from its top-left); viewport pixels are the editor viewport's. A page
/// pixel p is at `offset + p × zoom` in the viewport.
struct UiPageView
{
    float pageWidth = 1920.0F;  ///< The game screen's width, pixels.
    float pageHeight = 1080.0F; ///< Its height.
    float zoom = 1.0F;          ///< Viewport pixels per page pixel.
    float offsetX = 0.0F;       ///< Where the page's top-left corner is in the viewport, pixels.
    float offsetY = 0.0F;       ///< The same, down.
};

/// @brief The zoom range of the UI view.
inline constexpr float c_minPageZoom = 0.05F;
inline constexpr float c_maxPageZoom = 20.0F; ///< @copydoc c_minPageZoom

/// @brief Fits the whole page into a viewport, centred, with a margin.
/// @param view           The page's size is kept; zoom and offset are set.
/// @param viewportWidth  Pixels.
/// @param viewportHeight Pixels.
/// @return The framed view.
[[nodiscard]] UiPageView framePage(UiPageView view, float viewportWidth, float viewportHeight);

/// @brief Zooms about a viewport point, which stays over the same page point.
/// @param view   The view.
/// @param factor How much bigger (> 1) or smaller (< 1); the zoom stays in c_minPageZoom..c_maxPageZoom.
/// @param x      The point, viewport pixels.
/// @param y      The point.
/// @return The zoomed view.
[[nodiscard]] UiPageView zoomPageAt(UiPageView view, float factor, float x, float y);

/// @brief A page rectangle in the viewport.
/// @param view The view.
/// @param box  Page pixels.
/// @return Viewport pixels.
[[nodiscard]] GameUi::UiBox pageToViewport(const UiPageView& view, const GameUi::UiBox& box);

/// @brief A viewport point on the page.
/// @param view The view.
/// @param x    Viewport pixels.
/// @param y    Viewport pixels.
/// @return Page pixels.
[[nodiscard]] std::pair<float, float> viewportToPage(const UiPageView& view, float x, float y);

/// @brief Moves the game UI's quads (laid out on the page) into the viewport: boxes, clips and text scales follow the
///        zoom, and every clip is cut to the page.
/// @param view       The view.
/// @param[in,out] quads From GameUi::buildUiQuads() at the page's size.
void quadsToViewport(const UiPageView& view, std::vector<GameUi::UiQuad>& quads);

/// @brief A part of the Rect tool the cursor can grab.
enum class RectHandle : std::uint8_t
{
    None,        ///< Nothing.
    Move,        ///< Inside the rectangle: moves it.
    Left,        ///< The left edge: resizes across.
    Right,       ///< The right edge.
    Top,         ///< The top edge: resizes up and down.
    Bottom,      ///< The bottom edge.
    TopLeft,     ///< A corner: resizes both ways.
    TopRight,    ///< A corner.
    BottomLeft,  ///< A corner.
    BottomRight, ///< A corner.
    Pivot,       ///< The pivot: moves it, the rectangle stays.
    AnchorsBL,   ///< The bottom-left anchor (min x, min y): moves it, the rectangle stays.
    AnchorsBR,   ///< The bottom-right anchor (max x, min y).
    AnchorsTL,   ///< The top-left anchor (min x, max y).
    AnchorsTR,   ///< The top-right anchor (max x, max y).
};

/// @brief The element the Rect tool edits. Plain data.
struct RectTarget
{
    GameUi::UiRect rect{};       ///< Its settings now.
    GameUi::UiUnitRect parent{}; ///< Its parent's rectangle, canvas units.
    float scale = 1.0F;          ///< Page pixels per canvas unit.
    bool placedByGroup = false;  ///< A layout group places it: only its outline is shown, nothing can be grabbed.
};

/// @brief Modifier keys while dragging. Plain data.
struct RectDragKeys
{
    bool snap = false;       ///< Ctrl: moves and sizes in whole steps of c_snapUnits, the pivot to 0, ½ or 1.
    bool symmetric = false;  ///< Alt: an edge or corner resizes about the centre (the opposite side moves too).
    bool keepAspect = false; ///< Shift: a corner keeps the rectangle's proportions.
};

/// @brief Unity's Rect tool for one UI element, in the editor viewport's UI view.
///
/// - **Handles:** the rectangle's outline, a square at each corner and edge middle (resize), the pivot (a hollow
///   square; moving it keeps the rectangle where it is), and the anchors: a small square at each anchor corner,
///   pointing away from it (four overlapping squares when the anchors meet at a point). Inside the rectangle moves it.
///   The parent's outline is drawn faintly, since that's what the anchors are fractions of.
/// - **Hit tests** are in viewport pixels within c_hitPixels: the anchors first, then the pivot, corners, edges and
///   the inside.
/// - **Dragging** works from the element's settings when the drag began and returns new settings (the caller runs
///   `ui.setRect`): the cursor is turned into canvas units, the rectangle changed there and fitted back
///   (GameUi::fitRect()), so the anchors and pivot stay what they were unless they're what's dragged. Anchors
///   magnetise to the parent's edges and middle within c_magnetPixels; when the four meet at a point, any of them
///   moves them together.
/// @par Thread safety
/// Not thread-safe.
class RectTool
{
public:
    static constexpr float c_hitPixels = 7.0F;    ///< How close the cursor must be to grab a handle.
    static constexpr float c_handlePixels = 8.0F; ///< A resize handle's size.
    static constexpr float c_anchorPixels = 7.0F; ///< An anchor handle's size.
    static constexpr float c_pivotPixels = 10.0F; ///< The pivot's size.
    static constexpr float c_snapUnits = 10.0F;   ///< Ctrl's step for moves and sizes, canvas units.
    static constexpr float c_magnetPixels = 6.0F; ///< Anchors snap to the parent's edges and middle this close.

    /// @brief The element's rectangle in the viewport.
    /// @param view   The page view.
    /// @param target The element.
    /// @return Viewport pixels.
    [[nodiscard]] static GameUi::UiBox elementBox(const UiPageView& view, const RectTarget& target);

    /// @brief The handle under the cursor.
    /// @param view   The page view.
    /// @param target The element.
    /// @param x      The cursor, viewport pixels.
    /// @param y      The cursor.
    /// @return The handle, or None (always None for an element a layout group places).
    [[nodiscard]] static RectHandle hitTest(const UiPageView& view, const RectTarget& target, float x, float y);

    /// @brief What to draw, in viewport pixels: solid quads, clipped to `clip`.
    /// @param view      The page view.
    /// @param target    The element.
    /// @param highlight The hovered or dragged handle, drawn brighter.
    /// @param clip      What they may draw in (the viewport).
    /// @return The quads.
    [[nodiscard]] static std::vector<GameUi::UiQuad> shapes(const UiPageView& view, const RectTarget& target,
                                                            RectHandle highlight, const GameUi::UiBox& clip);

    /// @brief Starts dragging a handle.
    /// @param view   The page view.
    /// @param target The element now.
    /// @param handle What was grabbed (from hitTest()); None does nothing.
    /// @param x      The cursor, viewport pixels.
    /// @param y      The cursor.
    /// @return True if a drag started.
    bool beginDrag(const UiPageView& view, const RectTarget& target, RectHandle handle, float x, float y);

    /// @brief The settings for the cursor's position in the drag.
    /// @param view The page view (it may have been zoomed or panned since the drag began).
    /// @param x    The cursor, viewport pixels.
    /// @param y    The cursor.
    /// @param keys Modifier keys.
    /// @return The new settings, or nothing when not dragging.
    [[nodiscard]] std::optional<GameUi::UiRect> drag(const UiPageView& view, float x, float y,
                                                     const RectDragKeys& keys) const;

    /// @brief Ends the drag.
    void endDrag()
    {
        m_handle = RectHandle::None;
    }

    /// @brief The handle being dragged.
    /// @return It, or None.
    [[nodiscard]] RectHandle dragged() const
    {
        return m_handle;
    }

    /// @brief The settings when the drag began.
    /// @return Them (meaningless when not dragging).
    [[nodiscard]] const GameUi::UiRect& dragStart() const
    {
        return m_start.rect;
    }

private:
    RectHandle m_handle = RectHandle::None; ///< Being dragged.
    RectTarget m_start{};                   ///< The element when the drag began.
    float m_grabX = 0.0F;                   ///< Where it was grabbed, canvas units.
    float m_grabY = 0.0F;
};
} // namespace Meow2::Editor
