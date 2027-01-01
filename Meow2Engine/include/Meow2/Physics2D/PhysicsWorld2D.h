#pragma once

/// @file
/// @brief PhysicsWorld2D: 2D rigid bodies, stepped at a fixed rate, with queries and contact events.

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsTypes2D.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Meow2::Physics2D
{
/// @brief What a PhysicsWorld2D uses. Plain data (references); everything must outlive the world.
struct PhysicsWorldDeps
{
    PhysicsLibrary2D& library; ///< The library's process-wide state.
    Jobs::JobSystem& jobs;     ///< Runs the step's work on all cores.
    Log::Logger& log;          ///< Receives warnings.
};

/// @brief A world of 2D rigid bodies (techstack.md §14): create bodies, step it at a fixed rate, ask it where things
///        are, cast rays and shapes into it, and read what touched what. The 2D twin of Physics::PhysicsWorld, with
///        the same rules.
///
/// @code
/// auto world = Physics2D::PhysicsWorld2D::create({.library = physics2D, .jobs = jobs, .log = log}, {});
/// const Physics2D::BodyId ground = *(*world)->createBody({.shape = Physics2D::ChainShape{{{-20, 0}, {-5, 0},
///                                                           {5, 1}, {20, 1}}}, .motion = MotionType::Static});
/// const Physics2D::BodyId crate = *(*world)->createBody({.shape = Physics2D::BoxShape{}, .position = {0, 5}});
/// (*world)->step(1.0F / 60.0F);                  // in fixedUpdate
/// const Math::Vec2 where = (*world)->position(crate);
/// @endcode
///
/// - **The library** is chosen at build time (`MEOW2_PHYSICS2D_BACKEND`: Box2D, or None for a build without 2D
///   physics), behind this one class (pimpl, no virtuals; techstack.md §3). Every backend passes the same contract
///   tests (`Physics2D.PhysicsWorld2DTest.*`).
/// - **Bodies** are named by BodyId. A destroyed body's id is refused afterwards (contains() is false).
/// - **Stepping:** step() advances the simulation by a fixed time, using the JobSystem's threads; call it from
///   fixedUpdate (techstack.md §23). Forces added with addForce() act during the next step only.
/// - **One-way platforms** (BodyDesc::oneWay): a body lands on one only while the contact pushes it out of the
///   platform's up side, so it jumps up through from below and walks through from the sides.
/// - **Events:** contactEvents() and sensorEvents() list what started or stopped touching during the last step,
///   one Begin and one End per pair of bodies (however many parts of them touch), sorted by body ids, so the order
///   is the same on every run. Bodies that fall asleep keep touching. Destroying a body ends its touches at once
///   (its End events come with the next step).
/// - **Queries** (castRay(), castShape(), overlap()) see the bodies as of the last step or change.
/// - **Joints** (createJoint()) hold bodies together, or a body to the world; they go with either body.
/// - **Characters** (createCharacter()) are capsules moved by code with moveCharacter(), not bodies: bodies don't
///   collide with them, queries don't see them, and they don't see sensors.
/// - **Determinism:** the same bodies, created in the same order, stepped with the same times give the same results,
///   whatever the number of threads, on every platform (Box2D is cross-platform deterministic).
/// @par Thread safety
/// Not thread-safe: one thread at a time (the main thread, in fixedUpdate). step() itself runs jobs on the
/// JobSystem and returns when they're done.
/// @par Lifetime
/// Everything in PhysicsWorldDeps must outlive it.
class PhysicsWorld2D
{
public:
    /// @brief Creates a world.
    /// @param deps What it uses.
    /// @param desc How it's set up.
    /// @return The world, or ErrorCode::Unsupported in a build without 2D physics, ErrorCode::InvalidArgument for a
    ///         bad desc (no layers or too many, sub-steps out of range, no room for bodies, gravity not finite).
    [[nodiscard]] static Result<std::unique_ptr<PhysicsWorld2D>> create(const PhysicsWorldDeps& deps,
                                                                        const PhysicsWorldDesc& desc);

    /// @brief Destroys every body and the world.
    ~PhysicsWorld2D();

    PhysicsWorld2D(const PhysicsWorld2D&) = delete;            ///< Not copyable: owns the simulation.
    PhysicsWorld2D& operator=(const PhysicsWorld2D&) = delete; ///< Not copyable.

    /// @brief Creates a body and adds it to the world.
    /// @param desc The body.
    /// @return Its id; ErrorCode::InvalidArgument for a bad shape (a size not above 0, a polygon of fewer than 3 or
    ///         more than c_maxPolygonPoints points or all on a line, a segment of zero length, a chain of fewer than 2
    ///         points (3 for a loop) or with neighbours closer than 1 cm, a segment or chain on a body that moves when
    ///         it can't, an empty compound), a layer outside the world's, a negative density or damping, or a zero
    ///         one-way direction; ErrorCode::OutOfMemory when the world holds PhysicsWorldDesc::maxBodies.
    [[nodiscard]] Result<BodyId> createBody(const BodyDesc& desc);

    /// @brief Removes a body and destroys it. Its touches end (End events in the next step), and what touched it or was
    ///        joined to it wakes up.
    /// @param body The body.
    /// @return Nothing, or ErrorCode::NotFound if it isn't in this world (never was, or already destroyed).
    Result<void> destroyBody(BodyId body);

    /// @brief Whether a body is in this world.
    /// @param body The id.
    /// @return False for a destroyed body or an empty id.
    [[nodiscard]] bool contains(BodyId body) const;

    /// @brief How many bodies it holds.
    /// @return The count.
    [[nodiscard]] std::uint32_t bodyCount() const;

    /// @brief Advances the simulation.
    /// @param seconds The time step, > 0; normally the fixed step (1/60 s).
    void step(float seconds);

    /// @brief Where a body's origin is.
    /// @param body The body.
    /// @return Its position.
    /// @pre contains(body) (asserted).
    [[nodiscard]] Math::Vec2 position(BodyId body) const;

    /// @brief How a body is turned.
    /// @param body The body.
    /// @return Radians, counter-clockwise, in −π..π.
    /// @pre contains(body) (asserted).
    [[nodiscard]] float angle(BodyId body) const;

    /// @brief Moves a body there at once (a teleport, not a movement: it passes through what's between). Wakes it.
    /// @param body     The body.
    /// @param position Its new position.
    /// @param angle    Its new angle, radians.
    /// @pre contains(body) (asserted).
    void setTransform(BodyId body, Math::Vec2 position, float angle);

    /// @brief Moves a kinematic body to a target over the next step, giving it the velocity that gets it there, so
    ///        it pushes what's in the way.
    /// @param body     A kinematic body.
    /// @param position Where it should be after `seconds`.
    /// @param angle    How it should be turned then, radians.
    /// @param seconds  The next step's length, > 0.
    /// @pre contains(body), and it's kinematic (asserted).
    void moveKinematic(BodyId body, Math::Vec2 position, float angle, float seconds);

    /// @brief A body's velocity.
    /// @param body The body.
    /// @return m/s.
    /// @pre contains(body) (asserted).
    [[nodiscard]] Math::Vec2 linearVelocity(BodyId body) const;

    /// @brief Sets a dynamic or kinematic body's velocity, and wakes it.
    /// @param body     The body.
    /// @param velocity m/s.
    /// @pre contains(body) (asserted).
    void setLinearVelocity(BodyId body, Math::Vec2 velocity);

    /// @brief A body's spin.
    /// @param body The body.
    /// @return rad/s, counter-clockwise.
    /// @pre contains(body) (asserted).
    [[nodiscard]] float angularVelocity(BodyId body) const;

    /// @brief Sets a dynamic or kinematic body's spin, and wakes it.
    /// @param body     The body.
    /// @param velocity rad/s, counter-clockwise.
    /// @pre contains(body) (asserted).
    void setAngularVelocity(BodyId body, float velocity);

    /// @brief Pushes a dynamic body during the next step (at its centre of mass), and wakes it.
    /// @param body  The body.
    /// @param force Newtons.
    /// @pre contains(body) (asserted).
    void addForce(BodyId body, Math::Vec2 force);

    /// @brief Turns a dynamic body during the next step, and wakes it.
    /// @param body   The body.
    /// @param torque N·m, counter-clockwise.
    /// @pre contains(body) (asserted).
    void addTorque(BodyId body, float torque);

    /// @brief Changes a dynamic body's velocity at once, as a hit would (at its centre of mass), and wakes it: a
    ///        jump.
    /// @param body    The body.
    /// @param impulse kg·m/s.
    /// @pre contains(body) (asserted).
    void addImpulse(BodyId body, Math::Vec2 impulse);

    /// @brief Changes a dynamic body's spin at once, as a hit off its centre would, and wakes it.
    /// @param body    The body.
    /// @param impulse kg·m²/s, counter-clockwise.
    /// @pre contains(body) (asserted).
    void addAngularImpulse(BodyId body, float impulse);

    /// @brief A dynamic body's mass.
    /// @param body The body.
    /// @return kg; 0 for static and kinematic bodies.
    /// @pre contains(body) (asserted).
    [[nodiscard]] float mass(BodyId body) const;

    /// @brief Whether a body is being simulated (not asleep). Static bodies never are.
    /// @param body The body.
    /// @return True while awake.
    /// @pre contains(body) (asserted).
    [[nodiscard]] bool isAwake(BodyId body) const;

    /// @brief The world's gravity.
    /// @return m/s².
    [[nodiscard]] Math::Vec2 gravity() const;

    /// @brief Changes the world's gravity. Sleeping bodies stay asleep until something wakes them.
    /// @param gravity m/s².
    void setGravity(Math::Vec2 gravity);

    /// @brief The first body a ray hits.
    /// @param origin      Where the ray starts.
    /// @param translation Its direction times its length: it ends at `origin + translation`.
    /// @param filter      What it can hit.
    /// @return The nearest hit, or nothing. A ray starting inside a shape doesn't hit that shape.
    [[nodiscard]] std::optional<RayHit> castRay(Math::Vec2 origin, Math::Vec2 translation,
                                                const QueryFilter& filter = {}) const;

    /// @brief The first body a convex shape touches when swept along a straight line, e.g. a character's capsule.
    /// @param shape       A circle, box, capsule or polygon.
    /// @param position    Where its origin starts.
    /// @param angle       How it's turned, radians (it doesn't turn while it moves).
    /// @param translation The sweep.
    /// @param filter      What it can hit.
    /// @return The first hit, or nothing; ErrorCode::InvalidArgument for a bad or non-convex shape.
    [[nodiscard]] Result<std::optional<ShapeHit>> castShape(const ShapeDesc& shape, Math::Vec2 position, float angle,
                                                            Math::Vec2 translation,
                                                            const QueryFilter& filter = {}) const;

    /// @brief Every body a shape overlaps where it stands.
    /// @param shape    A circle, box, capsule or polygon.
    /// @param position Where its origin is.
    /// @param angle    How it's turned, radians.
    /// @param filter   What it can find.
    /// @return The bodies, each once, sorted by id; ErrorCode::InvalidArgument for a bad or non-convex shape.
    [[nodiscard]] Result<std::vector<BodyId>> overlap(const ShapeDesc& shape, Math::Vec2 position, float angle,
                                                      const QueryFilter& filter = {}) const;

    /// @brief What started or stopped touching during the last step (non-sensor bodies).
    /// @return The events, valid until the next step().
    [[nodiscard]] std::span<const ContactEvent> contactEvents() const;

    /// @brief What entered or left a sensor during the last step.
    /// @return The events, valid until the next step().
    [[nodiscard]] std::span<const SensorEvent> sensorEvents() const;

    /// @brief The BodyDesc::userData a body was created with.
    /// @param body The body.
    /// @return Its user data.
    /// @pre contains(body) (asserted).
    [[nodiscard]] std::uint64_t userData(BodyId body) const;

    /// @brief Joins two bodies, or a body and the world (JointDesc::bodyB unset). The bodies keep the joint's
    ///        relation from then on; destroying either body destroys its joints.
    /// @param desc The joint.
    /// @return Its id, or ErrorCode::InvalidArgument for a body that doesn't exist, the same body twice, two bodies
    ///         neither of which is dynamic, a zero slider axis, values that aren't finite or limits out of range.
    [[nodiscard]] Result<JointId> createJoint(const JointDesc& desc);

    /// @brief Removes a joint; the bodies move freely again.
    /// @param joint The joint; an id that isn't (or is no longer) a joint is ignored.
    void destroyJoint(JointId joint);

    /// @brief Whether a joint exists (it's destroyed with either of its bodies).
    /// @param joint The joint.
    /// @return True if it does.
    [[nodiscard]] bool contains(JointId joint) const;

    /// @brief Makes a character controller (CharacterDesc).
    /// @param desc The character.
    /// @return Its id, or ErrorCode::InvalidArgument for bad sizes, slope, step, mass or layer.
    [[nodiscard]] Result<CharacterId> createCharacter(const CharacterDesc& desc);

    /// @brief Removes a character.
    /// @param character The character; an id that isn't (or is no longer) one is ignored.
    void destroyCharacter(CharacterId character);

    /// @brief Whether a character exists.
    /// @param character The character.
    /// @return True if it does.
    [[nodiscard]] bool contains(CharacterId character) const;

    /// @brief Moves a character for one step at a velocity, colliding with bodies: it slides along walls, climbs
    ///        steps up to its step height, keeps to the ground going down slopes and steps, lands on one-way
    ///        platforms (and passes up through them), and nudges dynamic bodies. Gravity is the caller's: include
    ///        it in `velocity` (characters aren't simulated). Call it between steps, not during one.
    /// @param character The character.
    /// @param velocity  m/s, gravity included.
    /// @param seconds   The step, > 0.
    /// @pre The character exists (asserted).
    void moveCharacter(CharacterId character, Math::Vec2 velocity, float seconds);

    /// @brief Where a character's feet are.
    /// @param character The character.
    /// @return Its position.
    /// @pre The character exists (asserted).
    [[nodiscard]] Math::Vec2 characterPosition(CharacterId character) const;

    /// @brief Puts a character somewhere at once (a teleport). Its ground state stays until the next move.
    /// @param character The character.
    /// @param position  Where its feet go.
    /// @pre The character exists (asserted).
    void setCharacterPosition(CharacterId character, Math::Vec2 position);

    /// @brief The velocity a character moved at in its last moveCharacter() (after collisions).
    /// @param character The character.
    /// @return m/s.
    /// @pre The character exists (asserted).
    [[nodiscard]] Math::Vec2 characterVelocity(CharacterId character) const;

    /// @brief What a character stands on, after its last moveCharacter().
    /// @param character The character.
    /// @return Its ground state.
    /// @pre The character exists (asserted).
    [[nodiscard]] GroundState characterGround(CharacterId character) const;

    /// @brief The velocity of what a character stands on (a moving platform), for the caller to add when walking.
    /// @param character The character.
    /// @return m/s; zero in the air or on something still.
    /// @pre The character exists (asserted).
    [[nodiscard]] Math::Vec2 characterGroundVelocity(CharacterId character) const;

    /// @brief The backend's state.
    struct Impl;

    /// @brief Use create(); Impl is the backend's, so nothing else can make one.
    /// @param impl The backend's state.
    explicit PhysicsWorld2D(std::unique_ptr<Impl> impl);

private:
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Physics2D
