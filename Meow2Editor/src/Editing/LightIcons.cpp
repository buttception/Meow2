/// @file
/// @brief The lights' icons (LightIcons.h).

#include "Editing/LightIcons.h"

#include <Meow2/Math/Scalar.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
namespace
{
using Lines = std::vector<std::pair<Math::Vec3, Math::Vec3>>;

/// @brief Adds a circle.
/// @param lines    Where to.
/// @param segments How many lines it's made of.
/// @param point    Its point for a cosine and a sine.
template <typename Point>
void addCircle(Lines& lines, int segments, const Point& point)
{
    Math::Vec3 last = point(1.0F, 0.0F);
    for (int i = 1; i <= segments; ++i)
    {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(segments);
        const Math::Vec3 next = point(std::cos(angle), std::sin(angle));
        lines.emplace_back(last, next);
        last = next;
    }
}

/// @brief A spot's cone in metres: its rim at the range (on the sphere the light reaches) and, for `sides`, lines from
///        the light to it.
void addCone(Lines& lines, float range, float degrees, bool sides)
{
    const float angle = Math::toRadians(std::clamp(degrees, 0.0F, 89.0F));
    const float across = range * std::sin(angle);
    const float along = range * std::cos(angle);
    addCircle(lines, 48, [&](float c, float s) { return Math::Vec3{across * c, across * s, along}; });
    if (sides)
    {
        for (const auto& [x, y] :
             {std::pair{1.0F, 0.0F}, std::pair{-1.0F, 0.0F}, std::pair{0.0F, 1.0F}, std::pair{0.0F, -1.0F}})
        {
            lines.emplace_back(Math::Vec3{}, Math::Vec3{across * x, across * y, along});
        }
    }
}
} // namespace

IconShape lightIconShape(const Scene::Light& light)
{
    IconShape shape;
    const float range = std::isfinite(light.range) ? std::max(light.range, 0.0F) : 0.0F;
    if (light.type == Scene::LightType::Spot)
    {
        // A lampshade: narrow at the light, opening the way it shines.
        constexpr float c_back = 0.12F;
        constexpr float c_front = 0.4F;
        addCircle(shape.edges, 12, [](float c, float s) { return Math::Vec3{c_back * c, c_back * s, -0.35F}; });
        addCircle(shape.edges, 16, [](float c, float s) { return Math::Vec3{c_front * c, c_front * s, 0.2F}; });
        for (const auto& [x, y] :
             {std::pair{1.0F, 0.0F}, std::pair{-1.0F, 0.0F}, std::pair{0.0F, 1.0F}, std::pair{0.0F, -1.0F}})
        {
            shape.edges.emplace_back(Math::Vec3{c_back * x, c_back * y, -0.35F},
                                     Math::Vec3{c_front * x, c_front * y, 0.2F});
        }
        shape.edges.emplace_back(Math::Vec3{0.0F, 0.0F, 0.2F}, Math::Vec3{0.0F, 0.0F, 0.6F}); // the way it shines
        addCone(shape.selectedLines, range, light.outerAngle, true);
        addCone(shape.selectedLines, range, std::min(light.innerAngle, light.outerAngle), false);
    }
    else
    {
        // A bulb: round from every side, with six short rays.
        constexpr float c_bulb = 0.25F;
        addCircle(shape.edges, 16, [](float c, float s) { return Math::Vec3{c_bulb * c, c_bulb * s, 0.0F}; });
        addCircle(shape.edges, 16, [](float c, float s) { return Math::Vec3{c_bulb * c, 0.0F, c_bulb * s}; });
        addCircle(shape.edges, 16, [](float c, float s) { return Math::Vec3{0.0F, c_bulb * c, c_bulb * s}; });
        for (const Math::Vec3& ray :
             {Math::Vec3{1.0F, 0.0F, 0.0F}, Math::Vec3{-1.0F, 0.0F, 0.0F}, Math::Vec3{0.0F, 1.0F, 0.0F},
              Math::Vec3{0.0F, -1.0F, 0.0F}, Math::Vec3{0.0F, 0.0F, 1.0F}, Math::Vec3{0.0F, 0.0F, -1.0F}})
        {
            shape.edges.emplace_back(Math::Vec3{ray.x * 0.35F, ray.y * 0.35F, ray.z * 0.35F},
                                     Math::Vec3{ray.x * 0.5F, ray.y * 0.5F, ray.z * 0.5F});
        }
        addCircle(shape.selectedLines, 64,
                  [range](float c, float s) { return Math::Vec3{range * c, range * s, 0.0F}; });
        addCircle(shape.selectedLines, 64,
                  [range](float c, float s) { return Math::Vec3{range * c, 0.0F, range * s}; });
        addCircle(shape.selectedLines, 64,
                  [range](float c, float s) { return Math::Vec3{0.0F, range * c, range * s}; });
    }
    if (light.enabled)
    {
        // Lit: a filled diamond in the middle, seen from the front and from the side.
        constexpr float c_size = 0.1F;
        shape.fills.push_back(
            {Math::Vec3{-c_size, 0.0F, 0.0F}, Math::Vec3{c_size, 0.0F, 0.0F}, Math::Vec3{0.0F, c_size, 0.0F}});
        shape.fills.push_back(
            {Math::Vec3{-c_size, 0.0F, 0.0F}, Math::Vec3{c_size, 0.0F, 0.0F}, Math::Vec3{0.0F, -c_size, 0.0F}});
        shape.fills.push_back(
            {Math::Vec3{0.0F, 0.0F, -c_size}, Math::Vec3{0.0F, 0.0F, c_size}, Math::Vec3{0.0F, c_size, 0.0F}});
        shape.fills.push_back(
            {Math::Vec3{0.0F, 0.0F, -c_size}, Math::Vec3{0.0F, 0.0F, c_size}, Math::Vec3{0.0F, -c_size, 0.0F}});
    }
    return shape;
}

void registerLightIcon(EntityIcons& icons)
{
    icons.add<Scene::Light>("Light",
                            [](Scene::Scene& scene, entt::entity entity, const IconContext&) -> std::optional<IconShape>
                            { return lightIconShape(scene.registry().get<Scene::Light>(entity)); });
}
} // namespace Meow2::Editor
