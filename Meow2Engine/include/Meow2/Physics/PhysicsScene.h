#pragma once

/// @file
/// @brief PhysicsScene: a Scene's physics components (bodies, joints, characters) in a PhysicsWorld.

#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsWorld.h>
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

namespace Meow2::Physics
{
/// @brief Which mesh an entity shows, for its mesh Collider (the renderer's MeshRenderer; Physics doesn't depend on
///        the renderer, so the app says how to find it).
using MeshOfEntity = std::function<std::optional<AssetId>(const Scene::Scene& scene, entt::entity entity)>;

/// @brief A square grid of heights from 0 to 1, for a height-field Collider (heightMapFromImage()). Plain data.
struct HeightMap
{
    std::uint32_t sampleCount = 0; ///< Samples along each side.
    std::vector<float> heights{};  ///< sampleCount² values, 0..1, row by row (row z, column x).
};

/// @brief Finds the height map of a texture asset (Collider::heightMap); empty when it can't be read.
using HeightMapOf = std::function<std::optional<HeightMap>(AssetId texture)>;

/// @brief A grayscale picture as a height map: its red channel, 0..255 as 0..1, resampled (nearest) to a square of at
///        most `maxSamples` samples a side, so a large picture doesn't make a huge collider.
/// @param image      The picture, RGBA8.
/// @param maxSamples The most samples a side; at least 4.
/// @return The height map; empty for an empty picture.
[[nodiscard]] HeightMap heightMapFromImage(const Assets::Image& image, std::uint32_t maxSamples = 257);

/// @brief What a PhysicsScene works on. Plain data (references); everything must outlive it.
struct PhysicsSceneDeps
{
    Scene::Scene& scene;                   ///< The entities, with their physics components.
    Scene::TransformHierarchy& transforms; ///< Their transforms: read for bodies, written back for dynamic ones.
    PhysicsWorld& world;                   ///< Where the bodies go.
    const CollisionMeshes& meshes;         ///< The triangles of mesh Colliders.
    MeshOfEntity meshOf;                   ///< Which mesh an entity shows; unset: mesh Colliders are skipped.
    Log::Logger& log;                      ///< Receives what couldn't be built.
    HeightMapOf heightMapOf{};             ///< Height-field Colliders' heights; unset: they're skipped.
    /// @brief The project's layers, those `world` was made with (PhysicsLayer names them); null: only "Default".
    const CollisionLayers* layers = nullptr;
};

/// @brief Turns a scene's RigidBody and Collider components into PhysicsWorld bodies, and keeps the two in step each
///        fixed step (techstack §14, §23).
///
/// build() makes the bodies, by Unity's rules (PhysicsComponents.h):
/// - A Collider with no RigidBody on its entity or an ancestor becomes a static body of its own, at the entity's
///   world position and rotation, its size times the entity's world scale.
/// - A RigidBody's body takes its own Collider and its descendants' (those not under another RigidBody) as one
///   compound, each part placed where its entity is relative to the body. A RigidBody without any Collider is skipped
///   with a warning.
/// - A mesh Collider is the mesh's triangles on a static body, and a convex hull of its vertices on a moving one.
///
/// step() runs one fixed step: kinematic bodies are moved to where their entities now are (so gameplay or the editor
/// can drive them), the world steps, and dynamic bodies that are awake write their new position and rotation back to
/// their entities' LocalTransform (their scale is kept). The world transforms are updated after.
///
/// Entities made after build() join with add() (a prefab spawned by a script); those destroyed lose their bodies,
/// joints and characters in the next step. Components added or changed otherwise aren't seen until the next build (the
/// editor builds on Play and throws everything away on Stop).
/// @par Thread safety
/// Not thread-safe: the thread that owns the scene (the main thread, in fixedUpdate).
/// @par Lifetime
/// Everything in PhysicsSceneDeps must outlive it; destroying it destroys its bodies.
class PhysicsScene
{
public:
    /// @brief A scene without bodies yet.
    /// @param deps What it works on.
    explicit PhysicsScene(PhysicsSceneDeps deps);

    /// @brief Destroys its bodies.
    ~PhysicsScene();

    PhysicsScene(const PhysicsScene&) = delete;            ///< Not copyable: owns bodies.
    PhysicsScene& operator=(const PhysicsScene&) = delete; ///< Not copyable.

    /// @brief Creates a body for every RigidBody, and for every Collider not under one (destroying any made before).
    /// @return What was skipped and why, one line each (a RigidBody without a Collider, a mesh Collider whose mesh
    ///         isn't known, a size of 0); empty when everything was built.
    std::vector<std::string> build();

    /// @brief Creates the bodies, joints and characters of entities made after build(), where they are now. The others
    ///        aren't touched.
    /// @param entities New entities, whole trees with their world transforms in place
    ///                 (TransformHierarchy::placeNew()): a Collider under a RigidBody that isn't among them is skipped.
    /// @return What was skipped and why, one line each, as build() does.
    std::vector<std::string> add(std::span<const entt::entity> entities);

    /// @brief One fixed step (see the class description).
    /// @param seconds The step, > 0.
    void step(float seconds);

    /// @brief The body an entity owns (a RigidBody, or a static Collider).
    /// @param entity The entity.
    /// @return Its body, or nothing (a child Collider is part of its RigidBody's body).
    [[nodiscard]] std::optional<BodyId> bodyOf(entt::entity entity) const;

    /// @brief Puts an entity's dynamic body where its transform was just set to: a teleport, keeping its speed. Without
    ///        it the next step() would put the entity back where the body is. Other bodies follow their entity (or
    ///        never move), so nothing happens to them.
    /// @param entity   The entity.
    /// @param position Its new position in the world.
    /// @param rotation Its new rotation in the world.
    void teleport(entt::entity entity, const Math::WorldPosition& position, const Math::Quat& rotation);

    /// @brief How many bodies it made.
    /// @return The count.
    [[nodiscard]] std::size_t bodyCount() const
    {
        return m_bodies.size();
    }

    /// @brief How many joints it made (one per Joint component that could be built).
    /// @return The count.
    [[nodiscard]] std::size_t jointCount() const
    {
        return m_joints.size();
    }

    /// @brief How many characters it made (one per CharacterController).
    /// @return The count.
    [[nodiscard]] std::size_t characterCount() const
    {
        return m_characters.size();
    }

    /// @brief The character an entity's CharacterController made.
    /// @param entity The entity.
    /// @return Its character, or nothing.
    [[nodiscard]] std::optional<CharacterId> characterOf(entt::entity entity) const;

    /// @brief What a character should do in the next steps: walk in a direction at its move speed, and jump once
    ///        (only when it stands on the ground). Held until changed.
    /// @param entity The CharacterController's entity; others are ignored.
    /// @param move   World-space direction on the ground (Y is ignored); its length, up to 1, scales the speed.
    /// @param jump   Jump at the next step if standing on the ground.
    void setCharacterInput(entt::entity entity, Math::Vec3 move, bool jump);

    /// @brief Walks a character at a velocity, for code that steers it (scripts, AI). Held until changed; replaces
    ///        setCharacterInput()'s walk, and is replaced by it. Unlike with it, the character isn't turned: the caller
    ///        turns its entity.
    /// @param entity   The CharacterController's entity; others are ignored.
    /// @param velocity World space, m/s, on the ground (Y is ignored); not limited by its move speed.
    void setCharacterVelocity(entt::entity entity, Math::Vec3 velocity);

    /// @brief Makes a character jump in the next step, if it stands on the ground then.
    /// @param entity The CharacterController's entity; others are ignored.
    void jumpCharacter(entt::entity entity);

private:
    /// @brief One body and the entity it moves. Plain data.
    struct Body
    {
        entt::entity entity = entt::null; ///< The RigidBody's or static Collider's entity.
        BodyId id{};                      ///< In the world.
        MotionType motion = MotionType::Static;
    };

    /// @brief One joint and the entity whose component made it. Plain data.
    struct MadeJoint
    {
        entt::entity entity = entt::null; ///< The Joint's entity.
        JointId id{};                     ///< In the world.
    };

    /// @brief One character and the entity it moves. Plain data.
    struct Character
    {
        entt::entity entity = entt::null; ///< The CharacterController's entity.
        CharacterId id{};                 ///< In the world.
        Math::Vec3 move{};                ///< setCharacterInput()'s direction, or setCharacterVelocity()'s velocity.
        bool steered = false;             ///< `move` is a velocity, and its facing is the caller's.
        Math::Vec3 placed{};              ///< Its entity's local position as last written: another one is a teleport.
        bool jump = false;                ///< A jump asked for and not yet made.
        float fallSpeed = 0.0F;           ///< Its vertical speed (gravity is ours to add), m/s, up positive.
    };

    /// @brief Destroys every body, joint and character.
    void clear();
    /// @brief Destroys the bodies, joints and characters whose entities are gone.
    void forgetDestroyed();
    /// @brief Makes what `entities` need, or every entity of the scene when it's null.
    std::vector<std::string> make(const std::unordered_set<entt::entity>* entities);
    /// @brief Builds the Joint components (after the bodies), adding what couldn't be built to `warnings`.
    void buildJoints(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings);
    /// @brief Builds the CharacterController components, adding what couldn't be built to `warnings`.
    void buildCharacters(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings);
    /// @brief Moves the characters for one step.
    void stepCharacters(float seconds);
    /// @brief Writes a world pose back to an entity's LocalTransform (made local to its parent; its scale kept).
    void writeBack(entt::entity entity, const Math::WorldPosition& position, const Math::Quat& rotation);

    PhysicsSceneDeps m_deps;
    std::vector<Body> m_bodies;
    std::unordered_map<entt::entity, BodyId> m_bodyOf; ///< The first body of each entity in `m_bodies`.
    std::vector<MadeJoint> m_joints;
    std::vector<Character> m_characters;
};
} // namespace Meow2::Physics
