#pragma once

/// @file
/// @brief The Star component: a sun in the world, of any kind, colour and size.

#include <Meow2/Math/Color.h>

namespace Meow2::Scene
{
/// @brief Makes an entity a star, at its WorldTransform: a glowing sphere that lights the scene. Plain data.
///
/// Any number can shine at once, beside the scene's own sun (Environment). Of all of them, the brightest at a camera
/// is that camera's main light and casts its shadows; the others light everything too, without shadows. So a camera
/// that flies from one star to another is handed over on the way.
///
/// The scale and rotation in the world transform are ignored. 2D scenes have no stars.
struct Star
{
    Math::Color color{1.0F, 0.82F, 0.5F, 1.0F}; ///< Linear colour of its surface and its light; alpha is unused.
    float radius = 100.0F;                      ///< Metres. The larger it looks, the softer its shadows.
    float intensity = 3.0F;                     ///< How brightly it lights things, in the units of
                                                ///< Environment::sunIntensity: at falloffDistance, or everywhere when
                                                ///< that's 0. 0: it only shows.
    float falloffDistance = 0.0F; ///< Metres from its centre where it lights with `intensity`: farther away less, with
                                  ///< the square of the distance, nearer up to four times as much. 0: the same
                                  ///< everywhere.
    float glow = 1.0F;            ///< The halo around it: 0 none, 1 as bright as it is.
    float activity = 0.5F;        ///< How restless its surface is: 0 a smooth ball, 1 boiling, with dark spots.
    bool enabled = true;          ///< Off, it neither shows nor lights.
};
} // namespace Meow2::Scene
