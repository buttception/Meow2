#pragma once

/// @file
/// @brief LightOccluders2D: what blocks a scene's 2D lights, from its Collider2D shapes.

#include <Meow2/Graphics/Renderer/Lights2D.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Meow2::Game
{
/// @brief Turns a scene's colliders into what blocks 2D light, and keeps each until it changes: tracing a level's
///        tilemap costs far more than checking that it's the same one.
///
/// Every Collider2D blocks light, except sensors and those with `blocksLight` off. Boxes, circles, capsules, polygons
/// and tilemap outlines are closed shapes, lit themselves with their shadow behind them; an open chain is a line.
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene.
class LightOccluders2D
{
public:
    /// @brief Fills `out` with a scene's occluders, for colliders on entities with a WorldTransform.
    /// @param scene    The scene.
    /// @param[out] out Replaced, in no particular order.
    void gather(Scene::Scene& scene, std::vector<std::shared_ptr<const Renderer::Occluder2D>>& out);

    /// @brief How many occluders have been built (first seen, moved or changed), for tests and stats.
    /// @return The count since construction.
    [[nodiscard]] std::uint64_t builds() const
    {
        return m_builds;
    }

private:
    /// @brief An occluder as last built: what it was built from, and the result.
    struct Cached
    {
        Physics2D::Collider2D collider;                      ///< The component as it was.
        Math::Mat4 world{};                                  ///< Its entity's world matrix.
        Renderer::Tilemap map;                               ///< `tilemap` shape: its grid (only what shapes it).
        std::shared_ptr<const Renderer::Occluder2D> built{}; ///< Null when there's nothing to block light with.
        bool seen = false;                                   ///< Found in this gather (the others are dropped).
    };

    std::unordered_map<std::uint32_t, Cached> m_cached; ///< By entity.
    std::uint64_t m_builds = 0;                         ///< builds().
};

/// @brief Everything that lights a 2D scene's sprites: its lights, what blocks them if one casts shadows, and its
///        ambient light. A 3D scene, whose sprites aren't lit, gets none.
/// @param scene         The scene.
/// @param occluders     Keeps its colliders' outlines from one call to the next.
/// @param[out] lighting Replaced.
void gatherSpriteLighting(Scene::Scene& scene, LightOccluders2D& occluders, Renderer::SpriteLighting& lighting);
} // namespace Meow2::Game
