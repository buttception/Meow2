/// @file
/// @brief What blocks 2D light (LightOccluders2D.h).

#include "Meow2/Game/LightOccluders2D.h"

#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Scene/Environment.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace Meow2::Game
{
namespace
{
using Physics2D::Collider2D;
using Physics2D::ColliderShape2D;

/// @brief Corners of a whole circle; a capsule's two ends have half each.
constexpr std::int32_t c_circleCorners = 24;

/// @brief Whether two colliders are the same shape (what they weigh or how they bounce doesn't matter to light).
bool sameShape(const Collider2D& a, const Collider2D& b)
{
    return a.shape == b.shape && a.offsetX == b.offsetX && a.offsetY == b.offsetY && a.width == b.width &&
           a.height == b.height && a.radius == b.radius && a.points == b.points && a.loop == b.loop;
}

/// @brief The points of a convex polygon's corners, counter-clockwise (Andrew's monotone chain), as physics makes a
///        polygon of any points.
std::vector<Math::Vec2> convexHull(std::vector<Math::Vec2> points)
{
    std::ranges::sort(points, [](Math::Vec2 a, Math::Vec2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    std::vector<Math::Vec2> hull;
    const auto turnsLeft = [&hull](Math::Vec2 next)
    {
        const Math::Vec2 a = hull[hull.size() - 2];
        const Math::Vec2 b = hull.back();
        return (b.x - a.x) * (next.y - a.y) - (b.y - a.y) * (next.x - a.x) > 0.0F;
    };
    // The lower side left to right, then the upper side back.
    for (int pass = 0; pass < 2; ++pass)
    {
        const std::size_t start = hull.size();
        for (const Math::Vec2& point : points)
        {
            while (hull.size() >= start + 2 && !turnsLeft(point))
            {
                hull.pop_back();
            }
            hull.push_back(point);
        }
        hull.pop_back(); // the other side starts with it
        std::ranges::reverse(points);
    }
    return hull;
}

/// @brief An arc's points around a centre, from one angle to another, both included.
void addArc(std::vector<Math::Vec2>& points, Math::Vec2 center, Math::Vec2 radius, float from, float to,
            std::int32_t steps)
{
    for (std::int32_t i = 0; i <= steps; ++i)
    {
        const float angle = from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
        points.push_back({center.x + radius.x * std::cos(angle), center.y + radius.y * std::sin(angle)});
    }
}

/// @brief A collider's outlines in its entity's local plane.
/// @param scaleX The entity's world scale across, for circles, which physics keeps round.
/// @param scaleY The same up.
std::vector<std::vector<Math::Vec2>> outlinesOf(const Collider2D& collider, const Renderer::Tilemap* map, float scaleX,
                                                float scaleY)
{
    constexpr float c_pi = std::numbers::pi_v<float>;
    std::vector<Math::Vec2> points;
    switch (collider.shape)
    {
        case ColliderShape2D::Box:
        {
            const float x = collider.width * 0.5F;
            const float y = collider.height * 0.5F;
            points = {{-x, -y}, {x, -y}, {x, y}, {-x, y}};
            break;
        }
        case ColliderShape2D::Circle:
        {
            // The larger of the two scales, as physics has it, undone here since the points are scaled after.
            const float radius = collider.radius * std::max(scaleX, scaleY);
            addArc(points, {}, {radius / scaleX, radius / scaleY}, 0.0F,
                   2.0F * c_pi * static_cast<float>(c_circleCorners - 1) / static_cast<float>(c_circleCorners),
                   c_circleCorners - 1);
            break;
        }
        case ColliderShape2D::Capsule:
        {
            const Math::Vec2 radius{collider.radius, collider.radius * scaleX / scaleY};
            const float middle = collider.height * 0.5F - radius.y;
            if (middle > 0.0F)
            {
                addArc(points, {0.0F, middle}, radius, 0.0F, c_pi, c_circleCorners / 2);
                addArc(points, {0.0F, -middle}, radius, c_pi, 2.0F * c_pi, c_circleCorners / 2);
            }
            break;
        }
        case ColliderShape2D::Polygon:
        case ColliderShape2D::Chain:
            for (std::size_t i = 0; i + 1 < collider.points.size(); i += 2)
            {
                points.push_back({collider.points[i], collider.points[i + 1]});
            }
            if (collider.shape == ColliderShape2D::Polygon && points.size() >= 3)
            {
                points = convexHull(std::move(points));
            }
            break;
        case ColliderShape2D::Tilemap:
        {
            if (map == nullptr)
            {
                return {};
            }
            std::vector<std::vector<Math::Vec2>> loops = Physics2D::tileOutlines(tileGridOf(*map));
            for (std::vector<Math::Vec2>& loop : loops)
            {
                std::ranges::reverse(loop); // clockwise round solid, as physics needs it; light needs the opposite
            }
            return loops;
        }
    }
    const bool line = collider.shape == ColliderShape2D::Chain && !collider.loop;
    if (points.size() < (line ? 2U : 3U))
    {
        return {};
    }
    return {std::move(points)};
}

/// @brief An entity's occluder; null when its collider has no usable shape.
std::shared_ptr<const Renderer::Occluder2D> build(const Collider2D& collider, const Renderer::Tilemap* map,
                                                  const Math::Mat4& world)
{
    const float scaleX = std::hypot(world._11, world._12, world._13);
    const float scaleY = std::hypot(world._21, world._22, world._23);
    if (!(scaleX > 1e-6F) || !(scaleY > 1e-6F))
    {
        return nullptr;
    }
    auto made = std::make_shared<Renderer::Occluder2D>();
    made->outlines = outlinesOf(collider, map, scaleX, scaleY);
    if (made->outlines.empty())
    {
        return nullptr;
    }
    made->closed = collider.shape != ColliderShape2D::Chain || collider.loop;
    const bool mirrored = world._11 * world._22 - world._12 * world._21 < 0.0F;
    for (std::vector<Math::Vec2>& outline : made->outlines)
    {
        for (Math::Vec2& point : outline)
        {
            const float x = point.x + collider.offsetX;
            const float y = point.y + collider.offsetY;
            point = {x * world._11 + y * world._21 + world._41, x * world._12 + y * world._22 + world._42};
            if (!std::isfinite(point.x) || !std::isfinite(point.y))
            {
                return nullptr;
            }
        }
        if (mirrored)
        {
            std::ranges::reverse(outline); // mirrored, it turns the other way
        }
    }
    finishOccluder(*made);
    return made;
}

/// @brief The parts of a Tilemap that shape its outline (its tint or tileset changing doesn't).
bool sameGrid(const Renderer::Tilemap& a, const Renderer::Tilemap& b)
{
    return a.width == b.width && a.height == b.height && a.cellSize == b.cellSize && a.tiles == b.tiles;
}
} // namespace

void LightOccluders2D::gather(Scene::Scene& scene, std::vector<std::shared_ptr<const Renderer::Occluder2D>>& out)
{
    MEOW2_PROFILE_ZONE();
    out.clear();
    for (auto& entry : m_cached)
    {
        entry.second.seen = false;
    }
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, collider] : registry.view<Collider2D>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || collider.sensor || !collider.blocksLight)
        {
            continue;
        }
        const Renderer::Tilemap* map =
            collider.shape == ColliderShape2D::Tilemap ? registry.try_get<Renderer::Tilemap>(entity) : nullptr;
        const auto [at, added] = m_cached.try_emplace(static_cast<std::uint32_t>(entity));
        Cached& cached = at->second;
        // Bit for bit, as tilemaps are compared when they're drawn: a moved one is built again.
        if (added || std::memcmp(&cached.world, &world->matrix, sizeof(Math::Mat4)) != 0 ||
            !sameShape(cached.collider, collider) || !sameGrid(cached.map, map != nullptr ? *map : Renderer::Tilemap{}))
        {
            cached.collider = collider;
            cached.world = world->matrix;
            cached.map = map != nullptr ? *map : Renderer::Tilemap{};
            cached.built = build(collider, map, world->matrix);
            ++m_builds;
        }
        cached.seen = true;
        if (cached.built != nullptr)
        {
            out.push_back(cached.built);
        }
    }
    std::erase_if(m_cached, [](const auto& entry) { return !entry.second.seen; });
}

void gatherSpriteLighting(Scene::Scene& scene, LightOccluders2D& occluders, Renderer::SpriteLighting& lighting)
{
    const Scene::Environment environment = Scene::environment(scene);
    lighting.ambient = environment.ambient;
    lighting.lights.clear();
    lighting.occluders.clear();
    lighting.bounce = 0.0F;
    if (environment.mode != Scene::SceneMode::TwoD)
    {
        return;
    }
    Renderer::gatherLights2D(scene, lighting.lights);
    if (environment.bouncedLight && environment.bounceIntensity > 0.0F && std::isfinite(environment.bounceIntensity))
    {
        lighting.bounce = environment.bounceIntensity;
    }
    if (lighting.bounce > 0.0F || std::ranges::any_of(lighting.lights, &Renderer::Light2DDesc::castShadows))
    {
        occluders.gather(scene, lighting.occluders);
    }
}
} // namespace Meow2::Game
