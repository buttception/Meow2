/// @file
/// @brief A view's lights and depth bins (LightGrid.h).

#include "Meow2/Graphics/Renderer/LightGrid.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace Meow2::Renderer
{
namespace
{
/// @brief The widest a spot may be: at 90° its cone would be a plane, and its bounds useless.
constexpr float c_widestSpot = 1.55F;

/// @brief A spot's outer angle, kept in what the maths can do.
float outerAngleOf(const LightDesc& light)
{
    return std::clamp(light.outerAngle, 0.001F, c_widestSpot);
}

} // namespace

Shader::LightData lightData(const LightDesc& light)
{
    const Math::Sphere bounds = lightBounds(light);
    Shader::LightData out{};
    out.position = {light.position.x, light.position.y, light.position.z, light.range};
    out.color = {light.color.r * light.intensity, light.color.g * light.intensity, light.color.b * light.intensity,
                 bounds.radius};
    out.direction = {0.0F, 0.0F, 0.0F, -2.0F}; // no cone: below every cosine
    out.bounds = {bounds.center.x, bounds.center.y, bounds.center.z, 0.0F};
    out.shadow = {-1.0F, 0.0F, 0.0F, 0.0F}; // none, until GpuScene places its maps
    if (light.spot)
    {
        const float outer = outerAngleOf(light);
        const float cosOuter = std::cos(outer);
        const float cosInner = std::cos(std::clamp(light.innerAngle, 0.0F, outer));
        out.direction = {light.direction.x, light.direction.y, light.direction.z, cosOuter};
        out.bounds.w = 1.0F / std::max(cosInner - cosOuter, 1e-4F); // equal angles: a hard edge, not a division by 0
    }
    return out;
}

Math::Sphere lightBounds(const LightDesc& light)
{
    if (!light.spot)
    {
        return {.center = light.position, .radius = light.range};
    }
    // A narrow cone (below 45°) fits the sphere through its tip and the rim of its base; a wide one, the sphere around
    // its base. Both are the smallest around the cone.
    const float outer = outerAngleOf(light);
    const bool narrow = outer < std::numbers::pi_v<float> / 4.0F;
    const float radius = narrow ? light.range / (2.0F * std::cos(outer)) : light.range * std::sin(outer);
    const float along = narrow ? radius : light.range * std::cos(outer);
    return {.center = {light.position.x + light.direction.x * along, light.position.y + light.direction.y * along,
                       light.position.z + light.direction.z * along},
            .radius = radius};
}

void buildLightGrid(std::span<const LightDesc> lights, const Math::Mat4& view, const Math::Frustum& frustum,
                    LightGrid& grid)
{
    using namespace DirectX;
    /// A light in view, before sorting.
    struct Seen
    {
        float depth;         ///< Its bounds' centre along the view direction.
        std::uint32_t index; ///< Into `lights`.
    };
    grid.lights.clear();
    grid.sources.clear();
    grid.fogStrengths.clear();
    grid.bins.fill(MEOW2_LIGHT_BIN_EMPTY);
    grid.binScale = 0.0F;
    grid.dropped = 0;

    const XMMATRIX toView = XMLoadFloat4x4(&view);
    std::vector<Seen> seen;
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        const LightDesc& light = lights[i];
        if (!(light.intensity > 0.0F) || !(light.range > 0.0F))
        {
            continue; // also skips NaN
        }
        if (light.everywhere)
        {
            seen.push_back({.depth = -std::numeric_limits<float>::infinity(), .index = static_cast<std::uint32_t>(i)});
            continue;
        }
        const Math::Sphere bounds = lightBounds(light);
        if (Math::test(frustum, bounds) == Math::Containment::Outside)
        {
            continue;
        }
        const float depth = XMVectorGetZ(XMVector3Transform(XMLoadFloat3(&bounds.center), toView));
        seen.push_back({.depth = depth, .index = static_cast<std::uint32_t>(i)});
    }
    // Ties keep the scene's order, so two lights at one depth don't swap from frame to frame.
    std::sort(seen.begin(), seen.end(),
              [](const Seen& a, const Seen& b) { return a.depth != b.depth ? a.depth < b.depth : a.index < b.index; });
    if (seen.size() > MEOW2_MAX_LIGHTS)
    {
        grid.dropped = static_cast<std::uint32_t>(seen.size()) - MEOW2_MAX_LIGHTS;
        seen.resize(MEOW2_MAX_LIGHTS);
    }
    if (seen.empty())
    {
        return;
    }

    grid.lights.reserve(seen.size());
    float farthest = 0.0F;
    std::uint32_t everywhere = 0; // how many, all at the front
    for (const Seen& light : seen)
    {
        const Math::Sphere bounds = lightBounds(lights[light.index]);
        grid.lights.push_back(lightData(lights[light.index]));
        grid.sources.push_back(light.index);
        const float inFog = lights[light.index].fogStrength;
        grid.fogStrengths.push_back(std::isfinite(inFog) ? std::max(inFog, 0.0F) : 1.0F);
        if (lights[light.index].everywhere)
        {
            ++everywhere;
        }
        else
        {
            farthest = std::max(farthest, light.depth + bounds.radius);
        }
    }
    if (everywhere > 0)
    {
        grid.bins.fill((everywhere - 1) << 16U); // from the first light to the last of them
    }
    if (farthest <= 0.0F)
    {
        grid.lights.resize(everywhere); // the others are all behind the camera
        grid.sources.resize(everywhere);
        grid.fogStrengths.resize(everywhere);
        return;
    }
    constexpr auto c_bins = static_cast<float>(MEOW2_LIGHT_BINS);
    grid.binScale = c_bins / farthest;
    for (std::uint32_t i = everywhere; i < seen.size(); ++i)
    {
        // One bin of margin each way: the shader works the depth out again, with its own rounding.
        const float radius = grid.lights[i].color.w;
        const float first = std::floor((seen[i].depth - radius) * grid.binScale) - 1.0F;
        const float last = std::floor((seen[i].depth + radius) * grid.binScale) + 1.0F;
        const auto begin = static_cast<std::uint32_t>(std::clamp(first, 0.0F, c_bins - 1.0F));
        const auto end = static_cast<std::uint32_t>(std::clamp(last, 0.0F, c_bins - 1.0F));
        for (std::uint32_t bin = begin; bin <= end; ++bin)
        {
            // Lights come in order, so the first to reach a bin stays its first and the latest is its last.
            const std::uint32_t range = grid.bins[bin];
            grid.bins[bin] = (range == MEOW2_LIGHT_BIN_EMPTY ? i : (range & 0xFFFFU)) | (i << 16U);
        }
    }
}
} // namespace Meow2::Renderer
