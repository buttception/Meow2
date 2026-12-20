/// @file
/// @brief 2D lights, their grid and shadow maps (Lights2D.h).

#include "Meow2/Graphics/Renderer/Lights2D.h"

#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr float c_pi = std::numbers::pi_v<float>;

/// @brief The most a shadow map holds: a blocker nearer the light than this many units counts as this near.
constexpr float c_nearestBlocker = 1e-4F;

/// @brief a × b's Z: positive when b is counter-clockwise from a.
float cross(Math::Vec2 a, Math::Vec2 b)
{
    return a.x * b.y - a.y * b.x;
}

Math::Vec2 minus(Math::Vec2 a, Math::Vec2 b)
{
    return {a.x - b.x, a.y - b.y};
}

/// @brief A value a file or a script may have made NaN or infinite, kept at or above `least`.
float atLeast(float value, float least)
{
    return std::isfinite(value) ? std::max(value, least) : least;
}

/// @brief The middle of each of a shadow map's directions, as a unit vector.
const std::array<Math::Vec2, c_shadowDirections2D>& directions()
{
    static const std::array<Math::Vec2, c_shadowDirections2D> c_directions = []
    {
        std::array<Math::Vec2, c_shadowDirections2D> made{};
        for (std::size_t i = 0; i < made.size(); ++i)
        {
            const float angle = (static_cast<float>(i) + 0.5F) * 2.0F * c_pi / static_cast<float>(made.size());
            made[i] = {std::cos(angle), std::sin(angle)};
        }
        return made;
    }();
    return c_directions;
}

/// @brief The squared distance from a point to the nearest point of a box.
float distance2ToBox(Math::Vec2 point, Math::Vec2 min, Math::Vec2 max)
{
    const float dx = std::max({min.x - point.x, 0.0F, point.x - max.x});
    const float dy = std::max({min.y - point.y, 0.0F, point.y - max.y});
    return dx * dx + dy * dy;
}

/// @brief Whether a point is in a closed occluder: a line from it crosses the outlines an odd number of times (so a
///        hole is outside).
bool inside(const Occluder2D& occluder, Math::Vec2 point)
{
    bool in = false;
    for (const std::vector<Math::Vec2>& outline : occluder.outlines)
    {
        for (std::size_t i = 0, last = outline.size() - 1; i < outline.size(); last = i++)
        {
            const Math::Vec2 a = outline[last];
            const Math::Vec2 b = outline[i];
            if ((a.y > point.y) != (b.y > point.y) && point.x < a.x + (point.y - a.y) * (b.x - a.x) / (b.y - a.y))
            {
                in = !in;
            }
        }
    }
    return in;
}

/// @brief Writes an edge into the directions it covers, where it's the nearest. `a` and `b` are relative to the light.
/// @param farSide Only an edge seen from its solid side (a closed shape's far side) counts.
void addEdge(Math::Vec2 a, Math::Vec2 b, bool farSide, std::span<float> out)
{
    // Solid is on an edge's left, so the light looks at it from inside when it's counter-clockwise round the light.
    const float turn = cross(a, b); // also (a × edge): |edge| × the light's distance to its line
    if ((farSide && turn <= 0.0F) || std::abs(turn) < 1e-12F)
    {
        return; // facing the light, or seen end on
    }
    if (turn < 0.0F)
    {
        std::swap(a, b);
    }
    const float from = std::atan2(a.y, a.x);
    float to = std::atan2(b.y, b.x);
    if (to < from)
    {
        to += 2.0F * c_pi;
    }
    // The directions whose middles the edge covers, with a hair to spare on both sides: where two edges meet, rounding
    // must not leave a direction to neither, which would let a ray of light through.
    constexpr auto c_count = static_cast<std::int32_t>(c_shadowDirections2D);
    constexpr float c_perRadian = static_cast<float>(c_shadowDirections2D) / (2.0F * c_pi);
    constexpr float c_spare = 1e-3F;
    const auto first = static_cast<std::int32_t>(std::ceil(from * c_perRadian - 0.5F - c_spare));
    const auto last = static_cast<std::int32_t>(std::floor(to * c_perRadian - 0.5F + c_spare));
    const Math::Vec2 edge = minus(b, a);
    const float scale = 1.0F / std::abs(turn);
    for (std::int32_t i = first; i <= last; ++i)
    {
        const auto at = static_cast<std::size_t>(((i % c_count) + c_count) % c_count);
        // Where the direction u meets the edge at distance t: a + s × edge = t × u, so 1 / t = (u × edge) / (a × edge).
        const float inverse = cross(directions()[at], edge) * scale;
        out[at] = std::max(out[at], std::min(inverse, 1.0F / c_nearestBlocker));
    }
}

/// @brief A light as the shader reads it.
Light2DGpu toGpu(const Light2DDesc& light)
{
    const bool spot = light.kind == Light2DKind::Spot;
    const float outer = std::cos(light.outerAngle);
    const float inner = std::cos(std::min(light.innerAngle, light.outerAngle));
    return {.position = {light.position.x, light.position.y, light.position.z,
                         light.kind == Light2DKind::Global ? 0.0F : 1.0F / light.range},
            .color = {light.color.x, light.color.y, light.color.z, light.size},
            .cone = {light.direction.x, light.direction.y, spot ? outer : -2.0F,
                     spot ? 1.0F / std::max(inner - outer, 1e-4F) : 0.0F},
            .firstLayer = light.firstLayer,
            .lastLayer = light.lastLayer};
}
} // namespace

void gatherLights2D(Scene::Scene& scene, std::vector<Light2DDesc>& out)
{
    out.clear();
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, light] : registry.view<Scene::Light>().each()) // one storage walked: see gatherLights()
    {
        const Scene::WorldTransform* world = registry.try_get<Scene::WorldTransform>(entity);
        const float intensity = atLeast(light.intensity, 0.0F);
        const float range = atLeast(light.range, 0.0F);
        if (world == nullptr || !light.enabled || !(intensity > 0.0F) ||
            (light.type != Scene::LightType::Global && !(range > 0.0F)))
        {
            continue;
        }
        const Math::Mat4& matrix = world->matrix;
        Light2DDesc desc{.position = {matrix._41, matrix._42, matrix._43},
                         .color = {light.color.r * intensity, light.color.g * intensity, light.color.b * intensity},
                         .range = range,
                         .castShadows = light.castShadows,
                         .size = atLeast(light.size, 0.0F)};
        if (light.type == Scene::LightType::Global)
        {
            desc.kind = Light2DKind::Global;
            desc.castShadows = false;
        }
        if (light.type == Scene::LightType::Spot)
        {
            // The entity's +Y in the plane: the matrix's second row. Seen edge on, it points nowhere: no light.
            const float length = std::hypot(matrix._21, matrix._22);
            if (length < 1e-6F)
            {
                continue;
            }
            desc.kind = Light2DKind::Spot;
            desc.direction = {matrix._21 / length, matrix._22 / length};
            // Up to half a circle each side; 3D's cones stop at 89 degrees, files may hold anything.
            desc.outerAngle = Math::toRadians(std::clamp(atLeast(light.outerAngle, 0.0F), 0.1F, 180.0F));
            desc.innerAngle = std::min(Math::toRadians(atLeast(light.innerAngle, 0.0F)), desc.outerAngle);
        }
        if (light.limitLayers)
        {
            desc.firstLayer = light.firstLayer;
            desc.lastLayer = light.lastLayer;
        }
        out.push_back(desc);
    }
}

void finishOccluder(Occluder2D& occluder)
{
    if (occluder.closed && occluder.outlines.size() == 1)
    {
        std::vector<Math::Vec2>& outline = occluder.outlines.front();
        float area = 0.0F;
        for (std::size_t i = 0, last = outline.size() - 1; i < outline.size(); last = i++)
        {
            area += cross(minus(outline[last], outline.front()), minus(outline[i], outline.front()));
        }
        if (area < 0.0F)
        {
            std::ranges::reverse(outline);
        }
    }
    constexpr float c_far = std::numeric_limits<float>::max();
    occluder.min = {c_far, c_far};
    occluder.max = {-c_far, -c_far};
    for (const std::vector<Math::Vec2>& outline : occluder.outlines)
    {
        for (const Math::Vec2& point : outline)
        {
            occluder.min = {std::min(occluder.min.x, point.x), std::min(occluder.min.y, point.y)};
            occluder.max = {std::max(occluder.max.x, point.x), std::max(occluder.max.y, point.y)};
        }
    }
}

void shadowMap2D(const Light2DDesc& light, std::span<const std::shared_ptr<const Occluder2D>> occluders,
                 std::span<float, c_shadowMapSize2D> out)
{
    std::ranges::fill(out, 0.0F);
    const Math::Vec2 from{light.position.x, light.position.y};
    for (const std::shared_ptr<const Occluder2D>& occluder : occluders)
    {
        if (!(distance2ToBox(from, occluder->min, occluder->max) < light.range * light.range) ||
            (occluder->closed && inside(*occluder, from)))
        {
            continue;
        }
        for (const std::vector<Math::Vec2>& outline : occluder->outlines)
        {
            if (occluder->closed)
            {
                addEdge(minus(outline.back(), from), minus(outline.front(), from), true, out);
            }
            for (std::size_t i = 1; i < outline.size(); ++i)
            {
                addEdge(minus(outline[i - 1], from), minus(outline[i], from), occluder->closed, out);
            }
        }
    }
    // Each coarser version starts where the finer one ends.
    std::size_t fine = 0;
    for (std::size_t count = c_shadowDirections2D; count > 1; count /= 2)
    {
        for (std::size_t i = 0; i < count / 2; ++i)
        {
            out[fine + count + i] = std::max(out[fine + 2 * i], out[fine + 2 * i + 1]);
        }
        fine += count;
    }
}

std::optional<Math::MinMax> orthographicView(const Math::Mat4& viewProjection)
{
    using namespace DirectX;
    if (viewProjection._14 != 0.0F || viewProjection._24 != 0.0F || viewProjection._34 != 0.0F)
    {
        return std::nullopt;
    }
    const XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&viewProjection));
    XMVECTOR low = XMVectorReplicate(std::numeric_limits<float>::max());
    XMVECTOR high = XMVectorNegate(low);
    for (std::uint32_t corner = 0; corner < 8; ++corner)
    {
        const XMVECTOR at =
            XMVector3TransformCoord(XMVectorSet((corner & 1U) != 0 ? 1.0F : -1.0F, (corner & 2U) != 0 ? 1.0F : -1.0F,
                                                (corner & 4U) != 0 ? 1.0F : 0.0F, 1.0F),
                                    inverse);
        low = XMVectorMin(low, at);
        high = XMVectorMax(high, at);
    }
    Math::MinMax box;
    XMStoreFloat3(&box.min, low);
    XMStoreFloat3(&box.max, high);
    return box;
}

void buildLightGrid2D(const SpriteLighting& lighting, Math::Vec2 min, Math::Vec2 max, LightGrid2D& out)
{
    MEOW2_PROFILE_ZONE();
    out.lights.clear();
    out.cells.clear();
    out.shadowMaps.clear();
    out.dropped = 0;
    const float side = std::max({max.x - min.x, max.y - min.y, 1e-3F});
    out.origin = min;
    out.cellSize = side / static_cast<float>(c_maxLightCells2D);
    const auto cellsOf = [&out](float length)
    {
        return std::clamp(static_cast<std::uint32_t>(std::ceil(length / out.cellSize)), 1U, c_maxLightCells2D);
    };
    out.wide = cellsOf(max.x - min.x);
    out.high = cellsOf(max.y - min.y);

    // The lights that reach the area, global ones first, then the nearest to its middle.
    std::vector<std::pair<float, const Light2DDesc*>> near;
    const Math::Vec2 middle{(min.x + max.x) * 0.5F, (min.y + max.y) * 0.5F};
    for (const Light2DDesc& light : lighting.lights)
    {
        if (light.kind == Light2DKind::Global)
        {
            near.emplace_back(-1.0F, &light);
            continue;
        }
        const Math::Vec2 at{light.position.x, light.position.y};
        if (distance2ToBox(at, min, max) < light.range * light.range)
        {
            near.emplace_back(std::hypot(at.x - middle.x, at.y - middle.y), &light);
        }
    }
    std::ranges::stable_sort(near, {}, &std::pair<float, const Light2DDesc*>::first);
    if (near.size() > c_maxLights2D)
    {
        out.dropped = static_cast<std::uint32_t>(near.size()) - c_maxLights2D;
        near.resize(c_maxLights2D);
    }

    out.words = (static_cast<std::uint32_t>(near.size()) + 31) / 32;
    out.cells.resize(std::size_t{out.wide} * out.high * out.words);
    std::int32_t shadowMaps = 0;
    for (std::uint32_t index = 0; index < near.size(); ++index)
    {
        const Light2DDesc& light = *near[index].second;
        Light2DGpu gpu = toGpu(light);
        if (light.castShadows && !lighting.occluders.empty() &&
            shadowMaps < static_cast<std::int32_t>(c_maxShadowLights2D))
        {
            gpu.shadowMap = shadowMaps++;
            out.shadowMaps.resize(static_cast<std::size_t>(shadowMaps) * c_shadowMapSize2D);
            shadowMap2D(
                light, lighting.occluders,
                std::span<float, c_shadowMapSize2D>{out.shadowMaps.end() - c_shadowMapSize2D, out.shadowMaps.end()});
        }
        out.lights.push_back(gpu);

        // The cells its circle touches.
        const bool global = light.kind == Light2DKind::Global;
        const auto cell = [&out](float from, float origin, std::uint32_t count)
        {
            const float at = std::floor((from - origin) / out.cellSize);
            return static_cast<std::uint32_t>(std::clamp(at, 0.0F, static_cast<float>(count - 1)));
        };
        const std::uint32_t left = global ? 0 : cell(light.position.x - light.range, min.x, out.wide);
        const std::uint32_t right = global ? out.wide - 1 : cell(light.position.x + light.range, min.x, out.wide);
        const std::uint32_t bottom = global ? 0 : cell(light.position.y - light.range, min.y, out.high);
        const std::uint32_t top = global ? out.high - 1 : cell(light.position.y + light.range, min.y, out.high);
        for (std::uint32_t y = bottom; y <= top; ++y)
        {
            for (std::uint32_t x = left; x <= right; ++x)
            {
                const Math::Vec2 low{min.x + static_cast<float>(x) * out.cellSize,
                                     min.y + static_cast<float>(y) * out.cellSize};
                if (global || distance2ToBox({light.position.x, light.position.y}, low,
                                             {low.x + out.cellSize, low.y + out.cellSize}) < light.range * light.range)
                {
                    out.cells[(std::size_t{y} * out.wide + x) * out.words + index / 32] |= 1U << (index % 32);
                }
            }
        }
    }
}
} // namespace Meow2::Renderer
