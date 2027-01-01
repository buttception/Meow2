/// @file
/// @brief Laying out the game UI (UiLayout.h).

#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Meow2::GameUi
{
namespace
{
/// @brief An element's children with a UiRect, by parent, each list in drawing order.
using ChildMap = std::unordered_map<entt::entity, std::vector<entt::entity>>;

/// @brief Builds the child lists, sorted by UiRect::order, then EntityId (so the order is the same every run).
ChildMap childrenOf(const Scene::Scene& scene)
{
    const Scene::Scene::Registry& registry = scene.registry();
    ChildMap children;
    // One component per view: a view of several on a const registry doesn't build with the engine's allocator
    // (EnTT default-constructs a placeholder storage, and ResourceAllocator has no default).
    for (const auto [entity, parent] : registry.view<const Scene::Parent>().each())
    {
        if (registry.all_of<UiRect>(entity))
        {
            children[parent.entity].push_back(entity);
        }
    }
    // An open drop-down's items are under its list through their own link, not the transform hierarchy.
    for (const auto [entity, item] : registry.view<const UiDropdownItem>().each())
    {
        if (registry.all_of<UiRect>(entity) && registry.valid(item.parent))
        {
            children[item.parent].push_back(entity);
        }
    }
    for (auto& [parent, list] : children)
    {
        std::ranges::sort(list,
                          [&](entt::entity a, entt::entity b)
                          {
                              const std::int32_t orderA = registry.get<UiRect>(a).order;
                              const std::int32_t orderB = registry.get<UiRect>(b).order;
                              return orderA != orderB ? orderA < orderB : scene.idOf(a) < scene.idOf(b);
                          });
    }
    return children;
}

/// @brief Whether an entity has a canvas above it (so it isn't a root canvas itself).
bool insideCanvas(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const Scene::Parent* parent = registry.try_get<Scene::Parent>(entity);
    while (parent != nullptr && registry.valid(parent->entity))
    {
        if (registry.all_of<UiCanvas>(parent->entity))
        {
            return true;
        }
        parent = registry.try_get<Scene::Parent>(parent->entity);
    }
    return false;
}

/// @brief Walks one canvas's tree, appending elements in drawing order.
class Walker
{
public:
    /// @brief Walks with these inputs; all must outlive the walker.
    Walker(const Scene::Scene& scene, const ChildMap& children, const std::unordered_set<entt::entity>& popups,
           float screenHeight, float scale, entt::entity canvas, std::vector<UiElement>& out,
           const UiPlacements* placements)
        : m_registry(scene.registry())
        , m_children(children)
        , m_popups(popups)
        , m_screenHeight(screenHeight)
        , m_scale(scale)
        , m_canvas(canvas)
        , m_out(out)
        , m_placements(placements)
    {
    }

    /// @brief Lays out the canvas: its tree first, then the pop-ups set aside while walking it, so they draw (and are
    ///        hit) on top of everything else in the canvas.
    /// @param rect   The canvas's rectangle in canvas units.
    /// @param screen The whole screen, the canvas's clip.
    void walkCanvas(const UiUnitRect& rect, const UiBox& screen)
    {
        visit(m_canvas, rect, 0, screen);
        // A pop-up may hold pop-ups of its own (a drop-down inside an open list): they go after it, in order.
        for (std::size_t i = 0; i < m_deferred.size(); ++i)
        {
            const Deferred popup = m_deferred[i];
            visit(popup.entity, popup.rect, popup.depth, screen, true);
        }
    }

    /// @brief Adds an element at `rect` (canvas units) and, after it, everything under it.
    /// @param popupNow Whether this is a pop-up being drawn after its canvas (rather than reached in the tree).
    void visit(entt::entity entity, const UiUnitRect& rect, std::uint32_t depth, const UiBox& clip,
               bool popupNow = false)
    {
        // A pop-up (an open drop-down's list) is placed by its parent but drawn after the whole canvas, unclipped by
        // the masks above it, as uGUI gives the list its own canvas: otherwise later siblings of the drop-down (a
        // label under it, a scroll view) would draw over the list and take its clicks.
        if (!popupNow && m_popups.contains(entity))
        {
            m_deferred.push_back({.entity = entity, .rect = rect, .depth = depth});
            return;
        }
        m_out.push_back({.entity = entity,
                         .canvas = m_canvas,
                         .box = toScreen(rect),
                         .clip = clip,
                         .scale = m_scale,
                         .depth = depth,
                         .popup = popupNow,
                         .turn = placementOf(entity) != nullptr ? placementOf(entity)->turn : 0.0F});
        const auto found = m_children.find(entity);
        if (found == m_children.end())
        {
            return;
        }
        std::vector<entt::entity> shown;
        for (const entt::entity child : found->second)
        {
            const UiPlacement* placement = placementOf(child);
            if (m_registry.get<UiRect>(child).visible && (placement == nullptr || !placement->hidden))
            {
                shown.push_back(child);
            }
        }
        std::vector<UiUnitRect> placed(shown.size());
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            placed[i] = placeRect(m_registry.get<UiRect>(shown[i]), rect);
        }
        if (const UiLayoutGroup* group = m_registry.try_get<UiLayoutGroup>(entity))
        {
            // The children the group places (not ignoring it), with their own size and settings.
            std::vector<std::pair<UiUnitRect, const UiLayoutElement*>> members;
            std::vector<std::size_t> indices;
            for (std::size_t i = 0; i < shown.size(); ++i)
            {
                const UiLayoutElement* element = m_registry.try_get<UiLayoutElement>(shown[i]);
                if (element == nullptr || !element->ignoreLayout)
                {
                    members.emplace_back(placed[i], element);
                    indices.push_back(i);
                }
            }
            const std::vector<UiUnitRect> arranged = arrangeGroup(*group, rect, members);
            for (std::size_t i = 0; i < indices.size(); ++i)
            {
                placed[indices[i]] = arranged[i];
            }
        }
        // Last, so that even a layout group's child goes where it's put.
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            if (const UiPlacement* placement = placementOf(shown[i]); placement != nullptr && placement->moved)
            {
                placed[i] = fromPlacement(*placement, m_registry.get<UiRect>(shown[i]), placed[i]);
            }
        }
        // A mask clips everything under it to its own rectangle, inside whatever clipped it already.
        UiBox childClip = clip;
        if (const UiMask* mask = m_registry.try_get<UiMask>(entity); mask != nullptr && mask->enabled)
        {
            const UiBox box = toScreen(rect);
            const float left = std::max(clip.x, box.x);
            const float top = std::max(clip.y, box.y);
            const float right = std::min(clip.x + clip.width, box.x + box.width);
            const float bottom = std::min(clip.y + clip.height, box.y + box.height);
            childClip = {
                .x = left, .y = top, .width = std::max(right - left, 0.0F), .height = std::max(bottom - top, 0.0F)};
        }
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            visit(shown[i], placed[i], depth + 1, childClip);
        }
    }

private:
    /// @brief Canvas units (y up from the bottom) to screen pixels (y down from the top).
    [[nodiscard]] UiBox toScreen(const UiUnitRect& rect) const
    {
        return {.x = rect.x * m_scale,
                .y = m_screenHeight - (rect.y + rect.height) * m_scale,
                .width = rect.width * m_scale,
                .height = rect.height * m_scale};
    }

    /// @brief What else places an element, or null.
    [[nodiscard]] const UiPlacement* placementOf(entt::entity entity) const
    {
        if (m_placements == nullptr)
        {
            return nullptr;
        }
        const auto found = m_placements->find(entity);
        return found != m_placements->end() ? &found->second : nullptr;
    }

    /// @brief A placement (pixels, y down) as a rectangle in canvas units around the element's pivot.
    [[nodiscard]] UiUnitRect fromPlacement(const UiPlacement& placement, const UiRect& rect,
                                           const UiUnitRect& own) const
    {
        const float width = placement.width > 0.0F ? placement.width / m_scale : own.width;
        const float height = placement.height > 0.0F ? placement.height / m_scale : own.height;
        return {.x = placement.x / m_scale - rect.pivotX * width,
                .y = (m_screenHeight - placement.y) / m_scale - rect.pivotY * height,
                .width = width,
                .height = height};
    }

    /// @brief A pop-up set aside until the canvas's tree is done.
    struct Deferred
    {
        entt::entity entity = entt::null; ///< The pop-up.
        UiUnitRect rect{};                ///< Where its parent placed it.
        std::uint32_t depth = 0;          ///< Its depth in the tree.
    };

    const Scene::Scene::Registry& m_registry;
    const ChildMap& m_children;
    const std::unordered_set<entt::entity>& m_popups; ///< Elements drawn after their canvas.
    std::vector<Deferred> m_deferred;                 ///< Pop-ups met so far, in tree order.
    float m_screenHeight;
    float m_scale;
    entt::entity m_canvas;
    std::vector<UiElement>& m_out;
    const UiPlacements* m_placements; ///< Elements placed by something else, or null.
};

/// @brief The lists of every drop-down (drawn only while open, so only open ones matter).
std::unordered_set<entt::entity> dropdownLists(const Scene::Scene::Registry& registry)
{
    std::unordered_set<entt::entity> popups;
    for (const auto [entity, dropdown] : registry.view<const UiDropdown>().each())
    {
        if (dropdown.list != entt::null)
        {
            popups.insert(dropdown.list);
        }
    }
    return popups;
}
} // namespace

float canvasScale(const UiCanvas& canvas, float screenWidth, float screenHeight) noexcept
{
    float scale = 1.0F;
    if (canvas.scaleMode == UiScaleMode::ConstantPixelSize)
    {
        scale = canvas.scale;
    }
    else if (canvas.referenceWidth > 0.0F && canvas.referenceHeight > 0.0F && screenWidth > 0.0F && screenHeight > 0.0F)
    {
        // Averaged in log space (Unity's CanvasScaler): halfway between a 2× wider and a 2× narrower fit is 1×.
        const float match = std::clamp(canvas.match, 0.0F, 1.0F);
        const float logWidth = std::log2(screenWidth / canvas.referenceWidth);
        const float logHeight = std::log2(screenHeight / canvas.referenceHeight);
        scale = std::exp2(logWidth + (logHeight - logWidth) * match);
    }
    return scale > 0.0F && std::isfinite(scale) ? scale : 1.0F;
}

UiUnitRect placeRect(const UiRect& rect, const UiUnitRect& parent) noexcept
{
    const float minX = parent.x + rect.anchorMinX * parent.width;
    const float minY = parent.y + rect.anchorMinY * parent.height;
    const float maxX = parent.x + rect.anchorMaxX * parent.width;
    const float maxY = parent.y + rect.anchorMaxY * parent.height;
    const float width = (maxX - minX) + rect.width;
    const float height = (maxY - minY) + rect.height;
    // The pivot sits at the same fraction between the anchors as it does across the rectangle, plus the offset.
    const float pivotX = minX + (maxX - minX) * rect.pivotX + rect.x;
    const float pivotY = minY + (maxY - minY) * rect.pivotY + rect.y;
    return {.x = pivotX - rect.pivotX * width, .y = pivotY - rect.pivotY * height, .width = width, .height = height};
}

std::vector<UiUnitRect> arrangeGroup(const UiLayoutGroup& group, const UiUnitRect& parent,
                                     const std::vector<std::pair<UiUnitRect, const UiLayoutElement*>>& children)
{
    std::vector<UiUnitRect> out(children.size());
    if (children.empty())
    {
        return out;
    }
    const UiUnitRect inner{.x = parent.x + group.paddingLeft,
                           .y = parent.y + group.paddingBottom,
                           .width = parent.width - group.paddingLeft - group.paddingRight,
                           .height = parent.height - group.paddingTop - group.paddingBottom};
    // The alignment as fractions: 0 left (top), 0.5 centre, 1 right (bottom).
    const auto alignment = static_cast<std::uint32_t>(group.childAlignment);
    const float across = static_cast<float>(alignment % 3) * 0.5F;
    const float down = static_cast<float>(alignment / 3) * 0.5F;
    const auto count = static_cast<float>(children.size());
    const auto preferredWidth = [](const std::pair<UiUnitRect, const UiLayoutElement*>& child)
    {
        return child.second != nullptr && child.second->preferredWidth > 0.0F ? child.second->preferredWidth
                                                                              : child.first.width;
    };
    const auto preferredHeight = [](const std::pair<UiUnitRect, const UiLayoutElement*>& child)
    {
        return child.second != nullptr && child.second->preferredHeight > 0.0F ? child.second->preferredHeight
                                                                               : child.first.height;
    };

    if (group.kind == UiLayoutKind::Grid)
    {
        const float cellWidth = std::max(group.cellWidth, 0.0F);
        const float cellHeight = std::max(group.cellHeight, 0.0F);
        const std::size_t columns =
            group.columns > 0
                ? static_cast<std::size_t>(group.columns)
                : static_cast<std::size_t>(std::max(
                      1.0F, std::floor((inner.width + group.spacing) / std::max(cellWidth + group.spacing, 1e-3F))));
        const std::size_t used = std::min(columns, children.size());
        const std::size_t rows = (children.size() + columns - 1) / columns;
        const float blockWidth = static_cast<float>(used) * cellWidth + static_cast<float>(used - 1) * group.spacing;
        const float blockHeight = static_cast<float>(rows) * cellHeight + static_cast<float>(rows - 1) * group.spacing;
        const float left = inner.x + std::max(inner.width - blockWidth, 0.0F) * across;
        const float top = inner.y + inner.height - std::max(inner.height - blockHeight, 0.0F) * down;
        for (std::size_t i = 0; i < children.size(); ++i)
        {
            const auto column = static_cast<float>(i % columns);
            const auto row = static_cast<float>(i / columns);
            out[i] = {.x = left + column * (cellWidth + group.spacing),
                      .y = top - (row + 1.0F) * cellHeight - row * group.spacing,
                      .width = cellWidth,
                      .height = cellHeight};
        }
        return out;
    }

    const bool row = group.kind == UiLayoutKind::Horizontal;
    // Sizes along the line, then the spare space shared by flexibility (or left over and placed by the alignment).
    std::vector<float> sizes(children.size());
    float total = group.spacing * (count - 1.0F);
    float flexible = 0.0F;
    for (std::size_t i = 0; i < children.size(); ++i)
    {
        sizes[i] = std::max(row ? preferredWidth(children[i]) : preferredHeight(children[i]), 0.0F);
        total += sizes[i];
        if (const UiLayoutElement* element = children[i].second)
        {
            flexible += std::max(row ? element->flexibleWidth : element->flexibleHeight, 0.0F);
        }
    }
    float spare = (row ? inner.width : inner.height) - total;
    if (spare > 0.0F && flexible > 0.0F)
    {
        for (std::size_t i = 0; i < children.size(); ++i)
        {
            if (const UiLayoutElement* element = children[i].second)
            {
                sizes[i] += spare * std::max(row ? element->flexibleWidth : element->flexibleHeight, 0.0F) / flexible;
            }
        }
        spare = 0.0F;
    }
    spare = std::max(spare, 0.0F);
    if (row)
    {
        float x = inner.x + spare * across;
        for (std::size_t i = 0; i < children.size(); ++i)
        {
            const float height = group.expandHeight ? inner.height : preferredHeight(children[i]);
            const float y = inner.y + (inner.height - height) * (1.0F - down);
            out[i] = {.x = x, .y = y, .width = sizes[i], .height = height};
            x += sizes[i] + group.spacing;
        }
    }
    else
    {
        float top = inner.y + inner.height - spare * down;
        for (std::size_t i = 0; i < children.size(); ++i)
        {
            const float width = group.expandWidth ? inner.width : preferredWidth(children[i]);
            const float x = inner.x + (inner.width - width) * across;
            out[i] = {.x = x, .y = top - sizes[i], .width = width, .height = sizes[i]};
            top -= sizes[i] + group.spacing;
        }
    }
    return out;
}

void layoutUi(const Scene::Scene& scene, float screenWidth, float screenHeight, std::vector<UiElement>& out,
              const UiPlacements* placements)
{
    out.clear();
    const Scene::Scene::Registry& registry = scene.registry();
    std::vector<entt::entity> canvases;
    for (const entt::entity entity : registry.view<const UiCanvas>())
    {
        const UiRect* rect = registry.try_get<UiRect>(entity);
        if ((rect == nullptr || rect->visible) && !registry.all_of<UiWorldCanvas>(entity) &&
            !insideCanvas(registry, entity))
        {
            canvases.push_back(entity);
        }
    }
    if (canvases.empty())
    {
        return;
    }
    std::ranges::sort(canvases,
                      [&](entt::entity a, entt::entity b)
                      {
                          const std::int32_t orderA = registry.get<UiCanvas>(a).sortOrder;
                          const std::int32_t orderB = registry.get<UiCanvas>(b).sortOrder;
                          return orderA != orderB ? orderA < orderB : scene.idOf(a) < scene.idOf(b);
                      });
    const ChildMap children = childrenOf(scene);
    const std::unordered_set<entt::entity> popups = dropdownLists(registry);
    const UiBox screen{.x = 0.0F, .y = 0.0F, .width = screenWidth, .height = screenHeight};
    for (const entt::entity canvas : canvases)
    {
        const float scale = canvasScale(registry.get<UiCanvas>(canvas), screenWidth, screenHeight);
        Walker walker{scene, children, popups, screenHeight, scale, canvas, out, placements};
        walker.walkCanvas({.x = 0.0F, .y = 0.0F, .width = screenWidth / scale, .height = screenHeight / scale}, screen);
    }
}

void layoutCanvas(const Scene::Scene& scene, entt::entity canvas, float width, float height, float scale,
                  std::vector<UiElement>& out)
{
    out.clear();
    const Scene::Scene::Registry& registry = scene.registry();
    if (!registry.valid(canvas) || !registry.all_of<UiCanvas>(canvas) || scale <= 0.0F)
    {
        return;
    }
    if (const UiRect* rect = registry.try_get<UiRect>(canvas); rect != nullptr && !rect->visible)
    {
        return;
    }
    const ChildMap children = childrenOf(scene);
    const std::unordered_set<entt::entity> popups = dropdownLists(registry);
    Walker walker{scene, children, popups, height, scale, canvas, out, nullptr};
    walker.walkCanvas({.x = 0.0F, .y = 0.0F, .width = width / scale, .height = height / scale},
                      {.x = 0.0F, .y = 0.0F, .width = width, .height = height});
}

entt::entity canvasOf(const Scene::Scene& scene, entt::entity entity)
{
    const Scene::Scene::Registry& registry = scene.registry();
    entt::entity canvas = entt::null;
    while (entity != entt::null && registry.valid(entity))
    {
        if (registry.all_of<UiCanvas>(entity))
        {
            canvas = entity;
        }
        const Scene::Parent* parent = registry.try_get<Scene::Parent>(entity);
        entity = parent != nullptr ? parent->entity : entt::entity{entt::null};
    }
    return canvas;
}
} // namespace Meow2::GameUi
