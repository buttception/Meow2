/// @file
/// @brief audioLines() (AudioLines.h).

#include "Editing/AudioLines.h"

#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <array>
#include <cmath>
#include <numbers>

namespace Meow2::Editor
{
namespace
{
/// @brief Segments per circle: ranges can be large on screen, so a few more than a collider's.
constexpr int c_rangeSegments = 48;

/// @brief A circle around `center` in the plane of the unit axes `u` and `v`.
void circle(std::vector<Renderer::DebugLine>& out, const Math::Vec3& center, const Math::Vec3& u, const Math::Vec3& v,
            float radius, const Math::Color& color)
{
    const auto at = [&](int i)
    {
        const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / c_rangeSegments;
        const float c = std::cos(angle) * radius;
        const float s = std::sin(angle) * radius;
        return Math::Vec3{center.x + u.x * c + v.x * s, center.y + u.y * c + v.y * s, center.z + u.z * c + v.z * s};
    };
    for (int i = 0; i < c_rangeSegments; ++i)
    {
        out.push_back({.from = at(i), .to = at(i + 1), .color = color});
    }
}
} // namespace

std::vector<Renderer::DebugLine> audioLines(const Scene::Scene& scene, std::span<const entt::entity> selected)
{
    std::vector<Renderer::DebugLine> lines;
    const auto& registry = scene.registry();
    const bool flat = Scene::is2D(scene);
    constexpr Math::Vec3 c_x{1.0F, 0.0F, 0.0F};
    constexpr Math::Vec3 c_y{0.0F, 1.0F, 0.0F};
    constexpr Math::Vec3 c_z{0.0F, 0.0F, 1.0F};
    for (const entt::entity entity : selected)
    {
        const auto* source = registry.valid(entity) ? registry.try_get<Audio::AudioSource>(entity) : nullptr;
        const auto* world = source != nullptr ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
        if (world == nullptr || !source->spatial)
        {
            continue;
        }
        // Row vectors: the translation is the matrix's last row.
        const Math::Vec3 center{world->matrix._41, world->matrix._42, world->matrix._43};
        for (const auto& [radius, color] :
             {std::pair{source->minDistance, c_audioNearColor}, std::pair{source->maxDistance, c_audioFarColor}})
        {
            if (!(radius > 0.0F))
            {
                continue;
            }
            circle(lines, center, c_x, c_y, radius, color);
            if (!flat)
            {
                circle(lines, center, c_x, c_z, radius, color);
                circle(lines, center, c_y, c_z, radius, color);
            }
        }
    }
    return lines;
}
} // namespace Meow2::Editor
