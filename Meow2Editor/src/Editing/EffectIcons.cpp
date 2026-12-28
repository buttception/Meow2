/// @file
/// @brief The effects' icons (EffectIcons.h).

#include "Editing/EffectIcons.h"

#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Environment.h>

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

/// @brief A length from a component, which may hold anything.
float length(float value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0F, 1.0e6F) : 0.0F;
}

/// @brief Adds a circle around +Z (or, for `side` 1 and 2, around +Y and +X), `along` its axis.
void addCircle(Lines& lines, float radius, float along, int side = 0)
{
    constexpr int c_segments = 32;
    const auto point = [&](int i)
    {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(c_segments);
        const float c = radius * std::cos(angle);
        const float s = radius * std::sin(angle);
        return side == 0 ? Math::Vec3{c, s, along} : (side == 1 ? Math::Vec3{c, along, s} : Math::Vec3{along, c, s});
    };
    for (int i = 0; i < c_segments; ++i)
    {
        lines.emplace_back(point(i), point(i + 1));
    }
}

/// @brief The cone particles start in: its base, and how wide they have spread a metre on.
void addCone(Lines& lines, float radius, float degrees, bool twoD)
{
    const float angle = Math::toRadians(std::isfinite(degrees) ? std::clamp(degrees, 0.0F, 90.0F) : 0.0F);
    const float across = radius + std::sin(angle);
    const float along = std::cos(angle);
    if (twoD)
    {
        lines.emplace_back(Math::Vec3{-radius, 0.0F, 0.0F}, Math::Vec3{radius, 0.0F, 0.0F});
        lines.emplace_back(Math::Vec3{-radius, 0.0F, 0.0F}, Math::Vec3{-across, along, 0.0F});
        lines.emplace_back(Math::Vec3{radius, 0.0F, 0.0F}, Math::Vec3{across, along, 0.0F});
        return;
    }
    addCircle(lines, radius, 0.0F);
    addCircle(lines, across, along);
    for (const auto& [x, y] :
         {std::pair{1.0F, 0.0F}, std::pair{-1.0F, 0.0F}, std::pair{0.0F, 1.0F}, std::pair{0.0F, -1.0F}})
    {
        lines.emplace_back(Math::Vec3{radius * x, radius * y, 0.0F}, Math::Vec3{across * x, across * y, along});
    }
}

void addBox(Lines& lines, const Math::Vec3& size, bool twoD)
{
    const float x = length(size.x) * 0.5F;
    const float y = length(size.y) * 0.5F;
    const float z = twoD ? 0.0F : length(size.z) * 0.5F;
    for (const float a : {-1.0F, 1.0F})
    {
        for (const float b : {-1.0F, 1.0F})
        {
            lines.emplace_back(Math::Vec3{-x, a * y, b * z}, Math::Vec3{x, a * y, b * z});
            lines.emplace_back(Math::Vec3{a * x, -y, b * z}, Math::Vec3{a * x, y, b * z});
            lines.emplace_back(Math::Vec3{a * x, b * y, -z}, Math::Vec3{a * x, b * y, z});
        }
    }
}

/// @brief A wavy line: a trail.
IconShape trailIconShape()
{
    IconShape shape;
    constexpr int c_steps = 12;
    const auto at = [](int i)
    {
        const float x = static_cast<float>(i) / static_cast<float>(c_steps) - 0.5F;
        return Math::Vec3{x, 0.15F * std::sin(x * 2.0F * std::numbers::pi_v<float>), 0.0F};
    };
    for (int i = 0; i < c_steps; ++i)
    {
        shape.edges.emplace_back(at(i), at(i + 1));
    }
    return shape;
}

/// @brief A small ring with a line out of it, the way the beam goes.
IconShape beamIconShape(bool twoD)
{
    IconShape shape;
    addCircle(shape.edges, 0.15F, 0.0F, twoD ? 1 : 0);
    addCircle(shape.edges, 0.15F, 0.0F, 2);
    shape.edges.emplace_back(Math::Vec3{}, twoD ? Math::Vec3{0.0F, 0.6F, 0.0F} : Math::Vec3{0.0F, 0.0F, 0.6F});
    return shape;
}
} // namespace

IconShape emitterIconShape(const Effects::ParticleEmitter& emitter, bool twoD)
{
    IconShape shape;
    // Lines out of the middle, long and short in turn, in the three planes, so it reads from every side.
    for (int i = 0; i < 8; ++i)
    {
        const float angle = std::numbers::pi_v<float> * 0.25F * static_cast<float>(i);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const float outer = i % 2 == 0 ? 0.45F : 0.28F;
        shape.edges.emplace_back(Math::Vec3{0.14F * c, 0.14F * s, 0.0F}, Math::Vec3{outer * c, outer * s, 0.0F});
        if (!twoD)
        {
            shape.edges.emplace_back(Math::Vec3{0.14F * c, 0.0F, 0.14F * s}, Math::Vec3{outer * c, 0.0F, outer * s});
            shape.edges.emplace_back(Math::Vec3{0.0F, 0.14F * c, 0.14F * s}, Math::Vec3{0.0F, outer * c, outer * s});
        }
    }
    const float radius = length(emitter.radius);
    switch (emitter.shape)
    {
        case Effects::EmitterShape::Point:
            break;
        case Effects::EmitterShape::Sphere:
            addCircle(shape.selectedLines, radius, 0.0F);
            if (!twoD)
            {
                addCircle(shape.selectedLines, radius, 0.0F, 1);
                addCircle(shape.selectedLines, radius, 0.0F, 2);
            }
            break;
        case Effects::EmitterShape::Box:
            addBox(shape.selectedLines, emitter.boxSize, twoD);
            break;
        case Effects::EmitterShape::Cone:
            addCone(shape.selectedLines, radius, emitter.coneAngle, twoD);
            break;
    }
    return shape;
}

void registerEffectIcons(EntityIcons& icons)
{
    icons.add<Effects::ParticleEmitter>(
        "ParticleEmitter", [](Scene::Scene& scene, entt::entity entity, const IconContext&) -> std::optional<IconShape>
        { return emitterIconShape(scene.registry().get<Effects::ParticleEmitter>(entity), Scene::is2D(scene)); });
    icons.add<Effects::Beam>("Beam",
                             [](Scene::Scene& scene, entt::entity, const IconContext&) -> std::optional<IconShape>
                             { return beamIconShape(Scene::is2D(scene)); });
    icons.add<Effects::Trail>("Trail", [](Scene::Scene&, entt::entity, const IconContext&) -> std::optional<IconShape>
                              { return trailIconShape(); });
}
} // namespace Meow2::Editor
