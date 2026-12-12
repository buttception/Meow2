/// @file
/// @brief Editing a UiRect by what it looks like, and anchor presets (UiRectEdit.h).

#include <Meow2/GameUi/UiRectEdit.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

namespace Meow2::GameUi
{
namespace
{
/// @brief How close two anchors must be to count as the same, for anchorPresetOf().
constexpr float c_anchorEpsilon = 1e-4F;

/// @brief The column names, in UiAnchorX's order.
constexpr std::array<std::string_view, 4> c_xNames{"left", "center", "right", "stretch"};
/// @brief The row names, in UiAnchorY's order.
constexpr std::array<std::string_view, 4> c_yNames{"top", "middle", "bottom", "stretch"};

/// @brief A column's anchors: min, max.
std::pair<float, float> anchorsOf(UiAnchorX anchorX) noexcept
{
    switch (anchorX)
    {
        case UiAnchorX::Left:
            return {0.0F, 0.0F};
        case UiAnchorX::Center:
            return {0.5F, 0.5F};
        case UiAnchorX::Right:
            return {1.0F, 1.0F};
        case UiAnchorX::Stretch:
            break;
    }
    return {0.0F, 1.0F};
}

/// @brief A row's anchors: min (bottom), max (top).
std::pair<float, float> anchorsOf(UiAnchorY anchorY) noexcept
{
    switch (anchorY)
    {
        case UiAnchorY::Top:
            return {1.0F, 1.0F};
        case UiAnchorY::Middle:
            return {0.5F, 0.5F};
        case UiAnchorY::Bottom:
            return {0.0F, 0.0F};
        case UiAnchorY::Stretch:
            break;
    }
    return {0.0F, 1.0F};
}

/// @brief Whether two anchors are the same.
bool same(float a, float b) noexcept
{
    return std::abs(a - b) <= c_anchorEpsilon;
}
} // namespace

UiUnitRect boxToUnits(const UiBox& box, float scale, float screenHeight) noexcept
{
    return {.x = box.x / scale,
            .y = (screenHeight - (box.y + box.height)) / scale,
            .width = box.width / scale,
            .height = box.height / scale};
}

UiBox unitsToBox(const UiUnitRect& rect, float scale, float screenHeight) noexcept
{
    return {.x = rect.x * scale,
            .y = screenHeight - (rect.y + rect.height) * scale,
            .width = rect.width * scale,
            .height = rect.height * scale};
}

UiRect fitRect(UiRect rect, const UiUnitRect& placed, const UiUnitRect& parent) noexcept
{
    // placeRect() backwards: the anchors' span decides how much of the size is the stretch, the rest is width/height;
    // the pivot's point between the anchors decides how much of the pivot's position is the offset.
    const float minX = parent.x + rect.anchorMinX * parent.width;
    const float minY = parent.y + rect.anchorMinY * parent.height;
    const float maxX = parent.x + rect.anchorMaxX * parent.width;
    const float maxY = parent.y + rect.anchorMaxY * parent.height;
    rect.width = placed.width - (maxX - minX);
    rect.height = placed.height - (maxY - minY);
    rect.x = (placed.x + rect.pivotX * placed.width) - (minX + (maxX - minX) * rect.pivotX);
    rect.y = (placed.y + rect.pivotY * placed.height) - (minY + (maxY - minY) * rect.pivotY);
    return rect;
}

UiRect applyAnchorPreset(UiRect rect, UiAnchorX anchorX, UiAnchorY anchorY, const UiUnitRect& parent, bool setPivot,
                         bool setPosition) noexcept
{
    const UiUnitRect placed = placeRect(rect, parent);
    std::tie(rect.anchorMinX, rect.anchorMaxX) = anchorsOf(anchorX);
    std::tie(rect.anchorMinY, rect.anchorMaxY) = anchorsOf(anchorY);
    if (setPivot)
    {
        // The pivot where the preset points: the corner or edge, or the middle along a stretched axis.
        rect.pivotX = anchorX == UiAnchorX::Stretch ? 0.5F : rect.anchorMinX;
        rect.pivotY = anchorY == UiAnchorY::Stretch ? 0.5F : rect.anchorMinY;
    }
    if (!setPosition)
    {
        return fitRect(rect, placed, parent); // stays where it is
    }
    // To the anchors: no offset; a stretched axis fills the parent, a fixed one keeps its size.
    rect = fitRect(rect, placed, parent);
    rect.x = 0.0F;
    rect.y = 0.0F;
    if (anchorX == UiAnchorX::Stretch)
    {
        rect.width = 0.0F;
    }
    if (anchorY == UiAnchorY::Stretch)
    {
        rect.height = 0.0F;
    }
    return rect;
}

std::optional<std::pair<UiAnchorX, UiAnchorY>> anchorPresetOf(const UiRect& rect) noexcept
{
    std::optional<UiAnchorX> column;
    for (const UiAnchorX candidate : {UiAnchorX::Left, UiAnchorX::Center, UiAnchorX::Right, UiAnchorX::Stretch})
    {
        const auto [low, high] = anchorsOf(candidate);
        if (same(rect.anchorMinX, low) && same(rect.anchorMaxX, high))
        {
            column = candidate;
        }
    }
    std::optional<UiAnchorY> row;
    for (const UiAnchorY candidate : {UiAnchorY::Top, UiAnchorY::Middle, UiAnchorY::Bottom, UiAnchorY::Stretch})
    {
        const auto [low, high] = anchorsOf(candidate);
        if (same(rect.anchorMinY, low) && same(rect.anchorMaxY, high))
        {
            row = candidate;
        }
    }
    if (!column || !row)
    {
        return std::nullopt;
    }
    return std::pair{*column, *row};
}

std::string_view anchorXName(UiAnchorX anchorX) noexcept
{
    return c_xNames.at(static_cast<std::size_t>(anchorX));
}

std::string_view anchorYName(UiAnchorY anchorY) noexcept
{
    return c_yNames.at(static_cast<std::size_t>(anchorY));
}

std::optional<UiAnchorX> anchorXFromName(std::string_view name) noexcept
{
    const auto found = std::ranges::find(c_xNames, name);
    if (found == c_xNames.end())
    {
        return std::nullopt;
    }
    return static_cast<UiAnchorX>(found - c_xNames.begin());
}

std::optional<UiAnchorY> anchorYFromName(std::string_view name) noexcept
{
    const auto found = std::ranges::find(c_yNames, name);
    if (found == c_yNames.end())
    {
        return std::nullopt;
    }
    return static_cast<UiAnchorY>(found - c_yNames.begin());
}

std::optional<UiParentInfo> uiParentOf(const Scene::Scene& scene, std::span<const UiElement> elements,
                                       entt::entity entity, float screenHeight)
{
    const Scene::Scene::Registry& registry = scene.registry();
    const Scene::Parent* parent = registry.try_get<Scene::Parent>(entity);
    if (parent == nullptr || registry.all_of<UiCanvas>(entity) || !registry.all_of<UiRect>(entity))
    {
        return std::nullopt;
    }
    const auto self =
        std::ranges::find_if(elements, [entity](const UiElement& element) { return element.entity == entity; });
    const auto found =
        std::ranges::find_if(elements, [parent](const UiElement& element) { return element.entity == parent->entity; });
    if (self == elements.end() || found == elements.end())
    {
        return std::nullopt;
    }
    const UiLayoutElement* layout = registry.try_get<UiLayoutElement>(entity);
    return UiParentInfo{.rect = boxToUnits(found->box, found->scale, screenHeight),
                        .scale = found->scale,
                        .placedByGroup = registry.all_of<UiLayoutGroup>(parent->entity) &&
                                         (layout == nullptr || !layout->ignoreLayout)};
}
} // namespace Meow2::GameUi
