/// @file
/// @brief The 2D physics contract tests: what every backend (`MEOW2_PHYSICS2D_BACKEND`) must do. In a build without
///        2D physics they check that creating a world says so, and skip the rest.

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Physics2D;
using Math::Vec2;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A library, a job system and a world, made fresh for each test.
class PhysicsWorld2DTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!physicsAvailable())
        {
            Result<std::unique_ptr<PhysicsWorld2D>> none = makeWorld();
            ASSERT_FALSE(none);
            EXPECT_EQ(none.error().code, ErrorCode::Unsupported);
            GTEST_SKIP() << "this build has no 2D physics (" << physicsBackendName() << ")";
        }
        Result<std::unique_ptr<PhysicsWorld2D>> world = makeWorld();
        ASSERT_TRUE(world) << world.error().message;
        m_world = std::move(*world);
    }

    void TearDown() override
    {
        m_world.reset(); // before the library
    }

    /// @brief A world with the given description, on the fixture's job system or another one.
    Result<std::unique_ptr<PhysicsWorld2D>> makeWorld(const PhysicsWorldDesc& desc = {})
    {
        return makeWorld(m_jobs, desc);
    }

    Result<std::unique_ptr<PhysicsWorld2D>> makeWorld(Jobs::JobSystem& jobs, const PhysicsWorldDesc& desc = {})
    {
        return PhysicsWorld2D::create({.library = m_library, .jobs = jobs, .log = m_log}, desc);
    }

    /// @brief A static ground whose top is at y = 0.
    static BodyId addGround(PhysicsWorld2D& world, CollisionLayer layer = 0)
    {
        const Result<BodyId> ground = world.createBody({.shape = BoxShape{Vec2{50.0F, 0.5F}},
                                                        .position = Vec2{0.0F, -0.5F},
                                                        .motion = MotionType::Static,
                                                        .layer = layer});
        EXPECT_TRUE(ground) << ground.error().message;
        return ground.value_or(BodyId{});
    }

    /// @brief Steps `seconds` at 60 Hz.
    static void run(PhysicsWorld2D& world, float seconds)
    {
        for (int i = 0; i < static_cast<int>(std::lround(seconds / c_step)); ++i)
        {
            world.step(c_step);
        }
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 4}, m_log};
    PhysicsLibrary2D m_library{m_log};
    std::unique_ptr<PhysicsWorld2D> m_world;
};
} // namespace

// T1: a box dropped on the ground falls under gravity, lands, comes to rest on it and falls asleep.
TEST_F(PhysicsWorld2DTest, BodyFallsAndRests)
{
    addGround(*m_world);
    const Result<BodyId> box =
        m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.5F}}, .position = Vec2{0.0F, 5.0F}, .userData = 42});
    ASSERT_TRUE(box) << box.error().message;
    EXPECT_EQ(m_world->bodyCount(), 2U);
    EXPECT_EQ(m_world->userData(*box), 42U);
    EXPECT_NEAR(m_world->mass(*box), 1.0F, 1e-4F) << "1 m² at 1 kg/m²";

    // Free fall for 0.5 s: g t² / 2 = 1.226 m, falling at g t.
    run(*m_world, 0.5F);
    EXPECT_NEAR(m_world->position(*box).y, 5.0F - 1.226F, 0.03F);
    EXPECT_NEAR(m_world->linearVelocity(*box).y, -4.905F, 0.05F);

    run(*m_world, 3.0F);
    EXPECT_NEAR(m_world->position(*box).y, 0.5F, 0.02F) << "resting on the ground";
    EXPECT_NEAR(m_world->angle(*box), 0.0F, 1e-3F);
    EXPECT_FALSE(m_world->isAwake(*box)) << "asleep once at rest";
    EXPECT_NEAR(m_world->gravity().y, -9.81F, 1e-6F);
}

// T2: every kind of shape works on the bodies it may be on; segments and chains hold bodies up.
TEST_F(PhysicsWorld2DTest, ShapesAndMotionTypes)
{
    // Ground as a chain, left to right so its solid side faces up.
    const Result<BodyId> chain =
        m_world->createBody({.shape = ChainShape{{{-20.0F, 0.0F}, {0.0F, 0.0F}, {5.0F, 0.0F}, {20.0F, 0.0F}}},
                             .motion = MotionType::Static});
    ASSERT_TRUE(chain) << chain.error().message;
    const Result<BodyId> ledge = m_world->createBody({.shape = SegmentShape{{-1.0F, 0.0F}, {1.0F, 0.0F}},
                                                      .position = Vec2{10.0F, 3.0F},
                                                      .motion = MotionType::Static});
    ASSERT_TRUE(ledge) << ledge.error().message;

    struct Dropped
    {
        ShapeDesc shape;
        float x;
        float restY; // where its origin rests
    };
    const std::vector<Dropped> drops = {
        {CircleShape{0.5F}, -6.0F, 0.5F},
        {BoxShape{Vec2{0.4F, 0.2F}}, -4.0F, 0.2F},
        {CapsuleShape{0.5F, 0.25F}, -2.0F, 0.75F},
        {PolygonShape{{{-0.5F, 0.0F}, {0.5F, 0.0F}, {0.0F, 0.8F}}}, 2.0F, 0.0F},
        {CompoundShape{{CompoundPart{BoxShape{Vec2{0.5F, 0.1F}}, Vec2{0.0F, 0.0F}, 0.0F},
                        CompoundPart{CircleShape{0.2F}, Vec2{0.0F, 0.3F}, 0.0F}}},
         4.0F, 0.1F},
        {BoxShape{Vec2{0.3F, 0.3F}}, 10.0F, 3.3F}, // on the ledge
    };
    std::vector<BodyId> bodies;
    for (const Dropped& drop : drops)
    {
        const Result<BodyId> body = m_world->createBody(
            {.shape = drop.shape, .position = Vec2{drop.x, drop.restY + 1.0F}, .fixedRotation = true});
        ASSERT_TRUE(body) << body.error().message;
        bodies.push_back(*body);
    }
    run(*m_world, 3.0F);
    for (std::size_t i = 0; i < drops.size(); ++i)
    {
        EXPECT_NEAR(m_world->position(bodies[i]).y, drops[i].restY, 0.03F) << "shape " << i;
        EXPECT_NEAR(m_world->position(bodies[i]).x, drops[i].x, 0.03F) << "shape " << i;
    }

    // A kinematic segment is allowed; a dynamic one isn't (no area, so no mass), nor a chain on anything but static.
    EXPECT_TRUE(m_world->createBody({.shape = SegmentShape{}, .motion = MotionType::Kinematic}));
    EXPECT_FALSE(m_world->createBody({.shape = SegmentShape{}, .motion = MotionType::Dynamic}));
    EXPECT_FALSE(
        m_world->createBody({.shape = ChainShape{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}}, .motion = MotionType::Kinematic}));
}

// T3: a chain is solid from one side only: a ball thrown up from below passes through it and lands on top.
TEST_F(PhysicsWorld2DTest, ChainsAreOneSided)
{
    ASSERT_TRUE(m_world->createBody({.shape = ChainShape{{{-10.0F, 2.0F}, {-3.0F, 2.0F}, {3.0F, 2.0F}, {10.0F, 2.0F}}},
                                     .motion = MotionType::Static}));
    addGround(*m_world);
    const Result<BodyId> ball = m_world->createBody(
        {.shape = CircleShape{0.25F}, .position = Vec2{0.0F, 0.25F}, .linearVelocity = Vec2{0.0F, 9.0F}});
    ASSERT_TRUE(ball);
    run(*m_world, 3.0F);
    EXPECT_NEAR(m_world->position(*ball).y, 2.25F, 0.02F) << "through from below, resting on top";
}

// T4: a one-way platform: a body jumps up through it, lands on it, and walks off its side through nothing; a body
//     coming from the side passes through.
TEST_F(PhysicsWorld2DTest, OneWayPlatforms)
{
    addGround(*m_world);
    const Result<BodyId> platform = m_world->createBody({.shape = BoxShape{Vec2{2.0F, 0.1F}},
                                                         .position = Vec2{0.0F, 2.0F},
                                                         .motion = MotionType::Static,
                                                         .oneWay = true});
    ASSERT_TRUE(platform) << platform.error().message;

    const Result<BodyId> jumper = m_world->createBody({.shape = BoxShape{Vec2{0.25F, 0.25F}},
                                                       .position = Vec2{0.0F, 0.25F},
                                                       .fixedRotation = true,
                                                       .linearVelocity = Vec2{0.0F, 9.0F}});
    ASSERT_TRUE(jumper);
    // From the side, at the platform's height, with no gravity: it flies straight through.
    const Result<BodyId> sideways = m_world->createBody({.shape = CircleShape{0.2F},
                                                         .position = Vec2{-4.0F, 2.0F},
                                                         .gravityScale = 0.0F,
                                                         .linearVelocity = Vec2{8.0F, 0.0F}});
    ASSERT_TRUE(sideways);

    run(*m_world, 2.0F);
    EXPECT_NEAR(m_world->position(*jumper).y, 2.1F + 0.25F, 0.02F) << "up through it, standing on it";
    EXPECT_GT(m_world->position(*sideways).x, 4.0F) << "through it from the side";

    // A platform turned upside down holds bodies from below instead.
    const Result<BodyId> ceiling = m_world->createBody({.shape = BoxShape{Vec2{2.0F, 0.1F}},
                                                        .position = Vec2{10.0F, 2.0F},
                                                        .motion = MotionType::Static,
                                                        .oneWay = true,
                                                        .oneWayUp = Vec2{0.0F, -1.0F}});
    ASSERT_TRUE(ceiling);
    const Result<BodyId> dropped = m_world->createBody({.shape = CircleShape{0.25F}, .position = Vec2{10.0F, 4.0F}});
    ASSERT_TRUE(dropped);
    run(*m_world, 2.0F);
    EXPECT_NEAR(m_world->position(*dropped).y, 0.25F, 0.02F) << "fell through the upside-down platform";
}

// T5: layers filter collisions both ways: a body on a layer the ground doesn't collide with falls through it.
TEST_F(PhysicsWorld2DTest, LayersFilterCollisions)
{
    PhysicsWorldDesc desc;
    desc.layerCount = 2;
    desc.layerMasks[0] = 0b01; // layer 0 only with itself
    desc.layerMasks[1] = 0b11;
    Result<std::unique_ptr<PhysicsWorld2D>> made = makeWorld(desc);
    ASSERT_TRUE(made) << made.error().message;
    PhysicsWorld2D& world = **made;
    addGround(world, 0);
    const Result<BodyId> ghost =
        world.createBody({.shape = CircleShape{0.5F}, .position = Vec2{0.0F, 2.0F}, .layer = 1});
    const Result<BodyId> solid = world.createBody({.shape = CircleShape{0.5F}, .position = Vec2{3.0F, 2.0F}});
    ASSERT_TRUE(ghost && solid);
    run(world, 2.0F);
    EXPECT_LT(world.position(*ghost).y, -5.0F) << "layer 1 → 0 is allowed, but 0 → 1 isn't: no collision";
    EXPECT_NEAR(world.position(*solid).y, 0.5F, 0.02F);
    EXPECT_FALSE(world.createBody({.shape = CircleShape{}, .layer = 2})) << "outside the world's layers";
}

// T6: ray casts, shape casts and overlaps find the right bodies, with filters.
TEST_F(PhysicsWorld2DTest, Queries)
{
    const BodyId ground = addGround(*m_world);
    const Result<BodyId> box = m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.5F}},
                                                    .position = Vec2{0.0F, 3.0F},
                                                    .motion = MotionType::Static,
                                                    .userData = 7});
    const Result<BodyId> sensor = m_world->createBody(
        {.shape = CircleShape{0.5F}, .position = Vec2{0.0F, 6.0F}, .motion = MotionType::Static, .sensor = true});
    ASSERT_TRUE(box && sensor);

    // Straight down from y = 10: the sensor is skipped by default, the box is first.
    const std::optional<RayHit> hit = m_world->castRay(Vec2{0.0F, 10.0F}, Vec2{0.0F, -20.0F});
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->body, *box);
    EXPECT_EQ(hit->userData, 7U);
    EXPECT_NEAR(hit->point.y, 3.5F, 1e-3F);
    EXPECT_NEAR(hit->normal.y, 1.0F, 1e-3F);
    EXPECT_NEAR(hit->fraction, 6.5F / 20.0F, 1e-4F);

    EXPECT_EQ(m_world->castRay(Vec2{0.0F, 10.0F}, Vec2{0.0F, -20.0F}, {.sensors = true})->body, *sensor);
    EXPECT_EQ(m_world->castRay(Vec2{0.0F, 10.0F}, Vec2{0.0F, -20.0F}, {.ignore = *box})->body, ground);
    EXPECT_FALSE(m_world->castRay(Vec2{0.0F, 10.0F}, Vec2{0.0F, -20.0F}, {.layerMask = 0}));
    EXPECT_FALSE(m_world->castRay(Vec2{5.0F, 10.0F}, Vec2{0.0F, 5.0F})) << "pointing away";

    // A circle swept down from x = 0.8 clips the box's corner side: it stops 0.25 above the box's top.
    const Result<std::optional<ShapeHit>> swept =
        m_world->castShape(CircleShape{0.25F}, Vec2{0.3F, 10.0F}, 0.0F, Vec2{0.0F, -20.0F});
    ASSERT_TRUE(swept);
    ASSERT_TRUE(*swept);
    EXPECT_EQ((*swept)->body, *box);
    EXPECT_NEAR((*swept)->fraction, (10.0F - 3.75F) / 20.0F, 1e-3F);

    // A box around the box and the top of the ground, turned 45°: both, sorted by id, each once.
    const Result<std::vector<BodyId>> found =
        m_world->overlap(BoxShape{Vec2{1.0F, 2.0F}}, Vec2{0.0F, 1.5F}, std::numbers::pi_v<float> / 4.0F);
    ASSERT_TRUE(found);
    std::vector<BodyId> expected{ground, *box};
    std::ranges::sort(expected, [](BodyId a, BodyId b) { return a.value < b.value; });
    EXPECT_EQ(*found, expected);
    EXPECT_TRUE(m_world->overlap(CircleShape{0.1F}, Vec2{20.0F, 20.0F}, 0.0F)->empty());

    // Only convex shapes can be queried.
    EXPECT_FALSE(m_world->overlap(SegmentShape{}, Vec2{}, 0.0F));
    EXPECT_FALSE(m_world->castShape(ChainShape{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}}, Vec2{}, 0.0F, Vec2{1, 0}));
}

// T7: contact events come once per pair of bodies, however many of their shapes touch; sensors report bodies going
//     in and out; destroying a body ends its touches.
TEST_F(PhysicsWorld2DTest, ContactAndSensorEvents)
{
    const BodyId ground = addGround(*m_world);
    // Two feet, both touching the ground at once.
    const Result<BodyId> cart =
        m_world->createBody({.shape = CompoundShape{{CompoundPart{BoxShape{Vec2{0.2F, 0.2F}}, Vec2{-1.0F, 0.0F}, 0.0F},
                                                     CompoundPart{BoxShape{Vec2{0.2F, 0.2F}}, Vec2{1.0F, 0.0F}, 0.0F}}},
                             .position = Vec2{0.0F, 1.0F},
                             .fixedRotation = true});
    const Result<BodyId> sensor = m_world->createBody({.shape = BoxShape{Vec2{1.0F, 1.0F}},
                                                       .position = Vec2{10.0F, 5.0F},
                                                       .motion = MotionType::Static,
                                                       .sensor = true});
    const Result<BodyId> ball = m_world->createBody({.shape = CircleShape{0.25F}, .position = Vec2{10.0F, 8.0F}});
    ASSERT_TRUE(cart && sensor && ball);

    std::vector<ContactEvent> contacts;
    std::vector<SensorEvent> sensed;
    for (int i = 0; i < 180; ++i)
    {
        m_world->step(c_step);
        contacts.insert(contacts.end(), m_world->contactEvents().begin(), m_world->contactEvents().end());
        sensed.insert(sensed.end(), m_world->sensorEvents().begin(), m_world->sensorEvents().end());
    }
    // The cart and the ball each land once; the ball isn't stopped by the sensor.
    ASSERT_EQ(contacts.size(), 2U);
    for (const ContactEvent& event : contacts)
    {
        EXPECT_EQ(event.type, EventType::Begin);
        EXPECT_LT(event.bodyA.value, event.bodyB.value) << "the smaller id first";
        const BodyId other = event.bodyA == ground ? event.bodyB : event.bodyA;
        EXPECT_TRUE(other == *cart || other == *ball);
        // The normal points from A to B: up when the ground is A.
        EXPECT_NEAR(event.normal.y, event.bodyA == ground ? 1.0F : -1.0F, 1e-3F);
        EXPECT_NEAR(event.point.y, 0.0F, 0.05F) << "on the ground's top";
    }
    ASSERT_EQ(sensed.size(), 2U) << "in, then out";
    EXPECT_EQ(sensed[0].type, EventType::Begin);
    EXPECT_EQ(sensed[1].type, EventType::End);
    EXPECT_EQ(sensed[0].sensor, *sensor);
    EXPECT_EQ(sensed[0].other, *ball);
    EXPECT_NEAR(m_world->position(*ball).y, 0.25F, 0.02F);

    // Asleep, the touches go on; destroyed, they end with the next step, once.
    EXPECT_FALSE(m_world->isAwake(*cart));
    ASSERT_TRUE(m_world->destroyBody(*cart));
    m_world->step(c_step);
    ASSERT_EQ(m_world->contactEvents().size(), 1U);
    EXPECT_EQ(m_world->contactEvents()[0].type, EventType::End);
    m_world->step(c_step);
    EXPECT_TRUE(m_world->contactEvents().empty()) << "and only once";
}

// T8: kinematic bodies reach their targets and push dynamic ones; forces, impulses, torque and spin act as they
//     should; a chosen mass is used whatever the size; fixed rotation stops turning.
TEST_F(PhysicsWorld2DTest, MotionControl)
{
    const Result<BodyId> pusher = m_world->createBody(
        {.shape = BoxShape{Vec2{0.5F, 0.5F}}, .position = Vec2{-3.0F, 0.5F}, .motion = MotionType::Kinematic});
    const Result<BodyId> crate =
        m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.5F}}, .position = Vec2{0.0F, 0.5F}});
    ASSERT_TRUE(pusher && crate);
    addGround(*m_world);
    for (int i = 1; i <= 120; ++i)
    {
        m_world->moveKinematic(*pusher, Vec2{-3.0F + 4.0F * static_cast<float>(i) / 120.0F, 0.5F}, 0.0F, c_step);
        m_world->step(c_step);
    }
    EXPECT_NEAR(m_world->position(*pusher).x, 1.0F, 1e-3F) << "where it was sent";
    EXPECT_GT(m_world->position(*crate).x, 1.9F) << "pushed out of the way";

    for (const float half : {0.1F, 2.0F})
    {
        const Result<BodyId> body = m_world->createBody({.shape = BoxShape{Vec2{half, half}},
                                                         .position = Vec2{half * 10.0F, 50.0F},
                                                         .mass = 10.0F,
                                                         .gravityScale = 0.0F});
        ASSERT_TRUE(body) << body.error().message;
        EXPECT_NEAR(m_world->mass(*body), 10.0F, 1e-4F);
        m_world->addImpulse(*body, Vec2{10.0F, 0.0F});
        EXPECT_NEAR(m_world->linearVelocity(*body).x, 1.0F, 1e-4F) << "half extent " << half;
    }

    const Result<BodyId> spinner =
        m_world->createBody({.shape = CircleShape{1.0F}, .position = Vec2{0.0F, 30.0F}, .gravityScale = 0.0F});
    const Result<BodyId> locked = m_world->createBody(
        {.shape = BoxShape{}, .position = Vec2{5.0F, 30.0F}, .gravityScale = 0.0F, .fixedRotation = true});
    ASSERT_TRUE(spinner && locked);
    m_world->addTorque(*spinner, 10.0F);
    m_world->addTorque(*locked, 10.0F);
    m_world->addForce(*spinner, Vec2{60.0F * m_world->mass(*spinner), 0.0F}); // 60 m/s² for one step: 1 m/s
    m_world->step(c_step);
    EXPECT_GT(m_world->angularVelocity(*spinner), 0.0F) << "counter-clockwise";
    EXPECT_NEAR(m_world->linearVelocity(*spinner).x, 1.0F, 1e-3F);
    EXPECT_EQ(m_world->angularVelocity(*locked), 0.0F);
    m_world->step(c_step);
    EXPECT_NEAR(m_world->linearVelocity(*spinner).x, 1.0F, 1e-3F) << "a force lasts one step";

    m_world->setTransform(*spinner, Vec2{1.0F, 2.0F}, 1.0F);
    EXPECT_NEAR(m_world->position(*spinner).x, 1.0F, 1e-6F);
    EXPECT_NEAR(m_world->angle(*spinner), 1.0F, 1e-3F) << "Box2D's portable sine and cosine";
    m_world->setLinearVelocity(*spinner, Vec2{0.0F, 3.0F});
    m_world->setAngularVelocity(*spinner, -2.0F);
    EXPECT_NEAR(m_world->linearVelocity(*spinner).y, 3.0F, 1e-6F);
    EXPECT_NEAR(m_world->angularVelocity(*spinner), -2.0F, 1e-6F);
    m_world->setGravity(Vec2{1.0F, 0.0F});
    EXPECT_NEAR(m_world->gravity().x, 1.0F, 1e-6F);
}

// T9: the same scene gives the same positions bit for bit, on one job thread or four.
TEST_F(PhysicsWorld2DTest, Determinism)
{
    const auto simulate = [this](Jobs::JobSystem& jobs)
    {
        Result<std::unique_ptr<PhysicsWorld2D>> made = makeWorld(jobs);
        EXPECT_TRUE(made);
        PhysicsWorld2D& world = **made;
        addGround(world);
        std::vector<BodyId> bodies;
        for (int i = 0; i < 200; ++i)
        {
            const float x = static_cast<float>(i % 10) * 0.55F;
            const float y = 1.0F + static_cast<float>(i / 10) * 0.6F;
            const Result<BodyId> body = world.createBody(
                {.shape = i % 2 == 0 ? ShapeDesc{BoxShape{Vec2{0.25F, 0.25F}}} : ShapeDesc{CircleShape{0.27F}},
                 .position = Vec2{x, y},
                 .angle = 0.1F * static_cast<float>(i % 7)});
            EXPECT_TRUE(body);
            bodies.push_back(body.value_or(BodyId{}));
        }
        run(world, 3.0F);
        std::vector<float> state;
        for (const BodyId body : bodies)
        {
            const Vec2 p = world.position(body);
            state.insert(state.end(), {p.x, p.y, world.angle(body)});
        }
        return state;
    };
    Jobs::JobSystem oneThread{{.threadCount = 1}, m_log};
    const std::vector<float> first = simulate(m_jobs);
    const std::vector<float> second = simulate(m_jobs);
    const std::vector<float> single = simulate(oneThread);
    ASSERT_EQ(first.size(), second.size());
    ASSERT_EQ(first.size(), single.size());
    EXPECT_EQ(std::memcmp(first.data(), second.data(), first.size() * sizeof(float)), 0) << "bit-identical";
    EXPECT_EQ(std::memcmp(first.data(), single.data(), first.size() * sizeof(float)), 0) << "whatever the threads";
}

// T10: bad input is refused with a message, not an assert or a crash; destroyed ids are refused.
TEST_F(PhysicsWorld2DTest, BadInput)
{
    const auto refused = [this](const BodyDesc& desc)
    {
        const Result<BodyId> body = m_world->createBody(desc);
        return !body && body.error().code == ErrorCode::InvalidArgument;
    };
    EXPECT_TRUE(refused({.shape = CircleShape{0.0F}}));
    EXPECT_TRUE(refused({.shape = BoxShape{Vec2{1.0F, -1.0F}}}));
    EXPECT_TRUE(refused({.shape = CapsuleShape{0.5F, 0.0F}}));
    EXPECT_TRUE(refused({.shape = PolygonShape{{{0, 0}, {1, 0}}}})) << "2 points";
    EXPECT_TRUE(refused({.shape = PolygonShape{{{0, 0}, {1, 1}, {2, 2}}}})) << "on a line";
    EXPECT_TRUE(refused({.shape = PolygonShape{std::vector<Vec2>(9, Vec2{})}})) << "9 points";
    EXPECT_TRUE(refused({.shape = ChainShape{{{0, 0}}}, .motion = MotionType::Static})) << "1 point";
    EXPECT_TRUE(refused({.shape = ChainShape{{{0, 0}, {1, 0}}, true}, .motion = MotionType::Static}))
        << "a 2-point loop";
    EXPECT_TRUE(refused({.shape = ChainShape{{{0, 0}, {1, 0}, {1, 0}, {2, 0}}}, .motion = MotionType::Static}))
        << "repeated point";
    EXPECT_TRUE(refused({.shape = SegmentShape{{1, 1}, {1, 1}}, .motion = MotionType::Static}));
    EXPECT_TRUE(refused({.shape = CompoundShape{}}));
    EXPECT_TRUE(refused({.shape = CircleShape{}, .density = 0.0F}));
    EXPECT_TRUE(refused({.shape = CircleShape{}, .restitution = 2.0F}));
    EXPECT_TRUE(refused({.shape = CircleShape{}, .mass = -1.0F}));
    EXPECT_TRUE(refused({.shape = CircleShape{}, .position = Vec2{std::nanf(""), 0.0F}}));
    EXPECT_TRUE(refused({.shape = BoxShape{}, .motion = MotionType::Static, .oneWay = true, .oneWayUp = Vec2{}}));
    EXPECT_EQ(m_world->bodyCount(), 0U) << "nothing half-made was left behind";

    EXPECT_FALSE(makeWorld(PhysicsWorldDesc{.layerCount = 0}));
    EXPECT_FALSE(makeWorld(PhysicsWorldDesc{.subSteps = 0}));
    EXPECT_FALSE(makeWorld(PhysicsWorldDesc{.maxBodies = 0}));

    const Result<BodyId> body = m_world->createBody({.shape = CircleShape{}});
    ASSERT_TRUE(body);
    EXPECT_TRUE(m_world->contains(*body));
    ASSERT_TRUE(m_world->destroyBody(*body));
    EXPECT_FALSE(m_world->contains(*body));
    const Result<void> again = m_world->destroyBody(*body);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code, ErrorCode::NotFound);
    EXPECT_FALSE(m_world->contains(BodyId{}));
    EXPECT_FALSE(m_world->contains(BodyId{12345})) << "an id no world made";
    // A new body may reuse the slot, but not the id.
    const Result<BodyId> next = m_world->createBody({.shape = CircleShape{}});
    ASSERT_TRUE(next);
    EXPECT_NE(*next, *body);
    EXPECT_FALSE(m_world->contains(*body));

    Result<std::unique_ptr<PhysicsWorld2D>> small = makeWorld(PhysicsWorldDesc{.maxBodies = 1});
    ASSERT_TRUE(small);
    ASSERT_TRUE((*small)->createBody({.shape = CircleShape{}}));
    const Result<BodyId> full = (*small)->createBody({.shape = CircleShape{}});
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code, ErrorCode::OutOfMemory);
}

// T11: the library's memory is counted under MemTag::Physics and given back when the world and library go.
TEST(PhysicsMemory2DTest, MemoryTagged)
{
    if (!physicsAvailable() || !Memory::c_memoryTrackingAvailable)
    {
        GTEST_SKIP() << "needs 2D physics and memory tracking (Debug, RelWithDebInfo)";
    }
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logSystem.createLogger("Engine");
    Jobs::JobSystem jobs{{.threadCount = 2}, log};
    const std::uint64_t before = Memory::globalTracker().stats(Memory::MemTag::Physics).currentBytes;
    {
        PhysicsLibrary2D library{log};
        Result<std::unique_ptr<PhysicsWorld2D>> world =
            PhysicsWorld2D::create({.library = library, .jobs = jobs, .log = log}, {});
        ASSERT_TRUE(world);
        ASSERT_TRUE((*world)->createBody({.shape = BoxShape{}}));
        (*world)->step(c_step);
        EXPECT_GT(Memory::globalTracker().stats(Memory::MemTag::Physics).currentBytes, before + 16U * 1024U)
            << "the world and its bodies";
    }
    EXPECT_EQ(Memory::globalTracker().stats(Memory::MemTag::Physics).currentBytes, before) << "all of it given back";
}
