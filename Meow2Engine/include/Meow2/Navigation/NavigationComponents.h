#pragma once

/// @file
/// @brief The navigation components (NavAgent, NavLink, NavObstacle) and the scene's Navigation setting.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Navigation/NavMesh.h>
#include <Meow2/Scene/Scene.h>

#include <entt/entity/entity.hpp>

namespace Meow2::Scene
{
class ComponentRegistry;
} // namespace Meow2::Scene

namespace Meow2::Navigation
{
/// @brief A character that walks over the navigation mesh, around walls and other agents: to `target` when it has
///        one, or wherever a script sends it (`entity:moveTo()`). Plain data.
///
/// What moves it is what it's made of: a CharacterController walks, a dynamic RigidBody (or RigidBody2D) is given a
/// velocity, anything else has its transform moved.
struct NavAgent
{
    float speed = 3.5F;               ///< Its fastest, m/s; ≥ 0.
    float acceleration = 12.0F;       ///< How fast it changes speed and direction, m/s²; > 0.
    float stoppingDistance = 0.2F;    ///< How near its target is near enough, metres; ≥ 0.
    float radius = 0.4F;              ///< The room it takes among other agents, metres; > 0. Walls are kept away by
                                      ///< the scene's Navigation setting instead.
    bool avoid = true;                ///< Steers around other agents.
    float turnSpeed = 540.0F;         ///< How fast it turns to where it walks, degrees per second; 0: never. 3D only,
                                      ///< and not a dynamic RigidBody.
    entt::entity target = entt::null; ///< Follow this entity; none: scripts say where to go.
};

/// @brief A way between two places the ground doesn't join: a jump, a ladder, a door. From the entity to `end`.
///        Plain data.
struct NavLink
{
    Math::Vec3 end{0.0F, 0.0F, 2.0F}; ///< Where it leads, in the entity's local space.
    bool bidirectional = true;        ///< Whether it's used backwards too.
    float radius = 0.6F;              ///< How far from the mesh its ends may be, metres.
    float arcHeight = 0.0F;           ///< Agents rise this high halfway across, metres: a jump. 0: straight.
    bool enabled = true;              ///< Whether it can be used now, e.g. a door's: open.
};

/// @brief Says how an entity's collider counts for navigation: it blocks the way, and nobody walks on top of it.
///        Plain data.
///
/// A static collider blocks without it, and its top is walkable. On a moving body (a crate, a door), which navigation
/// otherwise ignores, it blocks wherever the body comes to rest.
struct NavObstacle
{
    bool enabled = true; ///< Off: navigation ignores the collider altogether.
};

/// @brief The scene's navigation setting: who the mesh is for, and the baked one. Plain data.
struct NavigationSettings
{
    NavMeshSettings mesh{};  ///< The agent and the cells.
    float flatMargin = 5.0F; ///< 2D scenes: how far the ground goes beyond the outermost colliders, metres; ≥ 0.
    AssetId baked{};         ///< The `.m2nav` file made by the editor's Bake; none: built when the game starts.
};

/// @brief A scene's navigation setting.
/// @param scene The scene.
/// @return It, or the defaults when the scene has none of its own.
[[nodiscard]] NavigationSettings navigationSettings(const Scene::Scene& scene);

/// @brief Sets a scene's navigation setting.
/// @param scene    The scene.
/// @param settings The new values.
void setNavigationSettings(Scene::Scene& scene, const NavigationSettings& settings);

/// @brief Registers NavAgent, NavLink, NavObstacle and the Navigation setting, for scene files, the Inspector, scripts
///        and agents.
/// @param registry Where.
void registerNavigationComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Navigation
