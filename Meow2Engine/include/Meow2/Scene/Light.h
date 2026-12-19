#pragma once

/// @file
/// @brief The Light component: a point or spot light on an entity.

#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>

namespace Meow2::Scene
{
/// @brief What shape a Light's light has.
enum class LightType : std::uint8_t
{
    Point, ///< Shines in every direction from the entity's position (a bulb).
    Spot,  ///< Shines in a cone along the entity's +Z (a torch, a stage light).
};

/// @brief Makes an entity a light, at its WorldTransform. Plain data.
///
/// Brightness falls with the square of the distance, as real light does, and is faded smoothly to nothing at
/// @ref range, so a light costs nothing beyond it. The scale in the world transform is ignored. The sun isn't a Light:
/// it belongs to the scene (Environment).
struct Light
{
    LightType type = LightType::Point;         ///< Point or spot.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour; alpha is unused.
    float intensity = 10.0F;  ///< Brightness one metre away, in the units of Environment::sunIntensity. Not below 0.
    float range = 10.0F;      ///< Metres the light reaches; nothing beyond it is lit.
    float innerAngle = 20.0F; ///< Spot: degrees from the axis to where the cone is at full brightness, 0 to outerAngle.
    float outerAngle = 30.0F; ///< Spot: degrees from the axis to where the cone ends, up to 89.
    bool enabled = true;      ///< Off, it lights nothing and costs nothing.
    bool castShadows = false; ///< Whether meshes block it. Costs shadow maps: one for a spot up to 50°, else six.
    float size = 0.05F;       ///< Metres across the lamp's radius: the larger, the softer its shadows get with distance
                              ///< from what casts them. 0: sharp edges.
};
} // namespace Meow2::Scene
