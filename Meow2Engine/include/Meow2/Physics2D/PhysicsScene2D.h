#pragma once

/// @file
/// @brief PhysicsScene2D: a Scene's RigidBody2D and Collider2D components as PhysicsWorld2D bodies.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Meow2::Physics2D
{
/// @brief Which cells of a tilemap are solid, for a `tilemap` Collider2D: the grid without its tiles. Plain data.
struct TileGrid
{
    std::int32_t width = 0;            ///< Cells across.
    std::int32_t height = 0;           ///< Cells down.
    float cellSize = 1.0F;             ///< A cell's size in the entity's local units.
    std::vector<std::uint8_t> solid{}; ///< width × height flags, row by row from the top row; non-zero is solid.
};

/// @brief Finds an entity's tile grid (the renderer's Tilemap: Physics2D doesn't depend on the renderer, so the app
///        says how to find it); empty when the entity has none.
using TilesOfEntity = std::function<std::optional<TileGrid>(const Scene::Scene& scene, entt::entity entity)>;

/// @brief The outlines of a grid's solid cells as closed loops, in the grid's local space (the top-left corner at the
///        origin, rows going down −Y, `cellSize` per cell), each turning clockwise around solid and counter-clockwise
///        around holes: as chains, solid on their left, they keep bodies out of the solid cells. Straight runs are one
///        segment; cells touching only at a corner make separate loops.
/// @param grid The grid.
/// @return The loops, each 4 points or more; none for a grid without solid cells.
[[nodiscard]] std::vector<std::vector<Math::Vec2>> tileOutlines(const TileGrid& grid);

/// @brief What a PhysicsScene2D works on. Plain data (references); everything must outlive it.
struct PhysicsScene2DDeps
{
    Scene::Scene& scene;                   ///< The entities, with their 2D physics components.
    Scene::TransformHierarchy& transforms; ///< Their transforms: read for bodies, written back for dynamic ones.
    PhysicsWorld2D& world;                 ///< Where the bodies go.
    Log::Logger& log;                      ///< Receives what couldn't be built.
    TilesOfEntity tilesOf{};               ///< `tilemap` Colliders' grids; unset: they're skipped.
};

/// @brief Turns a scene's RigidBody2D and Collider2D components into PhysicsWorld2D bodies, and keeps the two in step
///        each fixed step: the 2D twin of Physics::PhysicsScene, with the same rules.
///
/// - **The plane:** an entity's position is its world X and Y, its angle its turn about Z (from its world matrix: the
///   direction its X axis points). Its Z is kept as it is (the drawing order of sprites is their own, but a Z still
///   says what's in front of 3D things).
/// - **Chains and tilemaps** are static scenery only (one body per chain, and one per outline loop of a tilemap).
/// - **Bodies** (build()): a Collider2D with no RigidBody2D on its entity or an ancestor is a static body of its own;
///   a RigidBody2D's body takes its own Collider2D and its descendants' as one compound, each placed where its entity
///   is relative to the body. Sizes follow the entity's world scale (a circle's radius the larger of X and Y). Bodies
///   are made in EntityId order, so every run gives the same results.
/// - **Steps** (step()): kinematic bodies are moved to where their entities now are, the world steps, and awake
///   dynamic bodies write their position and angle back to their entities' LocalTransform (made local to the parent;
///   the scale and Z kept, the rotation a turn about Z).
/// - It builds once: the editor builds on Play and throws everything away on Stop.
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene (the main thread, in fixedUpdate).
/// @par Lifetime
/// Everything in PhysicsScene2DDeps must outlive it; destroying it destroys its bodies.
class PhysicsScene2D
{
public:
    /// @brief A scene without bodies yet.
    /// @param deps What it works on.
    explicit PhysicsScene2D(PhysicsScene2DDeps deps);

    /// @brief Destroys its bodies.
    ~PhysicsScene2D();

    PhysicsScene2D(const PhysicsScene2D&) = delete;            ///< Not copyable: owns bodies.
    PhysicsScene2D& operator=(const PhysicsScene2D&) = delete; ///< Not copyable.

    /// @brief Creates a body for every RigidBody2D, and for every Collider2D not under one (destroying any made
    ///        before).
    /// @return What was skipped and why, one line each; empty when everything was built.
    std::vector<std::string> build();

    /// @brief One fixed step (see the class description).
    /// @param seconds The step, > 0.
    void step(float seconds);

    /// @brief The body an entity owns (a RigidBody2D, or a static Collider2D).
    /// @param entity The entity.
    /// @return Its body, or nothing (a child Collider2D is part of its RigidBody2D's body).
    [[nodiscard]] std::optional<BodyId> bodyOf(entt::entity entity) const;

    /// @brief How many bodies it made.
    /// @return The count.
    [[nodiscard]] std::size_t bodyCount() const
    {
        return m_bodies.size();
    }

private:
    /// @brief One body and the entity it moves. Plain data.
    struct Body
    {
        entt::entity entity = entt::null; ///< The RigidBody2D's or static Collider2D's entity.
        BodyId id{};                      ///< In the world.
        MotionType motion = MotionType::Static;
    };

    /// @brief Destroys every body.
    void clear();

    /// @brief Writes a body's pose back to its entity's LocalTransform.
    void writeBack(entt::entity entity, Math::Vec2 position, float angle);

    PhysicsScene2DDeps m_deps;
    std::vector<Body> m_bodies;
};
} // namespace Meow2::Physics2D
