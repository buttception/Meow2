/// @file
/// @brief The components of clouds to fly through: Nebula, and LightningTarget for what its lightning may strike.
/// @see docs/wiki/Nebulas.md

#pragma once

#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace Meow2::Effects
{
/// @brief The outline a nebula's puffs fill.
enum class NebulaShape : std::uint8_t
{
    Ellipsoid, ///< Round.
    Box        ///< With flat sides, to lay clouds side by side.
};

/// @brief A cloud with depth around the entity: seen from outside and inside, lit by the suns and lamps around it, with
///        lightning if wanted. Turned and scaled with the entity. Not in 2D scenes. A component: plain data.
struct Nebula
{
    bool enabled = true;                        ///< Whether it's there.
    NebulaShape shape = NebulaShape::Ellipsoid; ///< Its outline.
    Math::Vec3 size{300.0F, 180.0F, 300.0F}; ///< From end to end along each axis, metres (the entity's scale applies).
    float visibility = 80.0F;           ///< How far one sees through its thickest parts, metres: smaller is thicker.
    float coverage = 0.6F;              ///< How much of the outline is filled, 0 (nothing) to 1 (no gaps).
    float softness = 0.6F;              ///< How far in from the outline it thins out: 0 a sharp edge, 1 to the middle.
    float puffSize = 60.0F;             ///< The size of its billows, metres.
    float detail = 0.5F;                ///< How torn their edges are, 0 (smooth) to 1 (wisps).
    std::int32_t seed = 1;              ///< Another number, another cloud.
    Math::Vec3 drift{1.0F, 0.0F, 0.5F}; ///< How fast the billows move through it, m/s, along its own axes.
    Math::Color color{0.35F, 0.55F, 1.0F, 1.0F};    ///< Linear colour of the light its thin parts pass on.
    Math::Color colorDeep{0.4F, 0.08F, 0.6F, 1.0F}; ///< And its thick ones.
    Math::Color glow{0.15F, 0.2F, 0.6F, 1.0F};      ///< Linear colour of its own light.
    float glowStrength = 0.15F;                     ///< Multiplies `glow`; 0: it only passes light on.
    float sunlight = 0.8F;                          ///< How brightly the suns light it; 1 is realistic.
    float anisotropy = 0.4F; ///< Brighter towards the light (0 to 0.9), evenly (0), or away from it (down to -0.9).
    bool lightning = false;  ///< Streaks of lightning inside, and strikes on what has a LightningTarget.
    float flashesPerMinute = 20.0F; ///< How many streaks, on average.
    float strikesPerMinute = 3.0F;  ///< How often a target in its thickest parts is hit, on average;
                                    ///< less where it's thin, never outside.
    float strikeStrength = 1.0F;    ///< Handed to the scripts of what's hit, to use as they like.
    float lightningLength = 120.0F; ///< A streak from end to end, metres, about.
    Math::Color lightningColor{0.6F, 0.7F, 1.0F, 1.0F}; ///< Linear colour of the streaks and their light.
    float lightningBrightness = 1.0F;                   ///< Multiplies their light.
};

/// @brief Lets the lightning of nebulas strike the entity. A component: plain data.
struct LightningTarget
{
    bool enabled = true; ///< Whether it can be hit.
    float chance = 1.0F; ///< Multiplies how often: 2 draws twice as many strikes.
};

/// @brief Registers Nebula and LightningTarget for scene files, the Inspector, scripts and MCP.
/// @param registry Where.
void registerNebulaComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Effects

namespace Meow2::Scene
{
/// @brief Names of Effects::NebulaShape's values.
template <>
struct EnumNames<Effects::NebulaShape>
{
    /// @brief The names, in the values' order.
    static constexpr std::array<std::string_view, 2> c_names{"ellipsoid", "box"};
};
} // namespace Meow2::Scene
