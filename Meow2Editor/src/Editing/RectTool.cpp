/// @file
/// @brief The UI view's page and the Rect tool (RectTool.h).

#include "Editing/RectTool.h"

#include <Meow2/GameUi/UiRectEdit.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace Meow2::Editor
{
namespace
{
using GameUi::UiBox;
using GameUi::UiUnitRect;

constexpr Math::Color c_outline{.r = 0.25F, .g = 0.6F, .b = 1.0F, .a = 1.0F};    ///< The rectangle and handle edges.
constexpr Math::Color c_handle{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 1.0F};      ///< Handle fills.
constexpr Math::Color c_hot{.r = 1.0F, .g = 0.85F, .b = 0.1F, .a = 1.0F};        ///< The hovered or dragged handle.
constexpr Math::Color c_parent{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 0.3F};      ///< The parent's outline.
constexpr Math::Color c_placed{.r = 0.6F, .g = 0.6F, .b = 0.65F, .a = 1.0F};     ///< Outline of a group-placed one.
constexpr Math::Color c_anchorEdge{.r = 0.1F, .g = 0.1F, .b = 0.12F, .a = 1.0F}; ///< Anchor handle borders.

/// @brief A viewport point. Plain data.
struct Point
{
    float x = 0.0F; ///< Right.
    float y = 0.0F; ///< Down.
};

/// @brief Canvas units to page pixels to viewport pixels.
UiBox unitsToViewport(const UiPageView& view, const UiUnitRect& rect, float scale)
{
    return pageToViewport(view, GameUi::unitsToBox(rect, scale, view.pageHeight));
}

/// @brief A point in canvas units, in the viewport.
Point unitPointToViewport(const UiPageView& view, float x, float y, float scale)
{
    return {.x = view.offsetX + x * scale * view.zoom, .y = view.offsetY + (view.pageHeight - y * scale) * view.zoom};
}

/// @brief A viewport point in canvas units.
Point viewportToUnits(const UiPageView& view, float x, float y, float scale)
{
    const auto [pageX, pageY] = viewportToPage(view, x, y);
    return {.x = pageX / scale, .y = (view.pageHeight - pageY) / scale};
}

/// @brief A square centred on a point.
UiBox square(Point centre, float size)
{
    return {.x = centre.x - size * 0.5F, .y = centre.y - size * 0.5F, .width = size, .height = size};
}

/// @brief Whether a point is within a square of `size` around `centre`, plus a little slack.
bool within(Point centre, float size, float x, float y)
{
    const float reach = size * 0.5F + 2.0F;
    return std::abs(x - centre.x) <= reach && std::abs(y - centre.y) <= reach;
}

/// @brief The four anchor handles' points (the anchors) and where each square sits (pointing away), in BL, BR, TL, TR
///        order (RectHandle::AnchorsBL onwards).
std::array<std::pair<Point, Point>, 4> anchorHandles(const UiPageView& view, const RectTarget& target)
{
    const GameUi::UiRect& rect = target.rect;
    const UiUnitRect& parent = target.parent;
    const auto at = [&](float fx, float fy)
    {
        return unitPointToViewport(view, parent.x + fx * parent.width, parent.y + fy * parent.height, target.scale);
    };
    const float offset = RectTool::c_anchorPixels * 1.5F; // clear of the pivot when the anchors sit on it
    const std::array<Point, 4> points{at(rect.anchorMinX, rect.anchorMinY), at(rect.anchorMaxX, rect.anchorMinY),
                                      at(rect.anchorMinX, rect.anchorMaxY), at(rect.anchorMaxX, rect.anchorMaxY)};
    // Away from the rectangle: left and down for the bottom-left anchor (y grows down in the viewport), and so on.
    const std::array<Point, 4> directions{Point{-1.0F, 1.0F}, Point{1.0F, 1.0F}, Point{-1.0F, -1.0F},
                                          Point{1.0F, -1.0F}};
    std::array<std::pair<Point, Point>, 4> out{};
    for (std::size_t i = 0; i < 4; ++i)
    {
        out.at(i) = {points.at(i), Point{.x = points.at(i).x + directions.at(i).x * offset,
                                         .y = points.at(i).y + directions.at(i).y * offset}};
    }
    return out;
}

/// @brief The pivot's point in the viewport.
Point pivotPoint(const UiPageView& view, const RectTarget& target)
{
    const UiUnitRect placed = GameUi::placeRect(target.rect, target.parent);
    return unitPointToViewport(view, placed.x + target.rect.pivotX * placed.width,
                               placed.y + target.rect.pivotY * placed.height, target.scale);
}

/// @brief The resize handles' points: corners, then edge middles, with their handles.
std::array<std::pair<RectHandle, Point>, 8> resizeHandles(const UiBox& box)
{
    const float left = box.x;
    const float right = box.x + box.width;
    const float top = box.y;
    const float bottom = box.y + box.height;
    const float middleX = box.x + box.width * 0.5F;
    const float middleY = box.y + box.height * 0.5F;
    return {{{RectHandle::TopLeft, {left, top}},
             {RectHandle::TopRight, {right, top}},
             {RectHandle::BottomLeft, {left, bottom}},
             {RectHandle::BottomRight, {right, bottom}},
             {RectHandle::Left, {left, middleY}},
             {RectHandle::Right, {right, middleY}},
             {RectHandle::Top, {middleX, top}},
             {RectHandle::Bottom, {middleX, bottom}}}};
}

/// @brief A solid quad.
GameUi::UiQuad solid(const UiBox& box, Math::Color color, const UiBox& clip)
{
    return GameUi::UiQuad{.box = box, .color = color, .kind = GameUi::UiQuadKind::Solid, .clip = clip};
}

/// @brief Four thin quads around a box.
void frame(std::vector<GameUi::UiQuad>& out, const UiBox& box, float thickness, Math::Color color, const UiBox& clip)
{
    out.push_back(solid({box.x, box.y, box.width, thickness}, color, clip));
    out.push_back(solid({box.x, box.y + box.height - thickness, box.width, thickness}, color, clip));
    out.push_back(solid({box.x, box.y, thickness, box.height}, color, clip));
    out.push_back(solid({box.x + box.width - thickness, box.y, thickness, box.height}, color, clip));
}

/// @brief Rounds to whole steps.
float snapTo(float value, float step)
{
    return std::round(value / step) * step;
}
} // namespace

UiPageView framePage(UiPageView view, float viewportWidth, float viewportHeight)
{
    constexpr float c_margin = 0.9F; // of the viewport: room around the page to grab handles at its edges
    if (view.pageWidth <= 0.0F || view.pageHeight <= 0.0F || viewportWidth <= 0.0F || viewportHeight <= 0.0F)
    {
        return view;
    }
    view.zoom = std::clamp(std::min(viewportWidth / view.pageWidth, viewportHeight / view.pageHeight) * c_margin,
                           c_minPageZoom, c_maxPageZoom);
    view.offsetX = (viewportWidth - view.pageWidth * view.zoom) * 0.5F;
    view.offsetY = (viewportHeight - view.pageHeight * view.zoom) * 0.5F;
    return view;
}

UiPageView zoomPageAt(UiPageView view, float factor, float x, float y)
{
    const auto [pageX, pageY] = viewportToPage(view, x, y);
    view.zoom = std::clamp(view.zoom * factor, c_minPageZoom, c_maxPageZoom);
    view.offsetX = x - pageX * view.zoom; // the page point under the cursor stays under it
    view.offsetY = y - pageY * view.zoom;
    return view;
}

UiBox pageToViewport(const UiPageView& view, const UiBox& box)
{
    return {.x = view.offsetX + box.x * view.zoom,
            .y = view.offsetY + box.y * view.zoom,
            .width = box.width * view.zoom,
            .height = box.height * view.zoom};
}

std::pair<float, float> viewportToPage(const UiPageView& view, float x, float y)
{
    return {(x - view.offsetX) / view.zoom, (y - view.offsetY) / view.zoom};
}

void quadsToViewport(const UiPageView& view, std::vector<GameUi::UiQuad>& quads)
{
    const UiBox page = pageToViewport(view, {.x = 0.0F, .y = 0.0F, .width = view.pageWidth, .height = view.pageHeight});
    for (GameUi::UiQuad& quad : quads)
    {
        quad.box = pageToViewport(view, quad.box);
        UiBox clip = pageToViewport(view, quad.clip);
        // Nothing outside the page: the game's screen ends there.
        const float left = std::max(clip.x, page.x);
        const float top = std::max(clip.y, page.y);
        const float right = std::min(clip.x + clip.width, page.x + page.width);
        const float bottom = std::min(clip.y + clip.height, page.y + page.height);
        quad.clip = {
            .x = left, .y = top, .width = std::max(0.0F, right - left), .height = std::max(0.0F, bottom - top)};
        // Text's distance field and outline are in screen pixels: they grow with the zoom like everything else.
        quad.distanceScale *= view.zoom;
        quad.outlineWidth *= view.zoom;
        if (quad.kind == GameUi::UiQuadKind::Arc)
        {
            // An arc's radii and the offsets from its centre are pixels as well.
            quad.arc.x *= view.zoom;
            quad.arc.y *= view.zoom;
            quad.uv0 = {quad.uv0.x * view.zoom, quad.uv0.y * view.zoom};
            quad.uv1 = {quad.uv1.x * view.zoom, quad.uv1.y * view.zoom};
        }
    }
}

UiBox RectTool::elementBox(const UiPageView& view, const RectTarget& target)
{
    return unitsToViewport(view, GameUi::placeRect(target.rect, target.parent), target.scale);
}

RectHandle RectTool::hitTest(const UiPageView& view, const RectTarget& target, float x, float y)
{
    if (target.placedByGroup)
    {
        return RectHandle::None;
    }
    const std::array<std::pair<Point, Point>, 4> anchors = anchorHandles(view, target);
    for (std::size_t i = 0; i < anchors.size(); ++i)
    {
        if (within(anchors.at(i).second, c_anchorPixels, x, y))
        {
            return static_cast<RectHandle>(static_cast<std::uint8_t>(RectHandle::AnchorsBL) + i);
        }
    }
    if (within(pivotPoint(view, target), c_pivotPixels, x, y))
    {
        return RectHandle::Pivot;
    }
    const UiBox box = elementBox(view, target);
    for (const auto& [handle, point] : resizeHandles(box))
    {
        if (std::abs(x - point.x) <= c_hitPixels && std::abs(y - point.y) <= c_hitPixels)
        {
            return handle;
        }
    }
    // Along an edge (not only its middle square).
    const bool acrossInside = x >= box.x && x <= box.x + box.width;
    const bool downInside = y >= box.y && y <= box.y + box.height;
    if (downInside && std::abs(x - box.x) <= c_hitPixels)
    {
        return RectHandle::Left;
    }
    if (downInside && std::abs(x - (box.x + box.width)) <= c_hitPixels)
    {
        return RectHandle::Right;
    }
    if (acrossInside && std::abs(y - box.y) <= c_hitPixels)
    {
        return RectHandle::Top;
    }
    if (acrossInside && std::abs(y - (box.y + box.height)) <= c_hitPixels)
    {
        return RectHandle::Bottom;
    }
    return acrossInside && downInside ? RectHandle::Move : RectHandle::None;
}

std::vector<GameUi::UiQuad> RectTool::shapes(const UiPageView& view, const RectTarget& target, RectHandle highlight,
                                             const UiBox& clip)
{
    std::vector<GameUi::UiQuad> out;
    const UiBox box = elementBox(view, target);
    frame(out, unitsToViewport(view, target.parent, target.scale), 1.0F, c_parent, clip);
    if (target.placedByGroup)
    {
        frame(out, box, 1.0F, c_placed, clip); // its group places it: nothing to grab
        return out;
    }
    frame(out, box, highlight == RectHandle::Move ? 2.0F : 1.0F, c_outline, clip);
    for (const auto& [handle, point] : resizeHandles(box))
    {
        out.push_back(solid(square(point, c_handlePixels), c_outline, clip));
        out.push_back(solid(square(point, c_handlePixels - 2.0F), handle == highlight ? c_hot : c_handle, clip));
    }
    const std::array<std::pair<Point, Point>, 4> anchors = anchorHandles(view, target);
    for (std::size_t i = 0; i < anchors.size(); ++i)
    {
        const auto handle = static_cast<RectHandle>(static_cast<std::uint8_t>(RectHandle::AnchorsBL) + i);
        const Point at = anchors.at(i).second;
        out.push_back(solid(square(at, c_anchorPixels), c_anchorEdge, clip));
        out.push_back(solid(square(at, c_anchorPixels - 2.0F), handle == highlight ? c_hot : c_handle, clip));
    }
    const UiBox pivot = square(pivotPoint(view, target), c_pivotPixels);
    frame(out, pivot, 2.0F, highlight == RectHandle::Pivot ? c_hot : c_outline, clip);
    return out;
}

bool RectTool::beginDrag(const UiPageView& view, const RectTarget& target, RectHandle handle, float x, float y)
{
    if (handle == RectHandle::None || target.placedByGroup || target.scale <= 0.0F)
    {
        return false;
    }
    m_handle = handle;
    m_start = target;
    const Point grab = viewportToUnits(view, x, y, target.scale);
    m_grabX = grab.x;
    m_grabY = grab.y;
    return true;
}

std::optional<GameUi::UiRect> RectTool::drag(const UiPageView& view, float x, float y, const RectDragKeys& keys) const
{
    if (m_handle == RectHandle::None)
    {
        return std::nullopt;
    }
    const Point cursor = viewportToUnits(view, x, y, m_start.scale);
    float dx = cursor.x - m_grabX;
    float dy = cursor.y - m_grabY;
    if (keys.snap)
    {
        dx = snapTo(dx, c_snapUnits);
        dy = snapTo(dy, c_snapUnits);
    }
    GameUi::UiRect rect = m_start.rect;
    const UiUnitRect& parent = m_start.parent;
    const UiUnitRect placed = GameUi::placeRect(rect, parent);

    switch (m_handle)
    {
        case RectHandle::None:
            return std::nullopt;
        case RectHandle::Move:
            return GameUi::fitRect(rect, {placed.x + dx, placed.y + dy, placed.width, placed.height}, parent);
        case RectHandle::Pivot:
        {
            // The pivot as a fraction of the rectangle; the rectangle itself stays put.
            if (placed.width > 0.0F)
            {
                rect.pivotX = (cursor.x - placed.x) / placed.width;
            }
            if (placed.height > 0.0F)
            {
                rect.pivotY = (cursor.y - placed.y) / placed.height;
            }
            if (keys.snap)
            {
                rect.pivotX = snapTo(rect.pivotX, 0.5F);
                rect.pivotY = snapTo(rect.pivotY, 0.5F);
            }
            return GameUi::fitRect(rect, placed, parent);
        }
        case RectHandle::AnchorsBL:
        case RectHandle::AnchorsBR:
        case RectHandle::AnchorsTL:
        case RectHandle::AnchorsTR:
        {
            // The cursor as a fraction of the parent, pulled to its edges and middle when close (in viewport pixels).
            const float pixelsPerUnit = m_start.scale * view.zoom;
            const auto fraction = [&](float at, float start, float size)
            {
                if (size <= 0.0F)
                {
                    return 0.0F;
                }
                float value = std::clamp((at - start) / size, 0.0F, 1.0F);
                if (keys.snap)
                {
                    value = snapTo(value, 0.05F);
                }
                for (const float magnet : {0.0F, 0.5F, 1.0F})
                {
                    if (std::abs(value - magnet) * size * pixelsPerUnit <= c_magnetPixels)
                    {
                        value = magnet;
                    }
                }
                return value;
            };
            const float fx = fraction(cursor.x, parent.x, parent.width);
            const float fy = fraction(cursor.y, parent.y, parent.height);
            const bool together = rect.anchorMinX == rect.anchorMaxX && rect.anchorMinY == rect.anchorMaxY;
            if (together)
            {
                // Anchors at one point move as one (Unity's anchor centre).
                rect.anchorMinX = rect.anchorMaxX = fx;
                rect.anchorMinY = rect.anchorMaxY = fy;
            }
            else
            {
                const bool maxX = m_handle == RectHandle::AnchorsBR || m_handle == RectHandle::AnchorsTR;
                const bool maxY = m_handle == RectHandle::AnchorsTL || m_handle == RectHandle::AnchorsTR;
                // A min anchor never passes its max (and the reverse): it stops at it.
                if (maxX)
                {
                    rect.anchorMaxX = std::max(fx, rect.anchorMinX);
                }
                else
                {
                    rect.anchorMinX = std::min(fx, rect.anchorMaxX);
                }
                if (maxY)
                {
                    rect.anchorMaxY = std::max(fy, rect.anchorMinY);
                }
                else
                {
                    rect.anchorMinY = std::min(fy, rect.anchorMaxY);
                }
            }
            return GameUi::fitRect(rect, placed, parent);
        }
        case RectHandle::Left:
        case RectHandle::Right:
        case RectHandle::Top:
        case RectHandle::Bottom:
        case RectHandle::TopLeft:
        case RectHandle::TopRight:
        case RectHandle::BottomLeft:
        case RectHandle::BottomRight:
            break;
    }

    // Resizing: move the grabbed edges (in canvas units, y up), the opposite ones too with Alt.
    const RectHandle h = m_handle;
    const bool movesLeft = h == RectHandle::Left || h == RectHandle::TopLeft || h == RectHandle::BottomLeft;
    const bool movesRight = h == RectHandle::Right || h == RectHandle::TopRight || h == RectHandle::BottomRight;
    const bool movesTop = h == RectHandle::Top || h == RectHandle::TopLeft || h == RectHandle::TopRight;
    const bool movesBottom = h == RectHandle::Bottom || h == RectHandle::BottomLeft || h == RectHandle::BottomRight;
    float left = placed.x;
    float right = placed.x + placed.width;
    float bottom = placed.y;
    float top = placed.y + placed.height;
    if (movesLeft)
    {
        left += dx;
        right -= keys.symmetric ? dx : 0.0F;
    }
    if (movesRight)
    {
        right += dx;
        left -= keys.symmetric ? dx : 0.0F;
    }
    if (movesTop)
    {
        top += dy;
        bottom -= keys.symmetric ? dy : 0.0F;
    }
    if (movesBottom)
    {
        bottom += dy;
        top -= keys.symmetric ? dy : 0.0F;
    }
    // No negative sizes: an edge stops at the one opposite.
    if (right < left)
    {
        (movesLeft ? left : right) = movesLeft ? right : left;
    }
    if (top < bottom)
    {
        (movesBottom ? bottom : top) = movesBottom ? top : bottom;
    }
    const bool corner = (movesLeft || movesRight) && (movesTop || movesBottom);
    if (keys.keepAspect && corner && placed.width > 0.0F && placed.height > 0.0F)
    {
        // The larger of the two changes wins, the other follows it.
        const float factor = std::max((right - left) / placed.width, (top - bottom) / placed.height);
        const float width = placed.width * factor;
        const float height = placed.height * factor;
        if (keys.symmetric)
        {
            const float centreX = placed.x + placed.width * 0.5F;
            const float centreY = placed.y + placed.height * 0.5F;
            left = centreX - width * 0.5F;
            right = centreX + width * 0.5F;
            bottom = centreY - height * 0.5F;
            top = centreY + height * 0.5F;
        }
        else
        {
            (movesLeft ? left : right) = movesLeft ? right - width : left + width;
            (movesBottom ? bottom : top) = movesBottom ? top - height : bottom + height;
        }
    }
    return GameUi::fitRect(rect, {left, bottom, right - left, top - bottom}, parent);
}
} // namespace Meow2::Editor
