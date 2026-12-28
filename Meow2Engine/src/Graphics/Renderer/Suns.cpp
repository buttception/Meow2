/// @file
/// @brief Stars, and which of them light a camera (Suns.h).

#include "Meow2/Graphics/Renderer/Suns.h"

#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Scene/Star.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Meow2::Renderer
{
namespace
{
/// @brief How much brighter another sun must be to take over as the main light.
constexpr float c_takeOver = 1.1F;

/// @brief How much brighter than at its fall-off distance a star gets nearer to it.
constexpr float c_nearest = 4.0F;

/// @brief Metres a sun's lamp reaches: so far that the fade at a lamp's range never shows.
constexpr float c_lampReach = 1e9F;

/// @brief Metres to where the scene's own sun stands as a lamp: far enough to light everything from one side.
constexpr float c_farAway = 1e6F;

/// @brief The widest a sun counts for the softness of its shadows, radians: beyond it the filter gets noisy.
constexpr float c_widest = 0.175F;

/// @brief A turn of the main light too small to see, radians. Until it adds up to this, the light stays put, so the
///        shadow maps kept for things that don't move aren't drawn again at every step of the camera.
constexpr float c_stillTurn = 0.0003F;

/// @brief The brightest channel of a light.
float brightnessOf(const SunLight& light)
{
    return std::max({light.color.r, light.color.g, light.color.b, 0.0F}) * light.intensity;
}

/// @brief The angle between two unit vectors, exact for small ones too.
float angleBetween(const Math::Vec3& a, const Math::Vec3& b)
{
    return 2.0F * std::asin(std::min(0.5F * std::hypot(a.x - b.x, a.y - b.y, a.z - b.z), 1.0F));
}
} // namespace

void gatherStars(Scene::Scene& scene, std::vector<StarDesc>& out)
{
    out.clear();
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, star] : registry.view<Scene::Star>().each()) // one storage walked: see gatherInstances()
    {
        const Scene::WorldTransform* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !star.enabled || !(star.radius > 0.0F) || out.size() >= MEOW2_MAX_STARS)
        {
            continue;
        }
        const auto positive = [](float value)
        {
            return std::isfinite(value) ? std::max(value, 0.0F) : 0.0F;
        };
        out.push_back({.key = static_cast<std::uint64_t>(entt::to_integral(entity)) + 1, // 0 is the scene's own sun
                       .position = {world->matrix._41, world->matrix._42, world->matrix._43},
                       .color = {positive(star.color.r), positive(star.color.g), positive(star.color.b), 1.0F},
                       .radius = star.radius,
                       .intensity = positive(star.intensity),
                       .falloffDistance = positive(star.falloffDistance),
                       .glow = positive(star.glow),
                       .activity = std::min(positive(star.activity), 1.0F)});
    }
}

float starLight(const StarDesc& star, float distance)
{
    if (!(star.falloffDistance > 0.0F))
    {
        return star.intensity;
    }
    const float ratio = star.falloffDistance / std::max(distance, 1e-3F);
    return star.intensity * std::min(ratio * ratio, c_nearest);
}

void chooseSuns(const SunLight& sun, std::span<const StarDesc> stars, const Math::Vec3& camera, ViewSuns& suns)
{
    const std::uint64_t before = suns.key;
    const Math::Vec3 lastDirection = suns.main.direction;
    suns.key = 0;
    suns.main = sun;
    suns.lamps.clear();
    suns.seen.clear();
    if (stars.empty())
    {
        return;
    }

    std::vector<float> distances;
    suns.seen.push_back(sun);
    for (const StarDesc& star : stars)
    {
        const Math::Vec3 to{star.position.x - camera.x, star.position.y - camera.y, star.position.z - camera.z};
        const float length = std::hypot(to.x, to.y, to.z);
        const float distance = std::max(length, star.radius); // from inside, as from its surface
        distances.push_back(distance);
        const Math::Vec3 direction =
            length > 1e-3F ? Math::Vec3{to.x / length, to.y / length, to.z / length} : Math::Vec3{0.0F, 1.0F, 0.0F};
        suns.seen.push_back({.direction = direction,
                             .color = star.color,
                             .intensity = starLight(star, distance),
                             .angle = std::min(2.0F * std::asin(star.radius / distance), c_widest)});
    }

    std::size_t main = 0;
    float brightest = brightnessOf(sun);
    std::size_t last = suns.seen.size(); // where the one from the last frame is now
    for (std::size_t i = 1; i < suns.seen.size(); ++i)
    {
        const float brightness = brightnessOf(suns.seen[i]);
        if (brightness > brightest)
        {
            main = i;
            brightest = brightness;
        }
        if (stars[i - 1].key == before)
        {
            last = i;
        }
    }
    if (before == 0)
    {
        last = 0;
    }
    if (last < suns.seen.size() && brightnessOf(suns.seen[last]) * c_takeOver >= brightest)
    {
        main = last;
    }
    suns.key = main == 0 ? 0 : stars[main - 1].key;
    suns.main = suns.seen[main];
    if (main != 0 && suns.key == before && angleBetween(suns.main.direction, lastDirection) < c_stillTurn)
    {
        suns.main.direction = lastDirection;
    }

    for (std::size_t i = 0; i < suns.seen.size(); ++i)
    {
        const SunLight& light = suns.seen[i];
        if (i == main || !(brightnessOf(light) > 0.0F))
        {
            continue;
        }
        // A lamp's intensity is its light one metre away, so it takes the square of the distance to arrive as bright.
        const float distance = i == 0 ? c_farAway : distances[i - 1];
        const Math::Vec3 position =
            i == 0 ? Math::Vec3{camera.x + light.direction.x * c_farAway, camera.y + light.direction.y * c_farAway,
                                camera.z + light.direction.z * c_farAway}
                   : stars[i - 1].position;
        suns.lamps.push_back({.position = position,
                              .color = light.color,
                              .intensity = light.intensity * distance * distance,
                              .range = c_lampReach,
                              .everywhere = true});
    }
}

bool sunsDiffer(std::span<const SunLight> a, std::span<const SunLight> b)
{
    constexpr float c_turned = 0.17F; // radians: 10°
    constexpr float c_changed = 0.25F;
    if (a.size() != b.size())
    {
        return true;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const std::array first{a[i].color.r, a[i].color.g, a[i].color.b};
        const std::array second{b[i].color.r, b[i].color.g, b[i].color.b};
        const float largest = std::max(brightnessOf(a[i]), brightnessOf(b[i]));
        for (std::size_t channel = 0; channel < first.size(); ++channel)
        {
            if (std::abs(first.at(channel) * a[i].intensity - second.at(channel) * b[i].intensity) >
                c_changed * largest)
            {
                return true;
            }
        }
        if (largest > 0.0F && angleBetween(a[i].direction, b[i].direction) > c_turned)
        {
            return true;
        }
    }
    return false;
}
} // namespace Meow2::Renderer
