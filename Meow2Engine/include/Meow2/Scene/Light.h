#pragma once

/// @file
/// @brief The Light component: a point, spot or global light on an entity.

#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>

namespace Meow2::Scene
{
/// @brief What shape a Light's light has.
enum class LightType : std::uint8_t
{
    Point, ///< Shines in every direction from the entity's position (a bulb).
    Spot,  ///< Shines in a cone along the entity's +Z (a torch, a stage light); in a 2D scene along its +Y, so turning
           ///< it about Z aims it.
    Global ///< 2D scenes only: lights every lit sprite on its layers alike, wherever it stands. Lights nothing in 3D.
};

/// @brief Makes an entity a light, at its WorldTransform. Plain data.
///
/// Brightness falls with the square of the distance, as real light does, and is faded smoothly to nothing at
/// @ref range, so a light costs nothing beyond it. The scale in the world transform is ignored. The sun isn't a Light:
/// it belongs to the scene (Environment).
///
/// In a 2D scene it lights the sprites and tilemaps that are `lit`: distance counts in X and Y only, `intensity` is how
/// many times a sprite's own colour it shows at the light (1 is enough), and it fades smoothly to nothing at
/// @ref range. Colliders (Collider2D) block it when it casts shadows. Standing nearer the camera than the sprites (a
/// lower Z) makes normal maps look flatter.
struct Light
{
    LightType type = LightType::Point;         ///< Point, spot or global.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour; alpha is unused.
    float intensity = 10.0F;  ///< Brightness one metre away, in the units of Environment::sunIntensity (2D: at the
                              ///< light, as a multiple of a sprite's colour). Not below 0.
    float range = 10.0F;      ///< Metres the light reaches; nothing beyond it is lit.
    float innerAngle = 20.0F; ///< Spot: degrees from the axis to where the cone is at full brightness, 0 to outerAngle.
    float outerAngle = 30.0F; ///< Spot: degrees from the axis to where the cone ends, up to 89.
    bool enabled = true;      ///< Off, it lights nothing and costs nothing.
    bool castShadows = false; ///< Whether meshes block it. Costs shadow maps: one for a spot up to 50°, else six.
    float size = 0.05F;       ///< Metres across the lamp's radius: the larger, the softer its shadows get with distance
                              ///< from what casts them. 0: sharp edges.
    bool limitLayers = false; ///< 2D: light only sprites with a sorting layer from firstLayer to lastLayer.
    std::int32_t firstLayer = 0; ///< The lowest sorting layer it lights, with limitLayers.
    std::int32_t lastLayer = 0;  ///< The highest sorting layer it lights, with limitLayers.
    float fogStrength = 1.0F;    ///< 3D: how brightly its beam shows in fog (Environment::fog with lightShafts); 1 is
                                 ///< realistic, 0 not at all.
};
} // namespace Meow2::Scene
