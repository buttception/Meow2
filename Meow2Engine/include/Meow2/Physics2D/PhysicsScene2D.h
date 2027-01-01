#pragma once

/// @file
/// @brief PhysicsScene2D: a Scene's RigidBody2D and Collider2D components as PhysicsWorld2D bodies.

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
    /// @brief The project's layers, those `world` was made with (Physics::PhysicsLayer names them); null: only
    ///        "Default".
    const Physics::CollisionLayers* layers = nullptr;
};

/// @brief Turns a scene's 2D physics components into PhysicsWorld2D bodies, joints and characters, and keeps the two
///        in step each fixed step: the 2D twin of Physics::PhysicsScene, with the same rules.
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
/// - **Joints** (Joint2D) are made after the bodies, in EntityId order: between the body that moves the entity (its
///   own, or its RigidBody2D owner's) and the connected entity's, or the world. Anchors and the axis are turned into
///   world space once, at build.
/// - **Characters** (CharacterController2D) stand with their feet on their entity's origin. Each step, after the
///   world's, they walk at their move speed times setCharacterInput()'s, fall with the world's gravity (stopping on
///   the ground, riding along with what they stand on), jump at their jump speed, and write their feet's position
///   back (the angle kept).
/// - Entities made after build() join with add(); those destroyed lose their bodies, joints and characters in the next
///   step. Other changes to the components wait for the next build: the editor builds on Play and throws everything
///   away on Stop.
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene (the main thread, in fixedUpdate).
/// @par Lifetime
/// Everything in PhysicsScene2DDeps must outlive it; destroying it destroys its bodies, joints and characters.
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

    /// @brief Creates a body for every RigidBody2D and every Collider2D not under one, then a joint for every Joint2D
    ///        and a character for every CharacterController2D (destroying any made before).
    /// @return What was skipped and why, one line each; empty when everything was built.
    std::vector<std::string> build();

    /// @brief Creates the bodies, joints and characters of entities made after build(), where they are now. The others
    ///        aren't touched.
    /// @param entities New entities, whole trees with their world transforms in place
    ///                 (TransformHierarchy::placeNew()): a Collider2D under a RigidBody2D that isn't among them is
    ///                 skipped.
    /// @return What was skipped and why, one line each, as build() does.
    std::vector<std::string> add(std::span<const entt::entity> entities);

    /// @brief One fixed step (see the class description).
    /// @param seconds The step, > 0.
    void step(float seconds);

    /// @brief The body an entity owns (a RigidBody2D, or a static Collider2D).
    /// @param entity The entity.
    /// @return Its body, or nothing (a child Collider2D is part of its RigidBody2D's body).
    [[nodiscard]] std::optional<BodyId> bodyOf(entt::entity entity) const;

    /// @brief Puts an entity's dynamic body where its transform was just set to, as Physics::PhysicsScene::teleport().
    /// @param entity   The entity.
    /// @param position Its new position in the world.
    /// @param angle    Its new turn about Z, radians.
    void teleport(entt::entity entity, Math::Vec2 position, float angle);

    /// @brief How many bodies it made.
    /// @return The count.
    [[nodiscard]] std::size_t bodyCount() const
    {
        return m_bodies.size();
    }

    /// @brief How many joints it made (one per Joint2D that could be built).
    /// @return The count.
    [[nodiscard]] std::size_t jointCount() const
    {
        return m_joints.size();
    }

    /// @brief How many characters it made (one per CharacterController2D).
    /// @return The count.
    [[nodiscard]] std::size_t characterCount() const
    {
        return m_characters.size();
    }

    /// @brief The character an entity's CharacterController2D made.
    /// @param entity The entity.
    /// @return Its character, or nothing.
    [[nodiscard]] std::optional<CharacterId> characterOf(entt::entity entity) const;

    /// @brief What a character should do in the next steps: walk at its move speed times `move`, and jump once
    ///        when it next stands on the ground.
    /// @param entity The CharacterController2D's entity; others are ignored.
    /// @param move   −1 (left) to 1 (right); larger values count as ±1.
    /// @param jump   Whether to jump (a press waits for the next step; it's used up then, grounded or not).
    void setCharacterInput(entt::entity entity, float move, bool jump);

    /// @brief Walks a character at a velocity, for code that steers it (scripts, AI). Held until changed; replaces
    ///        setCharacterInput()'s walk, and is replaced by it.
    /// @param entity   The CharacterController2D's entity; others are ignored.
    /// @param velocity Along X, m/s; not limited by its move speed.
    void setCharacterVelocity(entt::entity entity, float velocity);

    /// @brief Makes a character jump in the next step, if it stands on the ground then.
    /// @param entity The CharacterController2D's entity; others are ignored.
    void jumpCharacter(entt::entity entity);

private:
    /// @brief One body and the entity it moves. Plain data.
    struct Body
    {
        entt::entity entity = entt::null; ///< The RigidBody2D's or static Collider2D's entity.
        BodyId id{};                      ///< In the world.
        MotionType motion = MotionType::Static;
    };

    /// @brief One joint and the entity whose component made it. Plain data.
    struct MadeJoint
    {
        entt::entity entity = entt::null; ///< The Joint2D's entity.
        JointId id{};                     ///< In the world.
    };

    /// @brief One character and the entity it moves. Plain data.
    struct Character
    {
        entt::entity entity = entt::null; ///< The CharacterController2D's entity.
        CharacterId id{};                 ///< In the world.
        float move = 0.0F;                ///< setCharacterInput()'s walk, −1..1, or setCharacterVelocity()'s m/s.
        bool steered = false;             ///< `move` is a velocity.
        Math::Vec3 placed{};              ///< Its entity's local position as last written: another one is a teleport.
        bool jump = false;                ///< A jump asked for and not yet made.
        float fallSpeed = 0.0F;           ///< Its vertical speed (gravity is ours to add), m/s, up positive.
    };

    /// @brief Destroys every character, joint and body.
    void clear();
    /// @brief Destroys the bodies, joints and characters whose entities are gone.
    void forgetDestroyed();
    /// @brief Makes what `entities` need, or every entity of the scene when it's null.
    std::vector<std::string> make(const std::unordered_set<entt::entity>* entities);
    /// @brief Builds the Joint2D components (after the bodies), adding what couldn't be built to `warnings`.
    void buildJoints(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings);
    /// @brief Builds the CharacterController2D components, adding what couldn't be built to `warnings`.
    void buildCharacters(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings);
    /// @brief Moves the characters for one step.
    void stepCharacters(float seconds);

    /// @brief Writes a body's pose back to its entity's LocalTransform.
    void writeBack(entt::entity entity, Math::Vec2 position, float angle);

    PhysicsScene2DDeps m_deps;
    std::vector<Body> m_bodies;
    std::unordered_map<entt::entity, BodyId> m_bodyOf; ///< The first body of each entity in `m_bodies`.
    std::vector<MadeJoint> m_joints;
    std::vector<Character> m_characters;
};
} // namespace Meow2::Physics2D
