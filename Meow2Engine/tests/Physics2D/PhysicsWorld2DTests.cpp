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

// T1 (#270): a fixed joint pins a box to the world, and welds a second box to the first, so neither falls.
TEST_F(PhysicsWorld2DTest, FixedJointHoldsBodiesTogether)
{
    const Result<BodyId> a = m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.5F}}, .position = Vec2{0.0F, 5.0F}});
    const Result<BodyId> b = m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.5F}}, .position = Vec2{1.2F, 5.0F}});
    ASSERT_TRUE(a && b);
    const Result<JointId> pin =
        m_world->createJoint({.type = JointType::Fixed, .bodyA = *a, .anchor = Vec2{0.0F, 5.0F}});
    ASSERT_TRUE(pin) << pin.error().message;
    const Result<JointId> weld =
        m_world->createJoint({.type = JointType::Fixed, .bodyA = *a, .bodyB = *b, .anchor = Vec2{0.6F, 5.0F}});
    ASSERT_TRUE(weld) << weld.error().message;
    EXPECT_TRUE(m_world->contains(*pin));
    EXPECT_TRUE(m_world->contains(*weld));

    run(*m_world, 2.0F);
    EXPECT_NEAR(m_world->position(*a).x, 0.0F, 0.05F);
    EXPECT_NEAR(m_world->position(*a).y, 5.0F, 0.05F);
    EXPECT_NEAR(m_world->position(*b).x, 1.2F, 0.1F);
    EXPECT_NEAR(m_world->position(*b).y, 5.0F, 0.1F) << "held up by the weld, not falling";
    EXPECT_NEAR(m_world->angle(*b), m_world->angle(*a), 0.02F) << "welded: they turn together";
}

// T2 (#270): a pendulum on a hinge keeps its distance to the pivot while it swings; with limits it stays inside them.
TEST_F(PhysicsWorld2DTest, HingeJointSwingsWithinLimits)
{
    const Vec2 pivot{0.0F, 5.0F};
    const Result<BodyId> bob = m_world->createBody({.shape = CircleShape{0.2F}, .position = Vec2{2.0F, 5.0F}});
    ASSERT_TRUE(bob);
    ASSERT_TRUE(m_world->createJoint({.type = JointType::Hinge, .bodyA = *bob, .anchor = pivot}));
    float lowest = 5.0F;
    for (int i = 0; i < 120; ++i)
    {
        m_world->step(c_step);
        const Vec2 at = m_world->position(*bob);
        EXPECT_NEAR(std::hypot(at.x - pivot.x, at.y - pivot.y), 2.0F, 0.03F) << "step " << i;
        lowest = std::min(lowest, at.y);
    }
    EXPECT_LT(lowest, 3.2F) << "it swung down under the pivot";

    // Limited to ±30°: a body starting level falls clockwise (negative angles) and stops at -30°.
    constexpr float c_limit = std::numbers::pi_v<float> / 6.0F;
    const Result<BodyId> door =
        m_world->createBody({.shape = BoxShape{Vec2{1.0F, 0.1F}}, .position = Vec2{11.0F, 5.0F}});
    ASSERT_TRUE(door);
    ASSERT_TRUE(m_world->createJoint({.type = JointType::Hinge,
                                      .bodyA = *door,
                                      .anchor = Vec2{10.0F, 5.0F},
                                      .limited = true,
                                      .minLimit = -c_limit,
                                      .maxLimit = c_limit}));
    float least = 0.0F;
    for (int i = 0; i < 120; ++i)
    {
        m_world->step(c_step);
        least = std::min(least, m_world->angle(*door));
    }
    EXPECT_GT(least, -c_limit - 0.05F) << "the limit holds";
    EXPECT_LT(least, -c_limit + 0.05F) << "and it reached it";
}

// T3 (#270): a slider lets a body move only along its axis, up to its limits.
TEST_F(PhysicsWorld2DTest, SliderJointMovesAlongItsAxis)
{
    const Result<BodyId> car =
        m_world->createBody({.shape = BoxShape{Vec2{0.5F, 0.25F}}, .position = Vec2{0.0F, 5.0F}});
    ASSERT_TRUE(car);
    ASSERT_TRUE(m_world->createJoint({.type = JointType::Slider,
                                      .bodyA = *car,
                                      .anchor = Vec2{0.0F, 5.0F},
                                      .axis = Vec2{2.0F, 0.0F}, // normalised by the joint
                                      .limited = true,
                                      .minLimit = -1.0F,
                                      .maxLimit = 2.0F}));
    run(*m_world, 0.5F);
    EXPECT_NEAR(m_world->position(*car).y, 5.0F, 0.01F) << "gravity can't pull it off the axis";
    m_world->setLinearVelocity(*car, Vec2{5.0F, 3.0F});
    run(*m_world, 1.0F);
    EXPECT_NEAR(m_world->position(*car).x, 2.0F, 0.03F) << "stopped at the upper limit";
    EXPECT_NEAR(m_world->position(*car).y, 5.0F, 0.01F);
    EXPECT_NEAR(m_world->angle(*car), 0.0F, 0.01F) << "no turning";
}

// T4 (#270): a rope (0 to 2 m) lets a body fall freely until it's taut, then holds it 2 m from the anchor; a rod keeps
// its length.
TEST_F(PhysicsWorld2DTest, DistanceJointKeepsItsRange)
{
    const Vec2 hook{0.0F, 6.0F};
    const Result<BodyId> load = m_world->createBody({.shape = CircleShape{0.2F}, .position = Vec2{0.0F, 5.5F}});
    ASSERT_TRUE(load);
    ASSERT_TRUE(m_world->createJoint({.type = JointType::Distance,
                                      .bodyA = *load,
                                      .anchor = Vec2{0.0F, 5.5F},
                                      .anchorB = hook,
                                      .minLimit = 0.0F,
                                      .maxLimit = 2.0F}));
    run(*m_world, 0.1F);
    EXPECT_NEAR(m_world->linearVelocity(*load).y, -0.981F, 0.05F) << "slack: falling freely";
    run(*m_world, 3.0F);
    const Vec2 at = m_world->position(*load);
    EXPECT_NEAR(std::hypot(at.x - hook.x, at.y - hook.y), 2.0F, 0.03F) << "hanging on the taut rope";

    const Result<BodyId> rodEnd = m_world->createBody({.shape = CircleShape{0.2F}, .position = Vec2{11.0F, 6.0F}});
    ASSERT_TRUE(rodEnd);
    ASSERT_TRUE(m_world->createJoint({.type = JointType::Distance,
                                      .bodyA = *rodEnd,
                                      .anchor = Vec2{11.0F, 6.0F},
                                      .anchorB = Vec2{10.0F, 6.0F},
                                      .minLimit = 1.0F,
                                      .maxLimit = 1.0F}));
    for (int i = 0; i < 90; ++i)
    {
        m_world->step(c_step);
        const Vec2 end = m_world->position(*rodEnd);
        EXPECT_NEAR(std::hypot(end.x - 10.0F, end.y - 6.0F), 1.0F, 0.02F) << "step " << i;
    }
}

// T5 (#270): joints refuse bad input, and go with their bodies.
TEST_F(PhysicsWorld2DTest, JointsRefuseBadInputAndGoWithTheirBodies)
{
    const BodyId ground = addGround(*m_world);
    const Result<BodyId> wall =
        m_world->createBody({.shape = BoxShape{}, .position = Vec2{5.0F, 1.0F}, .motion = MotionType::Static});
    const Result<BodyId> box = m_world->createBody({.shape = BoxShape{}, .position = Vec2{0.0F, 3.0F}});
    const Result<BodyId> gone = m_world->createBody({.shape = BoxShape{}, .position = Vec2{3.0F, 3.0F}});
    ASSERT_TRUE(wall && box && gone);
    ASSERT_TRUE(m_world->destroyBody(*gone));

    const auto refused = [this](const JointDesc& desc)
    {
        const Result<JointId> joint = m_world->createJoint(desc);
        return !joint && joint.error().code == ErrorCode::InvalidArgument;
    };
    EXPECT_TRUE(refused({.type = JointType::Fixed}));                                  // no body A
    EXPECT_TRUE(refused({.type = JointType::Fixed, .bodyA = *box, .bodyB = *box}));    // the same body twice
    EXPECT_TRUE(refused({.type = JointType::Fixed, .bodyA = *gone}));                  // not in the world
    EXPECT_TRUE(refused({.type = JointType::Fixed, .bodyA = ground, .bodyB = *wall})); // nothing dynamic
    EXPECT_TRUE(refused({.type = JointType::Fixed, .bodyA = ground}));                 // static to the world
    EXPECT_TRUE(refused({.type = JointType::Slider, .bodyA = *box, .axis = Vec2{}}));  // no axis
    EXPECT_TRUE(
        refused({.type = JointType::Hinge, .bodyA = *box, .limited = true, .minLimit = 0.5F, .maxLimit = 1.0F}));
    EXPECT_TRUE(
        refused({.type = JointType::Slider, .bodyA = *box, .limited = true, .minLimit = 1.0F, .maxLimit = 2.0F}));
    EXPECT_TRUE(refused({.type = JointType::Distance, .bodyA = *box, .minLimit = 0.0F, .maxLimit = 0.0F}));
    EXPECT_TRUE(refused({.type = JointType::Distance, .bodyA = *box, .minLimit = 2.0F, .maxLimit = 1.0F}));
    EXPECT_TRUE(refused({.type = JointType::Fixed, .bodyA = *box, .anchor = Vec2{std::nanf(""), 0.0F}}));

    const Result<JointId> joint =
        m_world->createJoint({.type = JointType::Hinge, .bodyA = *box, .bodyB = *wall, .anchor = Vec2{2.0F, 3.0F}});
    ASSERT_TRUE(joint) << joint.error().message;
    EXPECT_FALSE(m_world->contains(JointId{}));
    ASSERT_TRUE(m_world->destroyBody(*box));
    EXPECT_FALSE(m_world->contains(*joint)) << "destroyed with its body";
    m_world->destroyJoint(*joint); // already gone: ignored
    m_world->destroyJoint(JointId{});

    const Result<BodyId> other = m_world->createBody({.shape = BoxShape{}, .position = Vec2{0.0F, 3.0F}});
    ASSERT_TRUE(other);
    const Result<JointId> again = m_world->createJoint({.type = JointType::Fixed, .bodyA = *other});
    ASSERT_TRUE(again);
    m_world->destroyJoint(*again);
    EXPECT_FALSE(m_world->contains(*again));
    run(*m_world, 0.5F);
    EXPECT_LT(m_world->position(*other).y, 2.5F) << "free again: it falls";
}

namespace
{
/// @brief Drives a character the way PhysicsScene2D does: a walking speed, gravity added in the air, jumps from the
///        ground, riding along with what it stands on.
struct Walker
{
    PhysicsWorld2D& world;
    CharacterId id;
    float fall = 0.0F;

    void step(float walk, float jump = 0.0F)
    {
        world.step(c_step);
        if (world.characterGround(id) == GroundState::OnGround)
        {
            const Vec2 platform = world.characterGroundVelocity(id);
            walk += platform.x;
            fall = jump > 0.0F ? jump : platform.y;
        }
        else
        {
            fall += world.gravity().y * c_step;
        }
        world.moveCharacter(id, Vec2{walk, fall}, c_step);
        if (fall > 0.0F)
        {
            fall = std::min(fall, std::max(world.characterVelocity(id).y, 0.0F));
        }
    }

    void run(float seconds, float walk)
    {
        for (int i = 0; i < static_cast<int>(std::lround(seconds / c_step)); ++i)
        {
            step(walk);
        }
    }

    [[nodiscard]] Vec2 at() const
    {
        return world.characterPosition(id);
    }
};
} // namespace

// T6 (#270): a character falls onto the ground and stands, walks, jumps, stops at a wall, nudges a crate, and rides
// a moving platform.
TEST_F(PhysicsWorld2DTest, CharacterFallsStandsWalksAndJumps)
{
    addGround(*m_world);
    ASSERT_TRUE(m_world->createBody(
        {.shape = BoxShape{Vec2{0.5F, 3.0F}}, .position = Vec2{8.5F, 3.0F}, .motion = MotionType::Static}));
    const Result<CharacterId> id = m_world->createCharacter({.position = Vec2{0.0F, 2.0F}, .userData = 7});
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_TRUE(m_world->contains(*id));
    Walker walker{*m_world, *id};
    EXPECT_EQ(m_world->characterGround(*id), GroundState::InAir);

    walker.run(1.5F, 0.0F);
    EXPECT_EQ(m_world->characterGround(*id), GroundState::OnGround);
    EXPECT_NEAR(walker.at().y, 0.0F, 0.03F) << "feet on the ground";
    EXPECT_NEAR(walker.at().x, 0.0F, 1e-3F);

    walker.run(0.5F, 4.0F);
    EXPECT_NEAR(walker.at().x, 2.0F, 0.1F) << "walked 4 m/s for 0.5 s";
    EXPECT_NEAR(walker.at().y, 0.0F, 0.03F);
    EXPECT_NEAR(m_world->characterVelocity(*id).x, 4.0F, 0.1F);

    walker.step(0.0F, 6.0F); // jump
    walker.run(0.25F, 0.0F);
    EXPECT_EQ(m_world->characterGround(*id), GroundState::InAir);
    EXPECT_GT(walker.at().y, 0.8F) << "rising";
    walker.run(1.5F, 0.0F);
    EXPECT_EQ(m_world->characterGround(*id), GroundState::OnGround) << "landed again";

    walker.run(3.0F, 4.0F);
    EXPECT_NEAR(walker.at().x, 8.0F - 0.3F, 0.03F) << "stopped by the wall, its radius away";
    EXPECT_NEAR(walker.at().y, 0.0F, 0.03F) << "not climbing it";
    EXPECT_EQ(m_world->characterGround(*id), GroundState::OnGround);

    // A crate: walking into it from the left pushes it right.
    m_world->setCharacterPosition(*id, Vec2{-5.0F, 0.0F});
    const Result<BodyId> crate = m_world->createBody({.shape = BoxShape{}, .position = Vec2{-3.0F, 0.5F}});
    ASSERT_TRUE(crate);
    walker.run(2.0F, 2.0F);
    EXPECT_GT(m_world->position(*crate).x, -2.0F) << "nudged along";
    EXPECT_LT(walker.at().x, m_world->position(*crate).x - 0.5F) << "never inside it";

    // A platform moving right: the character on it reports the platform's velocity.
    const Result<BodyId> platform = m_world->createBody({.shape = BoxShape{Vec2{2.0F, 0.25F}},
                                                         .position = Vec2{-20.0F, 3.0F},
                                                         .motion = MotionType::Kinematic,
                                                         .linearVelocity = Vec2{1.0F, 0.0F}});
    ASSERT_TRUE(platform);
    m_world->setCharacterPosition(*id, Vec2{-20.0F, 3.5F});
    walker.fall = 0.0F;
    walker.run(1.0F, 0.0F);
    EXPECT_EQ(m_world->characterGround(*id), GroundState::OnGround);
    EXPECT_NEAR(m_world->characterGroundVelocity(*id).x, 1.0F, 0.02F);
    EXPECT_NEAR(walker.at().x - m_world->position(*platform).x, 0.0F, 0.1F) << "carried along";
}

// T7 (#270): a character walks up a gentle slope but not a steep one, slides down steep ground, climbs a low step and
// is stopped by a high one.
TEST_F(PhysicsWorld2DTest, CharacterStopsAtSteepSlopesAndClimbsSteps)
{
    // A 30° ramp up to a plateau 2.31 m high.
    ASSERT_TRUE(
        m_world->createBody({.shape = ChainShape{{{-10.0F, 0.0F}, {2.0F, 0.0F}, {6.0F, 2.3094F}, {30.0F, 2.3094F}}},
                             .motion = MotionType::Static}));
    const Result<CharacterId> hiker = m_world->createCharacter({.position = Vec2{0.0F, 0.0F}});
    ASSERT_TRUE(hiker);
    Walker up{*m_world, *hiker};
    up.run(3.0F, 4.0F);
    EXPECT_GT(up.at().x, 8.0F) << "up the ramp and along the top";
    EXPECT_NEAR(up.at().y, 2.3094F, 0.05F);
    EXPECT_EQ(m_world->characterGround(*hiker), GroundState::OnGround);
    up.run(4.0F, -4.0F);
    EXPECT_LT(up.at().x, 1.0F) << "back down";
    EXPECT_NEAR(up.at().y, 0.0F, 0.05F) << "keeping to the ground on the way down";

    // A 60° slope is a wall to walking, and steep ground to stand on: it slides off it.
    const Result<BodyId> cliff =
        m_world->createBody({.shape = ChainShape{{{30.0F, 0.0F}, {42.0F, 0.0F}, {44.0F, 3.4641F}, {60.0F, 3.4641F}}},
                             .motion = MotionType::Static});
    ASSERT_TRUE(cliff);
    const Result<CharacterId> climber = m_world->createCharacter({.position = Vec2{40.0F, 0.0F}});
    ASSERT_TRUE(climber);
    Walker steep{*m_world, *climber};
    steep.run(3.0F, 4.0F);
    EXPECT_LT(steep.at().x, 42.5F) << "can't walk up 60°";
    EXPECT_LT(steep.at().y, 0.5F);
    m_world->setCharacterPosition(*climber, Vec2{43.0F, 2.5F});
    steep.fall = 0.0F;
    bool sawSteep = false;
    for (int i = 0; i < 120; ++i)
    {
        steep.step(0.0F);
        sawSteep = sawSteep || m_world->characterGround(*climber) == GroundState::OnSteepGround;
    }
    EXPECT_TRUE(sawSteep);
    EXPECT_LT(steep.at().x, 42.5F) << "slid down";
    EXPECT_NEAR(steep.at().y, 0.0F, 0.05F);

    // Steps: 0.2 m (below the 0.25 m step height), then 0.5 m more.
    ASSERT_TRUE(m_world->createBody(
        {.shape = BoxShape{Vec2{1.5F, 0.1F}}, .position = Vec2{-5.5F, 0.1F}, .motion = MotionType::Static}));
    ASSERT_TRUE(m_world->createBody(
        {.shape = BoxShape{Vec2{1.0F, 0.35F}}, .position = Vec2{-3.0F, 0.35F}, .motion = MotionType::Static}));
    const Result<CharacterId> stepper = m_world->createCharacter({.position = Vec2{-9.0F, 0.0F}});
    ASSERT_TRUE(stepper);
    Walker steps{*m_world, *stepper};
    steps.run(3.0F, 3.0F);
    EXPECT_NEAR(steps.at().y, 0.2F, 0.03F) << "up the low step";
    EXPECT_NEAR(steps.at().x, -4.0F - 0.3F, 0.05F) << "stopped by the high one";
}

// T8 (#270): a character jumps up through a one-way platform and lands on it, and walks through sensors.
TEST_F(PhysicsWorld2DTest, CharacterLandsOnOneWayPlatforms)
{
    addGround(*m_world);
    ASSERT_TRUE(m_world->createBody({.shape = BoxShape{Vec2{2.0F, 0.1F}},
                                     .position = Vec2{0.0F, 2.0F},
                                     .motion = MotionType::Static,
                                     .oneWay = true}));
    ASSERT_TRUE(m_world->createBody({.shape = BoxShape{Vec2{1.0F, 2.0F}},
                                     .position = Vec2{6.0F, 1.0F},
                                     .motion = MotionType::Static,
                                     .sensor = true}));
    const Result<CharacterId> id = m_world->createCharacter({.position = Vec2{0.0F, 0.0F}});
    ASSERT_TRUE(id);
    Walker walker{*m_world, *id};
    walker.run(0.2F, 0.0F);
    ASSERT_EQ(m_world->characterGround(*id), GroundState::OnGround);
    walker.step(0.0F, 8.0F); // up through the platform: 3.3 m high
    float highest = 0.0F;
    for (int i = 0; i < 150; ++i)
    {
        walker.step(0.0F);
        highest = std::max(highest, walker.at().y);
    }
    EXPECT_GT(highest, 2.5F) << "passed up through it";
    EXPECT_EQ(m_world->characterGround(*id), GroundState::OnGround);
    EXPECT_NEAR(walker.at().y, 2.1F, 0.03F) << "landed on its top";

    // Off the platform's end, down to the ground, then on through the sensor.
    walker.run(3.0F, 4.0F);
    EXPECT_GT(walker.at().x, 8.0F) << "through the sensor";
    EXPECT_NEAR(walker.at().y, 0.0F, 0.03F);
}

// T9 (#270): characters refuse bad input; unknown ids are ignored.
TEST_F(PhysicsWorld2DTest, CharacterRefusesBadInput)
{
    const auto refused = [this](const CharacterDesc& desc)
    {
        const Result<CharacterId> character = m_world->createCharacter(desc);
        return !character && character.error().code == ErrorCode::InvalidArgument;
    };
    EXPECT_TRUE(refused({.radius = 0.01F}));
    EXPECT_TRUE(refused({.height = 0.5F, .radius = 0.3F}));
    EXPECT_TRUE(refused({.maxSlope = 2.0F}));
    EXPECT_TRUE(refused({.stepHeight = -0.1F}));
    EXPECT_TRUE(refused({.mass = 0.0F}));
    EXPECT_TRUE(refused({.position = Vec2{std::nanf(""), 0.0F}}));
    EXPECT_TRUE(refused({.layer = 3})); // the world has 1 layer

    const Result<CharacterId> id = m_world->createCharacter({});
    ASSERT_TRUE(id);
    m_world->destroyCharacter(*id);
    EXPECT_FALSE(m_world->contains(*id));
    m_world->destroyCharacter(*id); // ignored
    m_world->destroyCharacter(CharacterId{});
    const Result<CharacterId> next = m_world->createCharacter({});
    ASSERT_TRUE(next);
    EXPECT_NE(next->value, id->value) << "ids aren't reused";
}
