#pragma once

/// @file
/// @brief FlightAgent, which flies an entity through open space, and FlightScene, which moves all of them.
/// @see docs/wiki/Flight.md

#include <Meow2/Core/Result.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <entt/entity/entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Physics
{
class PhysicsScene;
class PhysicsWorld;
} // namespace Meow2::Physics

namespace Meow2::Scene
{
class TransformHierarchy;
} // namespace Meow2::Scene

namespace Meow2::Navigation
{
/// @brief What a FlightAgent does.
enum class FlightOrder : std::uint8_t
{
    None,   ///< Brakes, then stays where it is.
    GoTo,   ///< Flies to FlightAgent::destination.
    Chase,  ///< Flies after its target, up to FlightAgent::distance from it.
    Flee,   ///< Flies away from its target until FlightAgent::distance from it.
    Orbit,  ///< Circles its target at FlightAgent::distance.
    Follow, ///< Keeps its place in its target's formation: FlightAgent::offset.
};

/// @brief A ship, drone or fish that steers through open 3D space: to a place or after another entity, around the
///        others and around colliders. Plain data.
///
/// What moves it is what it's made of: a dynamic RigidBody is given a velocity and a spin, so it can be pushed;
/// anything else has its transform moved. Scripts give orders by functions (`entity:chase()`), which write them here.
struct FlightAgent
{
    float speed = 20.0F;                   ///< Its fastest, m/s; ≥ 0.
    float acceleration = 20.0F;            ///< How fast it changes speed and direction, m/s²; > 0.
    float turnSpeed = 180.0F;              ///< How fast it turns, degrees per second; ≥ 0.
    bool alongNose = true;                 ///< Flies only where it points, as a plane does; off: any way, as a drone.
    float bank = 40.0F;                    ///< How far it leans into turns, degrees.
    float radius = 1.0F;                   ///< The room it needs, metres; > 0.
    bool avoidAgents = true;               ///< Steers around other FlightAgents.
    bool avoidColliders = true;            ///< Steers around colliders.
    float lookAhead = 2.0F;                ///< How far ahead it looks for colliders, seconds of flight.
    FlightOrder order = FlightOrder::None; ///< What it does.
    entt::entity target = entt::null;      ///< Whom: Chase, Flee, Orbit and Follow.
    Math::Vec3 destination{};              ///< Where: GoTo, in the world.
    float stoppingDistance = 1.0F;         ///< How near its place is near enough, metres: GoTo and Follow.
    float distance = 20.0F;                ///< From its target, metres: Chase, Flee and Orbit.
    Math::Vec3 offset{0.0F, 0.0F, -5.0F};  ///< Its place beside its target, in the target's own directions: Follow.
};

/// @brief How an agent's order stands.
enum class FlightStatus : std::uint8_t
{
    Idle,    ///< It has none, or its target is gone.
    Flying,  ///< On its way; always, in an orbit.
    Arrived, ///< There: in its place, near enough, or far enough away.
};

/// @brief What a FlightScene works on. Plain data; everything must outlive it.
struct FlightSceneDeps
{
    Scene::Scene& scene;                            ///< The entities.
    Scene::TransformHierarchy& transforms;          ///< Their transforms: read, and written for agents.
    Jobs::JobSystem& jobs;                          ///< Works out many agents at once.
    const Physics::PhysicsScene* physics = nullptr; ///< Finds agents' bodies; null: they're moved by their transforms.
    Physics::PhysicsWorld* world = nullptr;         ///< Where colliders are; needs `physics` too.
};

/// @brief Moves a scene's FlightAgents.
///
/// - **Steering:** each step every agent's order gives a velocity it would like; what's in the way bends it, and the
///   agent's acceleration and turning limit what comes of it.
/// - **Other agents** are found through a grid, and avoided where they will be rather than where they are.
/// - **Colliders** are looked for with a swept sphere, a quarter of the agents each step. It finds a way around an
///   asteroid, not out of a maze: for that, send agents from place to place.
/// - **3D scenes only**: in a 2D scene agents do nothing.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread. fixedUpdate() runs jobs and returns when they're done.
class FlightScene
{
public:
    /// @brief One with no agents in the air.
    /// @param deps What it works on.
    explicit FlightScene(const FlightSceneDeps& deps);

    ~FlightScene();

    FlightScene(const FlightScene&) = delete;            ///< Not copyable: agents' velocities are its own.
    FlightScene& operator=(const FlightScene&) = delete; ///< Not copyable.

    /// @brief One step: moves every agent. After scripts, before the physics' step.
    /// @param seconds The step, > 0.
    void fixedUpdate(float seconds);

    /// @brief How an agent's order stood after the last step.
    /// @param entity The entity.
    /// @return It; Idle for one that isn't an agent, and Flying for an order given since.
    [[nodiscard]] FlightStatus status(entt::entity entity) const;

    /// @brief An agent's velocity.
    /// @param entity The entity.
    /// @return Metres per second; zero for one that isn't an agent.
    [[nodiscard]] Math::Vec3 velocity(entt::entity entity) const;

    /// @brief Sets an agent's velocity, e.g. of one that appears in full flight.
    /// @param entity   The entity.
    /// @param velocity Metres per second.
    /// @return Nothing, or InvalidArgument when it's no agent or the velocity isn't finite.
    Result<void> setVelocity(entt::entity entity, const Math::Vec3& velocity);

    /// @brief How many agents the last step moved.
    /// @return The count.
    [[nodiscard]] std::size_t agentCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Navigation

/// @brief Names of FlightOrder's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::Navigation::FlightOrder>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 6> c_names{"none", "goTo", "chase", "flee", "orbit", "follow"};
};
