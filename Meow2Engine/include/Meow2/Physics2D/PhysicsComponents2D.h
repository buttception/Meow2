#pragma once

/// @file
/// @brief The 2D physics components: RigidBody2D, Collider2D, Joint2D and CharacterController2D, turned into
///        PhysicsWorld2D bodies, joints and characters by PhysicsScene2D.

#include <Meow2/Physics2D/PhysicsTypes2D.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Meow2::Physics2D
{
/// @brief Makes an entity a 2D rigid body: its Collider2D, and its descendants' (those not under another RigidBody2D),
///        become one body in the XY plane. Unity's rules, as in 3D (Physics::RigidBody). A component: plain data.
struct RigidBody2D
{
    MotionType motion = MotionType::Dynamic; ///< Moved by the simulation, by its transform (kinematic), or never.
    float mass = 0.0F;                       ///< kg; 0: from the colliders' area and density.
    float linearDamping = 0.0F;              ///< Slows its movement (1/s); ≥ 0.
    float angularDamping = 0.0F;             ///< Slows its spin (1/s); ≥ 0.
    float gravityScale = 1.0F;               ///< Multiplies gravity (0: floats).
    bool fixedRotation = false;              ///< Never turns: platformer characters.
    bool continuous = false;                 ///< A bullet: doesn't tunnel through other moving bodies.
    bool allowSleep = true;                  ///< May sleep at rest.
};

/// @brief The shape of a Collider2D.
enum class ColliderShape2D : std::uint8_t
{
    Box,     ///< `width` × `height`.
    Circle,  ///< `radius`.
    Capsule, ///< Upright: `height` overall (round ends included), `radius` wide.
    Polygon, ///< The convex hull of `points` (3 to 8 of them).
    Chain,   ///< A line through `points`, closed with `loop`: terrain. Static scenery only; solid on its left, walking
             ///< from one point to the next (ground listed left to right has a solid top).
    Tilemap, ///< The outline of the entity's Tilemap's non-empty cells, as chains bodies slide along without catching
             ///< on seams. Static scenery only.
};

/// @brief A collision shape in the entity's local XY plane, scaled by its world scale (X and Y). Without a
///        RigidBody2D on it or an ancestor it's static scenery. A component: plain data.
struct Collider2D
{
    ColliderShape2D shape = ColliderShape2D::Box; ///< Which shape.
    float offsetX = 0.0F;                         ///< Its centre across the entity, local units.
    float offsetY = 0.0F;                         ///< Its centre up the entity.
    float width = 1.0F;                           ///< Box: width; > 0.
    float height = 1.0F;                          ///< Box: height; capsule: overall height; > 0.
    float radius = 0.5F;                          ///< Circle and capsule; > 0.
    float density = 1.0F;                         ///< kg/m²; its body's mass is area × density unless set.
    float friction = 0.6F;                        ///< 0 (ice) and up.
    float restitution = 0.0F;                     ///< Bounciness, 0 to 1.
    bool sensor = false;                          ///< Detects bodies without pushing them.
    bool oneWay = false;                          ///< A one-way platform: bodies land on it from above (its local +Y)
                                                  ///< and pass through from below and the sides.
    std::vector<float> points{};                  ///< Polygon and chain: x, y, x, y, … in the entity's local units.
    bool loop = false;                            ///< Chain: joins the last point back to the first.
    bool blocksLight = true;                      ///< Casts shadows from 2D lights (a sensor never does).
};

/// @brief Holds its entity's 2D body to another entity's body, or to the world (Physics2D::JointType). A component:
///        plain data.
///
/// The anchors and axis are in the entity's local plane (scaled by its world scale), so the joint moves with the
/// entity in the editor; at Play they're turned into world space once.
struct Joint2D
{
    JointType type = JointType::Fixed;   ///< How it holds.
    entt::entity connected = entt::null; ///< The other entity (its RigidBody2D or static Collider2D); none: the world.
    float anchorX = 0.0F;                ///< Where it holds, across the entity, local units.
    float anchorY = 0.0F;                ///< Where it holds, up the entity.
    float axisAngle = 0.0F;              ///< Slider: the direction it moves along, degrees from the entity's +X.
    bool limited = false;                ///< Hinge and slider: whether the limits apply.
    float minLimit = 0.0F;               ///< Hinge: degrees, −180..0; slider and distance: metres.
    float maxLimit = 0.0F;               ///< Hinge: degrees, 0..180; slider and distance: metres. Distance with a
                                         ///< max of 0: a rod as long as the anchors are apart at Play.
    float connectedAnchorX = 0.0F;       ///< Distance: the point on the other entity, its local units (or world X).
    float connectedAnchorY = 0.0F;       ///< Distance: the point on the other entity, its local units (or world Y).
    bool collideConnected = false;       ///< Whether the two bodies still collide with each other.
};

/// @brief Makes its entity a 2D walking character (Physics2D::CharacterDesc): an upright capsule with its feet at
///        the entity's origin, in the XY plane. A component: plain data.
///
/// With `playerInput`, the editor's Play walks it with A and D (or the arrow keys) and jumps with Space, until
/// scripts (M10) drive characters. The capsule is its own: it needs no RigidBody2D or Collider2D.
struct CharacterController2D
{
    float height = 1.8F;      ///< Overall height, metres.
    float radius = 0.3F;      ///< Metres.
    float maxSlope = 50.0F;   ///< The steepest ground it stands on, degrees.
    float stepHeight = 0.25F; ///< The highest step it walks up, metres.
    float moveSpeed = 5.0F;   ///< Walking speed, m/s.
    float jumpSpeed = 7.0F;   ///< Upward speed of a jump, m/s (7 with Earth's gravity: about 2.5 m high).
    bool playerInput = false; ///< Driven by the keyboard in Play.
};

/// @brief Registers RigidBody2D, Collider2D, Joint2D and CharacterController2D for scene files, the Inspector and MCP.
/// @param registry Where.
void registerPhysics2DComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Physics2D

namespace Meow2::Scene
{
/// @brief Physics2D::MotionType's names in files and the Inspector.
template <>
struct EnumNames<Physics2D::MotionType>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"static", "kinematic", "dynamic"};
};

/// @brief ColliderShape2D's names in files and the Inspector.
template <>
struct EnumNames<Physics2D::ColliderShape2D>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 6> c_names{"box", "circle", "capsule", "polygon", "chain", "tilemap"};
};

/// @brief Physics2D::JointType's names in files and the Inspector.
template <>
struct EnumNames<Physics2D::JointType>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 4> c_names{"fixed", "hinge", "slider", "distance"};
};
} // namespace Meow2::Scene
