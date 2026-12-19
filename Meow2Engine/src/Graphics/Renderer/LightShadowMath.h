#pragma once

/// @file
/// @brief What the shadow maps and the ray-traced shadows of point and spot lights share. Private to GpuScene's
/// sources.

#include <Meow2/Graphics/Renderer/LightGrid.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Bounds.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Meow2::Renderer
{
/// @brief The closest near plane, in metres, for a lamp with no size.
inline constexpr float c_nearestPlane = 0.02F;

/// @brief Where a light's shadows start: at the lamp's surface, so the lamp's own model doesn't hide its light.
inline float nearPlaneOf(const LightDesc& light)
{
    return std::min(std::max(light.size, c_nearestPlane), light.range * 0.5F);
}

/// @brief How large a light looks, in pixels across: what its shadow's size and importance come from.
inline float pixelsAcross(const Math::Sphere& reach, const Shader::FrameConstants& constants)
{
    const float scale = constants.projection._22 * constants.viewport.y * reach.radius;
    if (constants.projection._34 == 0.0F)
    {
        return scale; // orthographic: the same at every distance
    }
    const float distance =
        std::hypot(reach.center.x - constants.cameraPosition.x, reach.center.y - constants.cameraPosition.y,
                   reach.center.z - constants.cameraPosition.z);
    return scale / std::max(distance, 1e-3F);
}

/// @brief What a light is known by from frame to frame: its key, or without one its place in the list, kept apart from
///        keys by the top bit.
inline std::uint64_t lightKeyOf(const LightDesc& light, std::uint32_t index)
{
    return light.key != 0 ? light.key : (std::uint64_t{1} << 63U) | index;
}
} // namespace Meow2::Renderer
