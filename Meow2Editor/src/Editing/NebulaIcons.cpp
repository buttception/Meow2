/// @file
/// @brief The nebulas' icons (NebulaIcons.h).

#include "Editing/NebulaIcons.h"

#include <Meow2/Math/Transform.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <array>
#include <cmath>
#include <numbers>

namespace Meow2::Editor
{
namespace
{
/// @brief Adds an arc in the icon's plane, from one angle to another (radians, anticlockwise).
void addArc(IconShape& shape, float x, float y, float radius, float from, float to)
{
    constexpr int c_pieces = 8;
    Math::Vec3 last{};
    for (int i = 0; i <= c_pieces; ++i)
    {
        const float angle = from + (to - from) * static_cast<float>(i) / static_cast<float>(c_pieces);
        const Math::Vec3 point{x + radius * std::cos(angle), y + radius * std::sin(angle), 0.0F};
        if (i > 0)
        {
            shape.edges.emplace_back(last, point);
        }
        last = point;
    }
}

/// @brief Adds the outline of an ellipsoid: a circle around each axis, stretched.
void addEllipsoid(IconShape& shape, const Math::Vec3& half)
{
    constexpr int c_segments = 64;
    float lastCos = 1.0F;
    float lastSin = 0.0F;
    for (int i = 1; i <= c_segments; ++i)
    {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(c_segments);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        shape.selectedLines.emplace_back(Math::Vec3{lastCos * half.x, lastSin * half.y, 0.0F},
                                         Math::Vec3{c * half.x, s * half.y, 0.0F});
        shape.selectedLines.emplace_back(Math::Vec3{lastCos * half.x, 0.0F, lastSin * half.z},
                                         Math::Vec3{c * half.x, 0.0F, s * half.z});
        shape.selectedLines.emplace_back(Math::Vec3{0.0F, lastCos * half.y, lastSin * half.z},
                                         Math::Vec3{0.0F, c * half.y, s * half.z});
        lastCos = c;
        lastSin = s;
    }
}

/// @brief Adds the twelve edges of a box.
void addBox(IconShape& shape, const Math::Vec3& half)
{
    for (const float a : {-1.0F, 1.0F})
    {
        for (const float b : {-1.0F, 1.0F})
        {
            shape.selectedLines.emplace_back(Math::Vec3{-half.x, a * half.y, b * half.z},
                                             Math::Vec3{half.x, a * half.y, b * half.z});
            shape.selectedLines.emplace_back(Math::Vec3{a * half.x, -half.y, b * half.z},
                                             Math::Vec3{a * half.x, half.y, b * half.z});
            shape.selectedLines.emplace_back(Math::Vec3{a * half.x, b * half.y, -half.z},
                                             Math::Vec3{a * half.x, b * half.y, half.z});
        }
    }
}
} // namespace

IconShape nebulaIconShape(const Effects::Nebula& nebula, const Math::Vec3& scale)
{
    IconShape shape;
    constexpr float c_pi = std::numbers::pi_v<float>;
    addArc(shape, -0.3F, 0.0F, 0.2F, 0.4F * c_pi, 1.5F * c_pi);
    addArc(shape, 0.0F, 0.16F, 0.27F, 0.1F * c_pi, 0.9F * c_pi);
    addArc(shape, 0.32F, 0.0F, 0.2F, -0.5F * c_pi, 0.65F * c_pi);
    shape.edges.emplace_back(Math::Vec3{-0.3F, -0.2F, 0.0F}, Math::Vec3{0.32F, -0.2F, 0.0F});
    if (nebula.lightning)
    {
        constexpr std::array c_bolt{Math::Vec3{0.06F, -0.2F, 0.0F}, Math::Vec3{-0.08F, -0.4F, 0.0F},
                                    Math::Vec3{0.06F, -0.4F, 0.0F}, Math::Vec3{-0.05F, -0.62F, 0.0F}};
        for (std::size_t i = 1; i < c_bolt.size(); ++i)
        {
            shape.edges.emplace_back(c_bolt[i - 1], c_bolt[i]);
        }
    }
    const Math::Vec3 half{0.5F * nebula.size.x * std::abs(scale.x), 0.5F * nebula.size.y * std::abs(scale.y),
                          0.5F * nebula.size.z * std::abs(scale.z)};
    if (nebula.shape == Effects::NebulaShape::Box)
    {
        addBox(shape, half);
    }
    else
    {
        addEllipsoid(shape, half);
    }
    return shape;
}

void registerNebulaIcon(EntityIcons& icons)
{
    icons.add<Effects::Nebula>(
        "Nebula",
        [](Scene::Scene& scene, entt::entity entity, const IconContext&) -> std::optional<IconShape>
        {
            // Icons aren't scaled with their entity, but what the nebula fills is.
            const std::optional<Math::Transform> world =
                Math::fromMatrix(Math::load(scene.registry().get<Scene::WorldTransform>(entity).matrix));
            return nebulaIconShape(scene.registry().get<Effects::Nebula>(entity),
                                   world ? world->scale : Math::Vec3{1.0F, 1.0F, 1.0F});
        });
}
} // namespace Meow2::Editor
