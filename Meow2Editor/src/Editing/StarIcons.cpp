/// @file
/// @brief The stars' icons (StarIcons.h).

#include "Editing/StarIcons.h"

#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
namespace
{
/// @brief Adds a circle around each axis.
void addSphere(std::vector<std::pair<Math::Vec3, Math::Vec3>>& lines, float radius, int segments)
{
    float lastCos = radius;
    float lastSin = 0.0F;
    for (int i = 1; i <= segments; ++i)
    {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(segments);
        const float c = radius * std::cos(angle);
        const float s = radius * std::sin(angle);
        lines.emplace_back(Math::Vec3{lastCos, lastSin, 0.0F}, Math::Vec3{c, s, 0.0F});
        lines.emplace_back(Math::Vec3{lastCos, 0.0F, lastSin}, Math::Vec3{c, 0.0F, s});
        lines.emplace_back(Math::Vec3{0.0F, lastCos, lastSin}, Math::Vec3{0.0F, c, s});
        lastCos = c;
        lastSin = s;
    }
}
} // namespace

IconShape starIconShape(const Scene::Star& star)
{
    IconShape shape;
    constexpr float c_disc = 0.22F;
    addSphere(shape.edges, c_disc, 16);
    for (int i = 0; i < 8; ++i)
    {
        const float angle = 0.25F * std::numbers::pi_v<float> * static_cast<float>(i);
        const float reach = i % 2 == 0 ? 0.65F : 0.45F; // long and short, unlike a lamp's
        shape.edges.emplace_back(Math::Vec3{0.32F * std::cos(angle), 0.32F * std::sin(angle), 0.0F},
                                 Math::Vec3{reach * std::cos(angle), reach * std::sin(angle), 0.0F});
    }
    if (star.enabled)
    {
        constexpr float c_size = 0.12F;
        for (const float up : {c_size, -c_size})
        {
            shape.fills.push_back(
                {Math::Vec3{-c_size, 0.0F, 0.0F}, Math::Vec3{c_size, 0.0F, 0.0F}, Math::Vec3{0.0F, up, 0.0F}});
            shape.fills.push_back(
                {Math::Vec3{0.0F, 0.0F, -c_size}, Math::Vec3{0.0F, 0.0F, c_size}, Math::Vec3{0.0F, up, 0.0F}});
        }
    }
    addSphere(shape.selectedLines, star.radius, 64);
    if (star.falloffDistance > star.radius)
    {
        addSphere(shape.selectedLines, star.falloffDistance, 96);
    }
    return shape;
}

void registerStarIcon(EntityIcons& icons)
{
    icons.add<Scene::Star>("Star",
                           [](Scene::Scene& scene, entt::entity entity, const IconContext&) -> std::optional<IconShape>
                           { return starIconShape(scene.registry().get<Scene::Star>(entity)); });
}
} // namespace Meow2::Editor
