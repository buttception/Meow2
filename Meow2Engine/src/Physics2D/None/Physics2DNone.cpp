/// @file
/// @brief The `None` 2D physics backend (`MEOW2_PHYSICS2D_BACKEND=None`): the engine without a 2D physics library.
///
/// PhysicsLibrary2D does nothing and PhysicsWorld2D::create() reports ErrorCode::Unsupported, so no PhysicsWorld2D
/// ever exists in this build; its other member functions are only defined so the program links, and assert if
/// reached.

#include <Meow2/Core/Assert.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>

namespace Meow2::Physics2D
{
std::string_view physicsBackendName() noexcept
{
    return "None";
}

bool physicsAvailable() noexcept
{
    return false;
}

/// @brief Nothing to own without a library.
struct PhysicsLibrary2D::Impl
{
};

PhysicsLibrary2D::PhysicsLibrary2D(Log::Logger& /*log*/) {}

PhysicsLibrary2D::~PhysicsLibrary2D() = default;

/// @brief Never made: create() fails.
struct PhysicsWorld2D::Impl
{
};

Result<std::unique_ptr<PhysicsWorld2D>> PhysicsWorld2D::create(const PhysicsWorldDeps& /*deps*/,
                                                               const PhysicsWorldDesc& /*desc*/)
{
    return fail(ErrorCode::Unsupported, "this build has no 2D physics (MEOW2_PHYSICS2D_BACKEND=None)");
}

PhysicsWorld2D::PhysicsWorld2D(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

PhysicsWorld2D::~PhysicsWorld2D() = default;

namespace
{
/// @brief Every member below is unreachable: no world can be created.
void unreachable()
{
    MEOW2_ASSERT(false, "no PhysicsWorld2D exists in a build without 2D physics");
}
} // namespace

Result<BodyId> PhysicsWorld2D::createBody(const BodyDesc& /*desc*/)
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

Result<void> PhysicsWorld2D::destroyBody(BodyId /*body*/)
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

bool PhysicsWorld2D::contains(BodyId /*body*/) const
{
    return false;
}

std::uint32_t PhysicsWorld2D::bodyCount() const
{
    return 0;
}

void PhysicsWorld2D::step(float /*seconds*/)
{
    unreachable();
}

Math::Vec2 PhysicsWorld2D::position(BodyId /*body*/) const
{
    unreachable();
    return {};
}

float PhysicsWorld2D::angle(BodyId /*body*/) const
{
    unreachable();
    return 0.0F;
}

void PhysicsWorld2D::setTransform(BodyId /*body*/, Math::Vec2 /*position*/, float /*angle*/)
{
    unreachable();
}

void PhysicsWorld2D::moveKinematic(BodyId /*body*/, Math::Vec2 /*position*/, float /*angle*/, float /*seconds*/)
{
    unreachable();
}

Math::Vec2 PhysicsWorld2D::linearVelocity(BodyId /*body*/) const
{
    unreachable();
    return {};
}

void PhysicsWorld2D::setLinearVelocity(BodyId /*body*/, Math::Vec2 /*velocity*/)
{
    unreachable();
}

float PhysicsWorld2D::angularVelocity(BodyId /*body*/) const
{
    unreachable();
    return 0.0F;
}

void PhysicsWorld2D::setAngularVelocity(BodyId /*body*/, float /*velocity*/)
{
    unreachable();
}

void PhysicsWorld2D::addForce(BodyId /*body*/, Math::Vec2 /*force*/)
{
    unreachable();
}

void PhysicsWorld2D::addTorque(BodyId /*body*/, float /*torque*/)
{
    unreachable();
}

void PhysicsWorld2D::addImpulse(BodyId /*body*/, Math::Vec2 /*impulse*/)
{
    unreachable();
}

void PhysicsWorld2D::addAngularImpulse(BodyId /*body*/, float /*impulse*/)
{
    unreachable();
}

float PhysicsWorld2D::mass(BodyId /*body*/) const
{
    unreachable();
    return 0.0F;
}

bool PhysicsWorld2D::isAwake(BodyId /*body*/) const
{
    unreachable();
    return false;
}

Math::Vec2 PhysicsWorld2D::gravity() const
{
    unreachable();
    return {};
}

void PhysicsWorld2D::setGravity(Math::Vec2 /*gravity*/)
{
    unreachable();
}

std::optional<RayHit> PhysicsWorld2D::castRay(Math::Vec2 /*origin*/, Math::Vec2 /*translation*/,
                                              const QueryFilter& /*filter*/) const
{
    unreachable();
    return std::nullopt;
}

Result<std::optional<ShapeHit>> PhysicsWorld2D::castShape(const ShapeDesc& /*shape*/, Math::Vec2 /*position*/,
                                                          float /*angle*/, Math::Vec2 /*translation*/,
                                                          const QueryFilter& /*filter*/) const
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

Result<std::vector<BodyId>> PhysicsWorld2D::overlap(const ShapeDesc& /*shape*/, Math::Vec2 /*position*/,
                                                    float /*angle*/, const QueryFilter& /*filter*/) const
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

std::span<const ContactEvent> PhysicsWorld2D::contactEvents() const
{
    return {};
}

std::span<const SensorEvent> PhysicsWorld2D::sensorEvents() const
{
    return {};
}

std::uint64_t PhysicsWorld2D::userData(BodyId /*body*/) const
{
    unreachable();
    return 0;
}

Result<JointId> PhysicsWorld2D::createJoint(const JointDesc& /*desc*/)
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

void PhysicsWorld2D::destroyJoint(JointId /*joint*/)
{
    // nothing to destroy: ignored, like an unknown id
}

bool PhysicsWorld2D::contains(JointId /*joint*/) const
{
    return false;
}

Result<CharacterId> PhysicsWorld2D::createCharacter(const CharacterDesc& /*desc*/)
{
    unreachable();
    return fail(ErrorCode::Unsupported);
}

void PhysicsWorld2D::destroyCharacter(CharacterId /*character*/)
{
    // nothing to destroy: ignored, like an unknown id
}

bool PhysicsWorld2D::contains(CharacterId /*character*/) const
{
    return false;
}

void PhysicsWorld2D::moveCharacter(CharacterId /*character*/, Math::Vec2 /*velocity*/, float /*seconds*/)
{
    unreachable();
}

Math::Vec2 PhysicsWorld2D::characterPosition(CharacterId /*character*/) const
{
    unreachable();
    return {};
}

void PhysicsWorld2D::setCharacterPosition(CharacterId /*character*/, Math::Vec2 /*position*/)
{
    unreachable();
}

Math::Vec2 PhysicsWorld2D::characterVelocity(CharacterId /*character*/) const
{
    unreachable();
    return {};
}

GroundState PhysicsWorld2D::characterGround(CharacterId /*character*/) const
{
    unreachable();
    return GroundState::InAir;
}

Math::Vec2 PhysicsWorld2D::characterGroundVelocity(CharacterId /*character*/) const
{
    unreachable();
    return {};
}
} // namespace Meow2::Physics2D
