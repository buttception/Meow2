#pragma once

/// @file
/// @brief NavigationScene: a scene's navigation mesh, kept up to date with its colliders, and its NavAgents walking
///        on it.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Navigation/NavGeometry.h>
#include <Meow2/Navigation/NavMesh.h>
#include <Meow2/Scene/Scene.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Log
{
class Logger;
} // namespace Meow2::Log

namespace Meow2::Physics
{
class PhysicsWorld;
} // namespace Meow2::Physics

namespace Meow2::Physics2D
{
class PhysicsWorld2D;
} // namespace Meow2::Physics2D

namespace Meow2::Scene
{
class TransformHierarchy;
} // namespace Meow2::Scene

namespace Meow2::Navigation
{
/// @brief What a NavigationScene works on. Plain data; everything must outlive it. The physics is optional: without
///        it, agents with bodies are moved by their transforms.
struct NavigationSceneDeps
{
    Scene::Scene& scene;                            ///< The entities.
    Scene::TransformHierarchy& transforms;          ///< Their transforms: read, and written for agents.
    Jobs::JobSystem& jobs;                          ///< Builds meshes.
    Log::Logger& log;                               ///< Receives problems.
    NavGeometrySource source{};                     ///< Where colliders' shapes are found.
    Physics::PhysicsScene* physics = nullptr;       ///< Moves CharacterControllers.
    Physics::PhysicsWorld* world = nullptr;         ///< Moves dynamic RigidBodies; needs `physics` too.
    Physics2D::PhysicsScene2D* physics2D = nullptr; ///< Finds RigidBody2Ds' bodies.
    Physics2D::PhysicsWorld2D* world2D = nullptr;   ///< Moves dynamic RigidBody2Ds; needs `physics2D` too.
    /// @brief Reads a `.m2nav` asset's bytes; unset: meshes are always built.
    std::function<Result<std::vector<std::byte>>(AssetId)> readBaked{};
};

/// @brief How an agent's order to go somewhere stands.
enum class NavMoveStatus : std::uint8_t
{
    Idle,    ///< It has none.
    Moving,  ///< On its way.
    Arrived, ///< Within its stopping distance.
    Failed   ///< It can't get there (it went as near as it could), or got stuck.
};

/// @brief Whether the scene's baked mesh is of use.
enum class NavBakeState : std::uint8_t
{
    None,     ///< The scene has none.
    Current,  ///< It fits the level.
    Outdated, ///< The level or the settings changed since; a new one is built when the game starts.
    Unusable  ///< The file can't be read.
};

/// @brief A NavLink in the mesh, for drawing. Plain data, in the scene's coordinates.
struct NavLinkShape
{
    entt::entity entity = entt::null; ///< Whose.
    Math::Vec3 start{};               ///< Where it begins.
    Math::Vec3 end{};                 ///< Where it ends.
    float arcHeight = 0.0F;           ///< NavLink::arcHeight.
    bool bidirectional = true;        ///< NavLink::bidirectional.
    bool enabled = true;              ///< NavLink::enabled.
    bool attached = false;            ///< Whether both ends found the mesh.
};

/// @brief A scene's navigation: its mesh, and its NavAgents.
///
/// - **The mesh** is made from the scene's colliders (navRoleOf()) for the agent in its Navigation setting; from the
///   setting's baked file when that still fits. In a 2D scene (Environment.mode) it's the level seen from above, for
///   top-down games; positions given to and by this class are always the scene's own.
/// - **Changes** (colliders and links that come, go or move) are looked for a few times a second, and the tiles around
///   them built again. A collider that moves is taken out, and put back where it comes to rest.
/// - **Agents** go to their NavAgent::target, or where moveTo() sends them, which counts until stopMoving(). They
///   steer around each other and cross NavLinks. Each step gives a CharacterController or a dynamic body its
///   velocity, and moves anything else by its transform. Between steps they may be moved by others.
/// - **Problems** are logged once each and listed by errors().
/// @par Thread safety
/// Not thread-safe: the scene's owner thread (the main thread). Meshes are built on the job system meanwhile.
class NavigationScene
{
public:
    /// @brief A scene without a mesh yet.
    /// @param deps What it works on.
    explicit NavigationScene(NavigationSceneDeps deps);

    ~NavigationScene();

    NavigationScene(const NavigationScene&) = delete;            ///< Not copyable: owns the mesh.
    NavigationScene& operator=(const NavigationScene&) = delete; ///< Not copyable.

    /// @brief Makes the mesh for the scene as it is: reads the baked one when it fits, else builds.
    /// @param useBaked False: always builds, e.g. to bake.
    /// @return Nothing, or why there's no mesh (also logged).
    Result<void> build(bool useBaked = true);

    /// @brief build(), unless that was tried before: for whoever needs the mesh now.
    /// @return Nothing, or why there's no mesh.
    Result<void> prepare();

    /// @brief Looks for changes in the scene and builds what they touch.
    /// @param atOnce True: colliders count where they are now, also while they move (the editor).
    /// @return How many tiles were built.
    std::uint32_t refresh(bool atOnce);

    /// @brief One step: follows changes, and moves the agents. Before the physics' step. The first agent has the mesh
    ///        made.
    /// @param seconds The step, > 0.
    void fixedUpdate(float seconds);

    /// @brief The mesh; in a 2D scene it lies flat (planeToNav()).
    /// @return It, or null without one.
    [[nodiscard]] const NavMesh* mesh() const;

    /// @brief How the scene's baked file compares with the level as last looked at (build(), refresh()).
    /// @return Its state.
    [[nodiscard]] NavBakeState bakeState() const;

    /// @brief The mesh's triangles and outline in the scene's coordinates.
    /// @return Them; empty without a mesh.
    [[nodiscard]] NavMeshShape shape() const;

    /// @brief The scene's NavLinks as they are in the mesh.
    /// @return Them.
    [[nodiscard]] std::vector<NavLinkShape> links() const;

    /// @brief Sends an agent somewhere. Asking again for (nearly) the same place changes nothing, so this can be
    ///        called every step.
    /// @param entity The NavAgent's entity.
    /// @param target Where.
    /// @return How it stands, or an error: InvalidArgument when the entity has no NavAgent, NotFound without a mesh.
    Result<NavMoveStatus> moveTo(entt::entity entity, const Math::Vec3& target);

    /// @brief Makes an agent stop where it is. One with a NavAgent::target goes on following that.
    /// @param entity The entity; one that isn't an agent does nothing.
    void stopMoving(entt::entity entity);

    /// @brief How an agent's order stands.
    /// @param entity The entity.
    /// @return It; Idle for one that isn't an agent.
    [[nodiscard]] NavMoveStatus status(entt::entity entity) const;

    /// @brief The way an agent has before it, for drawing.
    /// @param entity The entity.
    /// @return Its corners in the scene's coordinates, from where it is; empty when it isn't going anywhere.
    [[nodiscard]] std::vector<Math::Vec3> pathOf(entt::entity entity) const;

    /// @brief Where an agent wants to go.
    /// @param entity The entity.
    /// @return The place, or nothing.
    [[nodiscard]] std::optional<Math::Vec3> targetOf(entt::entity entity) const;

    /// @brief The shortest way between two places (NavMesh::findPath()).
    /// @param from Where from.
    /// @param to   Where to.
    /// @return The path in the scene's coordinates, or NotFound.
    [[nodiscard]] Result<NavPath> findPath(const Math::Vec3& from, const Math::Vec3& to) const;

    /// @brief The walkable point nearest to a place (NavMesh::nearestPoint()).
    /// @param position Where.
    /// @param reach    How far to look, metres; 0: a little more than the agent's size.
    /// @return The point, or nothing.
    [[nodiscard]] std::optional<Math::Vec3> nearestPoint(const Math::Vec3& position, float reach = 0.0F) const;

    /// @brief Whether a place can be walked to straight (NavMesh::raycast()).
    /// @param from Where from.
    /// @param to   Where to.
    /// @return Where walking straight ends, or NotFound.
    [[nodiscard]] Result<NavRaycast> raycast(const Math::Vec3& from, const Math::Vec3& to) const;

    /// @brief A random walkable point, reachable from a place.
    /// @param around Where from.
    /// @param radius How far away at most, metres.
    /// @return The point, or nothing. The same scene and calls give the same points.
    [[nodiscard]] std::optional<Math::Vec3> randomPoint(const Math::Vec3& around, float radius);

    /// @brief How many agents it moves.
    /// @return The count.
    [[nodiscard]] std::size_t agentCount() const;

    /// @brief The latest problems (at most 100), oldest first, each once.
    /// @return The messages; valid until the next call that changes them.
    [[nodiscard]] const std::vector<std::string>& errors() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Navigation
