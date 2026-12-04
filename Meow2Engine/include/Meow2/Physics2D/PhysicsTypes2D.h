#pragma once

/// @file
/// @brief The 2D physics API's plain data: body ids, shapes, body and world descriptions, query results and events.
///
/// Engine types only (Meow2/Math), no physics library's: the library is chosen at build time
/// (`MEOW2_PHYSICS2D_BACKEND`, techstack.md §14) and can be replaced without touching code that uses these.
/// - **Plane:** the world's XY plane, +X right and +Y up, as a 2D game sees it through the engine's camera looking
///   along +Z (techstack.md §10).
/// - **Angles:** radians, counter-clockwise seen that way: +π/2 turns +X onto +Y. An angle reads back within about
///   0.001 rad of what was set: Box2D turns angles into rotations with its own sine and cosine, which give the same
///   bits on every platform (std::sin doesn't), so simulations replay identically everywhere.
/// - **Units:** metres, kilograms, seconds. Box2D works best for moving things of 0.1 to 10 m: a game with pixel
///   art picks a pixels-per-metre scale rather than using pixels as units.

#include <Meow2/Math/Types.h>

#include <array>
#include <cstdint>
#include <limits>
#include <variant>
#include <vector>

namespace Meow2::Physics2D
{
/// @brief Names a body of one PhysicsWorld2D. Opaque: the backend packs its own handle into it, and a destroyed
///        body's id stays invalid even if the backend reuses the slot (PhysicsWorld2D::contains()). Plain data.
struct BodyId
{
    std::uint64_t value = 0; ///< 0: no body.

    /// @brief Ids are equal when they name the same body.
    friend bool operator==(const BodyId&, const BodyId&) = default;
};

/// @brief Whether an id names a body at all (not whether that body still exists: PhysicsWorld2D::contains()).
/// @param id The id.
/// @return False for the default, empty id.
[[nodiscard]] constexpr bool isSet(BodyId id) noexcept
{
    return id.value != 0;
}

/// @brief How a body moves.
enum class MotionType : std::uint8_t
{
    Static,    ///< Never moves (ground, walls). Two static bodies never collide.
    Kinematic, ///< Moved by code (moving platforms, doors) through PhysicsWorld2D::moveKinematic(); pushes dynamic
               ///< bodies but isn't pushed. Infinite mass.
    Dynamic    ///< Moved by the simulation: gravity, forces, impulses, contacts.
};

/// @brief Index of a collision layer, 0 to c_maxCollisionLayers - 1. Which layers collide is set per world
///        (PhysicsWorldDesc::layerMasks).
using CollisionLayer = std::uint8_t;

/// @brief The most collision layers a world has (one bit each in a 32-bit mask).
inline constexpr std::uint32_t c_maxCollisionLayers = 32;

/// @brief A layer mask with every layer set.
inline constexpr std::uint32_t c_allLayers = std::numeric_limits<std::uint32_t>::max();

/// @brief The most points a PolygonShape has (Box2D's limit).
inline constexpr std::uint32_t c_maxPolygonPoints = 8;

/// @brief A circle around the body's origin. Plain data.
struct CircleShape
{
    float radius = 0.5F; ///< Metres; > 0.
};

/// @brief A rectangle centred on the body's origin. Plain data.
struct BoxShape
{
    Math::Vec2 halfExtents{0.5F, 0.5F}; ///< Half the width and height, metres; each > 0.
};

/// @brief A capsule along the body's local Y axis, centred on its origin: a rectangle with a half circle on each end
///        (a character standing up). Plain data.
struct CapsuleShape
{
    float halfHeight = 0.5F; ///< Half the straight part's height (without the round ends), metres; > 0.
    float radius = 0.3F;     ///< Radius of the ends, metres; > 0.
};

/// @brief The convex hull of up to c_maxPolygonPoints points in the body's local space, optionally rounded. Plain
///        data.
struct PolygonShape
{
    std::vector<Math::Vec2> points{}; ///< 3 to c_maxPolygonPoints, not all on one line. The hull is computed.
    float radius = 0.0F;              ///< Rounds the corners by this many metres (grows the shape); ≥ 0.
};

/// @brief A line segment between two points in the body's local space: a thin wall or floor with no inside. Static
///        and kinematic bodies only (no area, so no mass). Plain data.
struct SegmentShape
{
    Math::Vec2 start{-0.5F, 0.0F}; ///< One end.
    Math::Vec2 end{0.5F, 0.0F};    ///< The other end; not the same point.
};

/// @brief A chain of segments in the body's local space: terrain and level outlines. Static bodies only.
///
/// **One-sided:** each segment is solid only from its left side, walking from one point to the next, so a body that
/// gets behind it passes through rather than snagging. For ground, list the points left to right (the top is solid);
/// for a closed `loop`, clockwise keeps bodies out, counter-clockwise keeps them inside (a cave). Bodies slide over
/// the joins between segments without catching on them, which separate segments or boxes don't do; an open chain's
/// ends carry on in a straight line as far as that goes. Plain data.
struct ChainShape
{
    std::vector<Math::Vec2> points{}; ///< At least 2 (3 for a loop), no two next to each other closer than 1 cm.
    bool loop = false;                ///< Joins the last point back to the first.
};

/// @brief One of the shapes a CompoundShape is made of.
using CompoundPartShape = std::variant<CircleShape, BoxShape, CapsuleShape, PolygonShape>;

/// @brief One part of a CompoundShape: a convex shape placed in the body's local space. Plain data.
struct CompoundPart
{
    CompoundPartShape shape{CircleShape{}}; ///< The shape.
    Math::Vec2 position{};                  ///< Where its origin sits in the body.
    float angle = 0.0F;                     ///< How it's turned in the body, radians.
};

/// @brief Several convex shapes as one body, e.g. a cart from boxes and circles. Plain data.
struct CompoundShape
{
    std::vector<CompoundPart> parts{}; ///< At least one.
};

/// @brief Any shape a body can have.
using ShapeDesc =
    std::variant<CircleShape, BoxShape, CapsuleShape, PolygonShape, SegmentShape, ChainShape, CompoundShape>;

/// @brief Everything needed to create a body (PhysicsWorld2D::createBody()). Plain data.
struct BodyDesc
{
    ShapeDesc shape{BoxShape{}};             ///< Its collision shape.
    Math::Vec2 position{};                   ///< Where its origin is.
    float angle = 0.0F;                      ///< How it's turned, radians, counter-clockwise.
    MotionType motion = MotionType::Dynamic; ///< How it moves.
    CollisionLayer layer = 0;                ///< Its collision layer; below PhysicsWorldDesc::layerCount.
    float friction = 0.6F;                   ///< 0 (ice) and up; two bodies use the root of the product of theirs.
    float restitution = 0.0F;                ///< Bounciness, 0 (none) to 1 (keeps all its speed).
    float density = 1.0F;                    ///< kg/m² (a 2D body has an area, not a volume): its mass is its area
                                             ///< times this.
    float mass = 0.0F;                       ///< kg, for a dynamic body: 0 takes it from the density, above 0 sets it
                                             ///< (and scales the rotational inertia to match), whatever its size.
    float linearDamping = 0.0F;              ///< Slows its movement down over time (1/s); ≥ 0.
    float angularDamping = 0.0F;             ///< Slows its spin down over time (1/s); ≥ 0.
    float gravityScale = 1.0F;               ///< Multiplies the world's gravity for this body (0: floats).
    bool fixedRotation = false;              ///< Never turns, whatever hits it: platformer characters.
    bool sensor = false;                     ///< Detects bodies (SensorEvent) without pushing them.
    bool oneWay = false;                     ///< A one-way platform: bodies coming from below or the sides pass
                                             ///< through it, bodies coming down onto it land (see `oneWayUp`).
    Math::Vec2 oneWayUp{0.0F, 1.0F};         ///< With `oneWay`: the side bodies land on, in the body's local space;
                                             ///< normalised.
    bool allowSleep = true;                  ///< May sleep when it comes to rest (it wakes when touched).
    bool continuous = false;                 ///< A "bullet": doesn't tunnel through other moving bodies either (fast
                                             ///< bodies never tunnel through static ones anyway).
    Math::Vec2 linearVelocity{};             ///< Starting velocity, m/s (dynamic and kinematic bodies).
    float angularVelocity = 0.0F;            ///< Starting spin, rad/s, counter-clockwise.
    std::uint64_t userData = 0;              ///< Anything the caller wants back in hits and events (an EntityId).
};

/// @brief How a PhysicsWorld2D is set up. Plain data.
struct PhysicsWorldDesc
{
    Math::Vec2 gravity{0.0F, -9.81F}; ///< m/s².
    std::uint32_t maxBodies = 65536;  ///< Bodies it can hold; createBody() fails beyond it.
    std::uint32_t subSteps = 4;       ///< Solver sub-steps per step, 1 to 16: more is stiffer stacks, slower.
    std::uint32_t layerCount = 1;     ///< Collision layers in use, 1 to c_maxCollisionLayers.
    /// Which layers each layer collides with: bit `b` of `layerMasks[a]` set means layer `a` collides with layer `b`.
    /// Collision needs both directions set (`a` with `b` and `b` with `a`). Every layer collides with every other by
    /// default.
    std::array<std::uint32_t, c_maxCollisionLayers> layerMasks = []
    {
        std::array<std::uint32_t, c_maxCollisionLayers> masks{};
        masks.fill(c_allLayers);
        return masks;
    }();
};

/// @brief Limits what a query sees. Plain data.
struct QueryFilter
{
    std::uint32_t layerMask = c_allLayers; ///< Only bodies in these layers (bit per CollisionLayer).
    BodyId ignore{};                       ///< A body to skip (e.g. the one casting); none by default.
    bool sensors = false;                  ///< Whether sensor bodies can be hit.
};

/// @brief Where a ray hit a body (PhysicsWorld2D::castRay()). Plain data.
struct RayHit
{
    BodyId body{};              ///< What it hit.
    float fraction = 0.0F;      ///< Along the ray's translation, 0 (its start) to 1 (its end).
    Math::Vec2 point{};         ///< The hit point.
    Math::Vec2 normal{};        ///< The surface's outward unit normal there.
    std::uint64_t userData = 0; ///< The body's BodyDesc::userData.
};

/// @brief Where a moving shape first touched a body (PhysicsWorld2D::castShape()). Plain data.
struct ShapeHit
{
    BodyId body{};              ///< What it touched.
    float fraction = 0.0F;      ///< How far along the translation it got, 0 to 1 (0: it started touching).
    Math::Vec2 point{};         ///< The contact point on the body.
    Math::Vec2 normal{};        ///< The body's outward unit normal there (points at the moving shape).
    std::uint64_t userData = 0; ///< The body's BodyDesc::userData.
};

/// @brief Whether a touch starts or ends.
enum class EventType : std::uint8_t
{
    Begin, ///< Started touching (or, for a sensor, entered) during the step.
    End    ///< Stopped touching (or left), or one of the bodies was destroyed.
};

/// @brief Two non-sensor bodies started or stopped touching (PhysicsWorld2D::contactEvents()). Plain data.
struct ContactEvent
{
    EventType type = EventType::Begin; ///< Begin or end.
    BodyId bodyA{};                    ///< One body (the one with the smaller id).
    BodyId bodyB{};                    ///< The other.
    Math::Vec2 point{};                ///< Begin: a contact point. End: unset.
    Math::Vec2 normal{};               ///< Begin: the contact normal, from A towards B. End: unset.
};

/// @brief A body entered or left a sensor (PhysicsWorld2D::sensorEvents()). Plain data.
struct SensorEvent
{
    EventType type = EventType::Begin; ///< Entered or left.
    BodyId sensor{};                   ///< The sensor.
    BodyId other{};                    ///< The body.
};

/// @brief Names a joint of one PhysicsWorld2D (PhysicsWorld2D::createJoint()). Opaque, like BodyId. Plain data.
struct JointId
{
    std::uint64_t value = 0; ///< 0: no joint.

    /// @brief Ids are equal when they name the same joint.
    friend bool operator==(const JointId&, const JointId&) = default;
};

/// @brief How a joint holds two bodies together (the 3D joints, in the plane).
enum class JointType : std::uint8_t
{
    Fixed,    ///< Welded: no movement between them at all.
    Hinge,    ///< Turns about the anchor (a door seen from the side, a wheel, a pendulum); limits in radians.
    Slider,   ///< Moves along one axis, no turning (a lift, a piston); limits in metres.
    Distance, ///< Keeps two points within a range of distances (a rope when slack, a rod when min = max).
};

/// @brief Everything needed to create a joint between two bodies, or a body and the world. Plain data.
///
/// Anchors and the axis are in world space as the bodies stand when it's made; from then on they move with the
/// bodies. A hinge's angle and a slider's position count from where the bodies are then (0 there).
struct JointDesc
{
    JointType type = JointType::Fixed; ///< How it holds them.
    BodyId bodyA{};                    ///< One body; must be set.
    BodyId bodyB{};                    ///< The other; unset: the world (a fixed point in the plane).
    Math::Vec2 anchor{};               ///< Where it holds (Distance: the point on body A).
    Math::Vec2 anchorB{};              ///< Distance only: the point on body B (or in the world).
    Math::Vec2 axis{1.0F, 0.0F};       ///< Slider: the direction it moves along; normalised by the joint.
    bool limited = false;              ///< Hinge and Slider: whether `minLimit`/`maxLimit` apply.
    float minLimit = 0.0F;             ///< Hinge: radians, −π..0; Slider: metres, ≤ 0; Distance: metres, ≥ 0.
    float maxLimit = 0.0F;             ///< Hinge: radians, 0..π; Slider: metres, ≥ 0; Distance: metres, ≥ minLimit.
    bool collideConnected = false;     ///< Whether the two bodies still collide with each other.
};

/// @brief Names a character of one PhysicsWorld2D (PhysicsWorld2D::createCharacter()). Plain data.
struct CharacterId
{
    std::uint64_t value = 0; ///< 0: no character.

    /// @brief Ids are equal when they name the same character.
    friend bool operator==(const CharacterId&, const CharacterId&) = default;
};

/// @brief A 2D character controller: an upright capsule moved by code, not by the simulation, that stands on
///        bodies, slides along walls, climbs steps, stops at slopes too steep to stand on and lands on one-way
///        platforms. It isn't a body: bodies don't collide with it, but it nudges dynamic ones it walks into. Plain
///        data.
struct CharacterDesc
{
    float height = 1.8F;        ///< Overall height including the round ends, metres; > 2 × radius.
    float radius = 0.3F;        ///< Metres; ≥ 0.02.
    Math::Vec2 position{};      ///< Where its feet are (the bottom of the capsule).
    float maxSlope = 0.87F;     ///< The steepest ground it stands on, radians (0.87: 50°), 0..π/2.
    float stepHeight = 0.25F;   ///< The highest step it walks up, and how far down it keeps to the ground, metres; ≥ 0.
    float mass = 1.0F;          ///< kg: how hard it nudges dynamic bodies it walks into; > 0.
    CollisionLayer layer = 0;   ///< Its collision layer; below PhysicsWorldDesc::layerCount.
    std::uint64_t userData = 0; ///< Anything the caller wants back (an entity).
};

/// @brief Where a character stands.
enum class GroundState : std::uint8_t
{
    OnGround,      ///< On ground it can stand on.
    OnSteepGround, ///< Touching ground too steep to stand on: it slides down.
    InAir,         ///< Not touching anything below it.
};
} // namespace Meow2::Physics2D
