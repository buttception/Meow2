#pragma once

/// @file
/// @brief The stars of a scene as the renderer sees them, and which of them light a camera, and how.

#include <Meow2/Graphics/Renderer/LightGrid.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <span>
#include <vector>

namespace Meow2::Renderer
{
/// @brief One star for SkyAtmosphere::setStars(). Plain data; see Scene::Star for what the values do.
struct StarDesc
{
    std::uint64_t key = 0;                     ///< Names it from frame to frame; not 0.
    Math::Vec3 position{};                     ///< Its centre, world space.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour.
    float radius = 100.0F;                     ///< Metres; > 0.
    float intensity = 3.0F;                    ///< Its light at falloffDistance.
    float falloffDistance = 0.0F;              ///< Metres; 0: as bright everywhere.
    float glow = 1.0F;                         ///< Its halo.
    float activity = 0.5F;                     ///< Its surface.
};

/// @brief A sun as one camera sees it: light from one direction. Plain data.
struct SunLight
{
    Math::Vec3 direction{0.0F, 1.0F, 0.0F};    ///< Towards it, unit length.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour.
    float intensity = 0.0F;                    ///< Multiplies `color`.
    float angle = 0.0F;                        ///< Radians across its disc, which softens its shadows.
};

/// @brief The suns that light one camera: what chooseSuns() makes, and remembers from frame to frame. Plain data.
struct ViewSuns
{
    std::uint64_t key = 0;          ///< The star that is the main light; 0: the scene's own sun.
    SunLight main{};                ///< The main light, the one with shadows.
    std::vector<LightDesc> lamps{}; ///< The others, as lamps that reach everything and cast no shadows.
    std::vector<SunLight> seen{};   ///< All of them, the scene's own sun first; empty without stars.
};

/// @brief Every enabled Scene::Star with a WorldTransform.
/// @param scene The scene, after TransformHierarchy::update(). Not changed (see gatherInstances()).
/// @param out   Cleared, then filled; at most MEOW2_MAX_STARS.
void gatherStars(Scene::Scene& scene, std::vector<StarDesc>& out);

/// @brief How brightly a star lights things at a distance.
/// @param star     The star.
/// @param distance Metres from its centre.
/// @return What multiplies its colour: up to four times its intensity nearer than its fall-off distance.
[[nodiscard]] float starLight(const StarDesc& star, float distance);

/// @brief Picks the light with shadows for a camera, the brightest of the scene's own sun and its stars there, and
///        makes lamps of the others.
///
/// A star that is the main light stays it until another is a tenth brighter, so a camera halfway between two doesn't
/// flicker between them. Without stars the scene's own sun comes through untouched.
/// @param sun    The scene's own sun (or its moon).
/// @param stars  The stars.
/// @param camera Where the camera is.
/// @param suns   [in,out] The camera's, from its last frame; filled again.
void chooseSuns(const SunLight& sun, std::span<const StarDesc> stars, const Math::Vec3& camera, ViewSuns& suns);

/// @brief Whether the light of the suns changed so much that light bouncing around a scene must be gathered again.
///        Slow changes, as from a camera flying by, are followed without.
/// @param a Suns, from ViewSuns::seen.
/// @param b Others.
/// @return True if one came, went, moved by some degrees or changed its brightness by a quarter.
[[nodiscard]] bool sunsDiffer(std::span<const SunLight> a, std::span<const SunLight> b);
} // namespace Meow2::Renderer
