/// @file
/// @brief Tests for FlightScene: agents steering through open space, by transform and by physics.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <memory_resource>
#include <string_view>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Navigation;
using Math::Vec3;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A scene with a FlightScene, and physics when a test asks for it.
struct World
{
    explicit World(bool usePhysics = false)
        : withPhysics(usePhysics)
    {
        Scene::registerSceneComponents(components);
        Physics::registerPhysicsComponents(components);
        registerNavigationComponents(components);
        components.registerAll(scene);
    }

    entt::entity make(std::string_view name, const Vec3& position = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = scene.create(name);
        transforms.add(entity, {.position = position, .rotation = {}}, parent);
        return entity;
    }

    entt::entity agent(const Vec3& position, const FlightAgent& component = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = make("Agent", position, parent);
        scene.registry().emplace<FlightAgent>(entity, component);
        return entity;
    }

    FlightAgent& of(entt::entity entity)
    {
        return scene.registry().get<FlightAgent>(entity);
    }

    void start()
    {
        transforms.update();
        if (withPhysics)
        {
            Result<std::unique_ptr<Physics::PhysicsWorld>> made =
                Physics::PhysicsWorld::create({.library = library, .jobs = jobs, .log = log}, {});
            ASSERT_TRUE(made) << made.error().message;
            world = std::move(*made);
            physics = std::make_unique<Physics::PhysicsScene>(Physics::PhysicsSceneDeps{
                .scene = scene, .transforms = transforms, .world = *world, .meshes = meshes, .meshOf = {}, .log = log});
            physics->build();
        }
        flight = std::make_unique<FlightScene>(FlightSceneDeps{
            .scene = scene, .transforms = transforms, .jobs = jobs, .physics = physics.get(), .world = world.get()});
    }

    void step()
    {
        flight->fixedUpdate(c_step);
        if (physics != nullptr)
        {
            physics->step(c_step);
        }
        transforms.update();
    }

    /// @brief Steps until a condition or for some seconds.
    /// @return Whether the condition came true.
    bool runUntil(float seconds, const std::function<bool()>& done)
    {
        for (int i = 0; i < static_cast<int>(seconds / c_step); ++i)
        {
            step();
            if (done())
            {
                return true;
            }
        }
        return false;
    }

    void run(float seconds)
    {
        runUntil(seconds, [] { return false; });
    }

    [[nodiscard]] Vec3 at(entt::entity entity) const
    {
        const Math::Mat4& m = scene.registry().get<Scene::WorldTransform>(entity).matrix;
        return {m._41, m._42, m._43};
    }

    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log{logSystem.createLogger("Engine")};
    Jobs::JobSystem jobs{{.threadCount = 2}, log};
    Physics::PhysicsLibrary library{log};
    UuidGenerator ids;
    Scene::ComponentRegistry components;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource(), jobs.threadCount()};
    Scene::TransformHierarchy transforms{scene, jobs};
    Physics::CollisionMeshes meshes;
    std::unique_ptr<Physics::PhysicsWorld> world;
    std::unique_ptr<Physics::PhysicsScene> physics;
    std::unique_ptr<FlightScene> flight;
    bool withPhysics = false;
};

float between(const Vec3& a, const Vec3& b)
{
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

float size(const Vec3& a)
{
    return between(a, {});
}

bool physicsBuilt()
{
    return Physics::physicsAvailable();
}
} // namespace

// #370 T1: any way, also straight up, and under a parent that's somewhere else.
TEST(FlightSceneTest, FliesToAPlaceAndStops)
{
    for (const Vec3 goal : {Vec3{0, 0, 60}, Vec3{0, 80, 0}, Vec3{-50, -40, -30}, Vec3{0, 0, -60}, Vec3{0, -70, 0}})
    {
        for (const bool alongNose : {true, false})
        {
            World w;
            const entt::entity carrier = w.make("Carrier", {5, 6, 7});
            const entt::entity ship =
                w.agent({0, 0, 0}, {.alongNose = alongNose, .order = FlightOrder::GoTo, .destination = goal}, carrier);
            w.start();
            EXPECT_EQ(w.flight->status(ship), FlightStatus::Flying);
            float fastest = 0.0F;
            EXPECT_TRUE(w.runUntil(20.0F,
                                   [&]
                                   {
                                       fastest = std::max(fastest, size(w.flight->velocity(ship)));
                                       return w.flight->status(ship) == FlightStatus::Arrived;
                                   }))
                << goal.x << "," << goal.y << "," << goal.z << " nose " << alongNose << ", at "
                << between(w.at(ship), goal);
            EXPECT_LE(fastest, 20.01F);
            EXPECT_GT(fastest, 15.0F);
            w.run(3.0F);
            EXPECT_EQ(w.flight->status(ship), FlightStatus::Arrived);
            EXPECT_LT(between(w.at(ship), goal), 2.5F);
            EXPECT_LT(size(w.flight->velocity(ship)), 0.05F);
        }
    }
}

// #370 T2: a place closer than its turning circle is wide.
TEST(FlightSceneTest, ArrivesBehindItself)
{
    World w;
    const entt::entity ship = w.agent({0, 0, 0}, {.speed = 40.0F,
                                                  .acceleration = 30.0F,
                                                  .turnSpeed = 60.0F,
                                                  .order = FlightOrder::GoTo,
                                                  .destination = {4, 2, -12}});
    w.start();
    ASSERT_TRUE(w.flight->setVelocity(ship, {0, 0, 40}));
    EXPECT_TRUE(w.runUntil(20.0F, [&] { return w.flight->status(ship) == FlightStatus::Arrived; }))
        << between(w.at(ship), {4, 2, -12});
}

// Leaning: the right wing goes down in a turn to the right, and level flight is level again.
TEST(FlightSceneTest, LeansIntoTurns)
{
    World w;
    const entt::entity ship =
        w.agent({0, 0, 0}, {.turnSpeed = 90.0F, .order = FlightOrder::GoTo, .destination = {300, 0, 20}});
    w.start();
    const auto wing = [&]
    {
        return w.scene.registry().get<Scene::WorldTransform>(ship).matrix._12;
    };
    w.run(0.5F);
    EXPECT_LT(wing(), -0.2F);
    w.run(5.0F);
    EXPECT_NEAR(wing(), 0.0F, 0.02F);
}

// #370 T3: met rather than followed: a target crossing at nearly the same speed is caught.
TEST(FlightSceneTest, ChasesAMovingTarget)
{
    World w;
    const entt::entity prey =
        w.agent({0, 0, 100}, {.speed = 18.0F, .order = FlightOrder::GoTo, .destination = {900, 50, 100}});
    const entt::entity hunter =
        w.agent({0, 0, 0}, {.speed = 24.0F, .order = FlightOrder::Chase, .target = prey, .distance = 15.0F});
    w.start();
    EXPECT_TRUE(w.runUntil(25.0F, [&] { return w.flight->status(hunter) == FlightStatus::Arrived; }));
    float nearest = 1000.0F;
    float furthest = 0.0F;
    w.runUntil(10.0F,
               [&]
               {
                   const float apart = between(w.at(hunter), w.at(prey));
                   nearest = std::min(nearest, apart);
                   furthest = std::max(furthest, apart);
                   return false;
               });
    EXPECT_GT(nearest, 10.0F);
    EXPECT_LT(furthest, 20.0F);

    // One that's no agent is chased by how it moves.
    const entt::entity thing = w.make("Thing", {0, 300, 0});
    w.of(hunter).target = thing;
    float along = 0.0F;
    EXPECT_TRUE(w.runUntil(60.0F,
                           [&]
                           {
                               along += 10.0F * c_step;
                               w.transforms.setLocal(thing, {.position = {along, 300, 0}, .rotation = {}});
                               return w.flight->status(hunter) == FlightStatus::Arrived;
                           }));
}

// #370 T4
TEST(FlightSceneTest, FleesAndOrbits)
{
    World w;
    const entt::entity sun = w.make("Sun");
    const entt::entity coward = w.agent({0, 0, 10}, {.order = FlightOrder::Flee, .target = sun, .distance = 80.0F});
    const entt::entity moon =
        w.agent({0, 5, 60}, {.turnSpeed = 90.0F, .order = FlightOrder::Orbit, .target = sun, .distance = 40.0F});
    w.start();
    EXPECT_TRUE(w.runUntil(15.0F, [&] { return w.flight->status(coward) == FlightStatus::Arrived; }));
    w.run(5.0F);
    EXPECT_GE(between(w.at(coward), {}), 79.0F);
    EXPECT_LT(size(w.flight->velocity(coward)), 0.05F);
    float flown = 0.0F;
    w.runUntil(20.0F,
               [&]
               {
                   flown += size(w.flight->velocity(moon)) * c_step;
                   EXPECT_NEAR(between(w.at(moon), {}), 40.0F, 8.0F);
                   return ::testing::Test::HasNonfatalFailure();
               });
    EXPECT_GT(flown, 200.0F);
    EXPECT_EQ(w.flight->status(moon), FlightStatus::Flying);
}

// #370 T5: each in its place beside a leader who turns around.
TEST(FlightSceneTest, KeepsFormation)
{
    World w;
    const entt::entity leader = w.agent(
        {0, 0, 0}, {.speed = 15.0F, .turnSpeed = 30.0F, .order = FlightOrder::GoTo, .destination = {0, 0, 200}});
    std::vector<entt::entity> wing;
    for (const Vec3 offset : {Vec3{-8, 0, -8}, Vec3{8, 0, -8}, Vec3{0, 6, -12}})
    {
        wing.push_back(w.agent({offset.x * 2, offset.y, offset.z}, {.speed = 25.0F,
                                                                    .acceleration = 30.0F,
                                                                    .order = FlightOrder::Follow,
                                                                    .target = leader,
                                                                    .stoppingDistance = 2.0F,
                                                                    .offset = offset}));
    }
    w.start();
    const auto inPlace = [&]
    {
        return std::ranges::all_of(wing,
                                   [&](entt::entity ship) { return w.flight->status(ship) == FlightStatus::Arrived; });
    };
    w.run(6.0F);
    EXPECT_TRUE(inPlace());
    w.of(leader).destination = {150, 40, -100};
    w.run(14.0F);
    EXPECT_TRUE(inPlace());
    EXPECT_TRUE(w.runUntil(30.0F, [&] { return w.flight->status(leader) == FlightStatus::Arrived; }));
    w.run(5.0F);
    EXPECT_TRUE(inPlace()) << "also when it has stopped";
}

// #370 T6: straight at each other, and sixty through one point.
TEST(FlightSceneTest, AgentsAvoidEachOther)
{
    World w;
    std::vector<entt::entity> ships;
    const auto send = [&](const Vec3& from)
    {
        ships.push_back(
            w.agent(from, {.radius = 1.0F, .order = FlightOrder::GoTo, .destination = {-from.x, -from.y, -from.z}}));
    };
    const auto nearest = [&]
    {
        float least = 1000.0F;
        for (std::size_t i = 0; i < ships.size(); ++i)
        {
            for (std::size_t j = i + 1; j < ships.size(); ++j)
            {
                least = std::min(least, between(w.at(ships[i]), w.at(ships[j])));
            }
        }
        return least;
    };
    const auto cross = [&](float seconds)
    {
        float least = 1000.0F;
        const bool all =
            w.runUntil(seconds,
                       [&]
                       {
                           least = std::min(least, nearest());
                           return std::ranges::all_of(ships, [&](entt::entity ship)
                                                      { return w.flight->status(ship) == FlightStatus::Arrived; });
                       });
        EXPECT_TRUE(all);
        return least;
    };
    send({0, 0, -60});
    send({0, 0, 60});
    w.start();
    EXPECT_GT(cross(20.0F), 2.0F);
    for (const entt::entity ship : ships)
    {
        w.scene.destroy(ship);
    }
    ships.clear();
    Math::Random random{7};
    for (int i = 0; i < 60; ++i)
    {
        const Vec3 way = random.unitVector();
        send({way.x * 80, way.y * 80, way.z * 80});
    }
    EXPECT_GT(cross(40.0F), 1.5F) << "two metres is touching; a brush in the thick of it is allowed";
}

// #370 T7: a wall in the way; and without looking, through it goes.
TEST(FlightSceneTest, FliesAroundColliders)
{
    if (!physicsBuilt())
    {
        GTEST_SKIP() << "this build has no physics";
    }
    for (const bool looks : {true, false})
    {
        World w{true};
        const entt::entity wall = w.make("Wall", {0, 0, 50});
        w.scene.registry().emplace<Physics::Collider>(wall, Physics::Collider{.size = {40, 30, 4}});
        const entt::entity ship =
            w.agent({0, 0, 0}, {.avoidColliders = looks, .order = FlightOrder::GoTo, .destination = {0, 0, 100}});
        w.start();
        float inside = 1000.0F; // how far its middle is from the wall at least
        EXPECT_TRUE(w.runUntil(30.0F,
                               [&]
                               {
                                   const Vec3 at = w.at(ship);
                                   inside = std::min(inside, std::hypot(std::max(std::abs(at.x) - 20.0F, 0.0F),
                                                                        std::max(std::abs(at.y) - 15.0F, 0.0F),
                                                                        std::max(std::abs(at.z - 50.0F) - 2.0F, 0.0F)));
                                   return w.flight->status(ship) == FlightStatus::Arrived;
                               }))
            << looks;
        EXPECT_EQ(inside > 0.95F, looks) << inside;
    }
}

// #370 T7: through a field of rocks, as a fleet.
TEST(FlightSceneTest, AFleetCrossesAnAsteroidField)
{
    if (!physicsBuilt())
    {
        GTEST_SKIP() << "this build has no physics";
    }
    World w{true};
    Math::Random random{11};
    std::vector<std::pair<Vec3, float>> rocks;
    for (int i = 0; i < 60; ++i)
    {
        const Vec3 at{random.range(-60.0F, 60.0F), random.range(-40.0F, 40.0F), random.range(30.0F, 170.0F)};
        const float radius = random.range(3.0F, 9.0F);
        const entt::entity rock = w.make("Rock", at);
        w.scene.registry().emplace<Physics::Collider>(
            rock, Physics::Collider{.shape = Physics::ColliderShape::Sphere, .radius = radius});
        rocks.emplace_back(at, radius);
    }
    std::vector<entt::entity> fleet;
    for (int i = 0; i < 30; ++i)
    {
        const Vec3 at{static_cast<float>(i % 6) * 8.0F - 20.0F, static_cast<float>(i / 6) * 8.0F - 16.0F, 0.0F};
        fleet.push_back(w.agent(at, {.order = FlightOrder::GoTo, .destination = {at.x, at.y, 200.0F}}));
    }
    w.start();
    float least = 1000.0F;
    EXPECT_TRUE(w.runUntil(60.0F,
                           [&]
                           {
                               bool all = true;
                               for (const entt::entity ship : fleet)
                               {
                                   for (const auto& [at, radius] : rocks)
                                   {
                                       least = std::min(least, between(w.at(ship), at) - radius);
                                   }
                                   all = all && w.flight->status(ship) == FlightStatus::Arrived;
                               }
                               return all;
                           }));
    EXPECT_GT(least, 0.3F) << "their middles never went into a rock";
}

// #370 T8: by velocity, and what hits it counts.
TEST(FlightSceneTest, MovesDynamicBodies)
{
    if (!physicsBuilt())
    {
        GTEST_SKIP() << "this build has no physics";
    }
    World w{true};
    const entt::entity ship =
        w.agent({0, 0, 0}, {.acceleration = 10.0F, .order = FlightOrder::GoTo, .destination = {60, 20, 0}});
    w.scene.registry().emplace<Physics::RigidBody>(ship, Physics::RigidBody{.gravityScale = 0.0F});
    w.scene.registry().emplace<Physics::Collider>(ship, Physics::Collider{.size = {1, 1, 1}});
    w.start();
    w.run(1.0F);
    const auto body = w.physics->bodyOf(ship);
    ASSERT_TRUE(body);
    w.world->setLinearVelocity(*body, {0, 0, 15});
    w.step();
    EXPECT_GT(w.flight->velocity(ship).z, 12.0F) << "pushed aside";
    EXPECT_TRUE(w.runUntil(20.0F, [&] { return w.flight->status(ship) == FlightStatus::Arrived; }));
    w.run(3.0F);
    EXPECT_LT(between(w.at(ship), {60, 20, 0}), 2.5F);
}

// #370 T9, and what isn't an agent.
TEST(FlightSceneTest, TargetsThatGoAreForgotten)
{
    World w;
    const entt::entity prey = w.make("Prey", {0, 0, 500});
    const entt::entity hunter = w.agent({0, 0, 0}, {.order = FlightOrder::Chase, .target = prey});
    w.start();
    w.run(2.0F);
    EXPECT_GT(size(w.flight->velocity(hunter)), 15.0F);
    w.scene.destroy(prey);
    EXPECT_EQ(w.flight->status(hunter), FlightStatus::Idle);
    w.run(3.0F);
    EXPECT_LT(size(w.flight->velocity(hunter)), 0.05F);

    const entt::entity rock = w.make("Rock");
    EXPECT_EQ(w.flight->status(rock), FlightStatus::Idle);
    EXPECT_EQ(size(w.flight->velocity(rock)), 0.0F);
    EXPECT_FALSE(w.flight->setVelocity(rock, {1, 0, 0}));
    EXPECT_FALSE(w.flight->setVelocity(hunter, {std::numeric_limits<float>::infinity(), 0, 0}));
    EXPECT_TRUE(w.flight->setVelocity(hunter, {3, 0, 0}));
    EXPECT_EQ(w.flight->velocity(hunter).x, 3.0F);

    // Nonsense in its fields leaves it where it can be found.
    w.of(hunter) = {.speed = std::numeric_limits<float>::quiet_NaN(),
                    .acceleration = -1.0F,
                    .order = FlightOrder::GoTo,
                    .destination = {std::numeric_limits<float>::quiet_NaN(), 0, 0}};
    w.run(1.0F);
    EXPECT_TRUE(std::isfinite(w.at(hunter).x));

    // Itself, as a target, is nobody.
    w.of(hunter) = {.order = FlightOrder::Chase, .target = hunter};
    w.step();
    EXPECT_EQ(w.flight->status(hunter), FlightStatus::Idle);
}

// In a 2D scene nothing flies.
TEST(FlightSceneTest, StaysIn3DScenes)
{
    World w;
    Scene::Environment environment = Scene::environment(w.scene);
    environment.mode = Scene::SceneMode::TwoD;
    Scene::setEnvironment(w.scene, environment);
    const entt::entity ship = w.agent({0, 0, 0}, {.order = FlightOrder::GoTo, .destination = {0, 0, 50}});
    w.start();
    w.run(1.0F);
    EXPECT_EQ(w.at(ship).z, 0.0F);
    EXPECT_EQ(w.flight->agentCount(), 0U);
}

// #370 T10: with more agents than one job takes.
TEST(FlightSceneTest, SameInputsSameResult)
{
    std::vector<Vec3> ends;
    for (int run = 0; run < 2; ++run)
    {
        World w;
        Math::Random random{3};
        std::vector<entt::entity> ships;
        for (int i = 0; i < 300; ++i)
        {
            const Vec3 at = random.pointInSphere();
            ships.push_back(w.agent({at.x * 50, at.y * 50, at.z * 50},
                                    {.order = i % 3 == 0 ? FlightOrder::GoTo : FlightOrder::Chase,
                                     .target = ships.empty() ? entt::entity{entt::null} : ships[ships.size() / 2],
                                     .destination = {at.z * 90, at.x * 90, at.y * 90}}));
        }
        w.start();
        w.run(3.0F);
        EXPECT_EQ(w.flight->agentCount(), 300U);
        for (std::size_t i = 0; i < ships.size(); ++i)
        {
            const Vec3 end = w.at(ships[i]);
            if (run == 0)
            {
                ends.push_back(end);
            }
            else
            {
                ASSERT_EQ(size({end.x - ends[i].x, end.y - ends[i].y, end.z - ends[i].z}), 0.0F) << i;
            }
        }
    }
}

// A chase of something that stands still ends, at its distance.
TEST(FlightSceneTest, AChaseGetsThere)
{
    World w;
    const entt::entity target = w.make("Target", {0.0F, 0.0F, 60.0F});
    const entt::entity ship = w.agent({}, {.order = FlightOrder::Chase, .target = target, .distance = 5.0F});
    const entt::entity touching =
        w.agent({30.0F, 0.0F, 60.0F}, {.order = FlightOrder::Chase, .target = target, .distance = 0.0F});
    w.start();
    w.run(10.0F);
    EXPECT_EQ(w.flight->status(ship), FlightStatus::Arrived);
    EXPECT_EQ(w.flight->status(touching), FlightStatus::Arrived);
}

// A measurement, not a check: run it by hand in an optimised build (--gtest_also_run_disabled_tests).
TEST(FlightSceneTest, DISABLED_Cost)
{
    for (const int count : {1000, 2000, 5000, 10000})
    {
        for (const bool rocks : {false, true})
        {
            World w{rocks};
            Math::Random random{3};
            const float room = 12.0F * std::cbrt(static_cast<float>(count));
            for (int i = 0; rocks && i < 300; ++i)
            {
                const Vec3 at = random.pointInSphere();
                const entt::entity rock = w.make("Rock", {at.x * room, at.y * room, at.z * room});
                w.scene.registry().emplace<Physics::Collider>(
                    rock,
                    Physics::Collider{.shape = Physics::ColliderShape::Sphere, .radius = random.range(5.0F, 20.0F)});
            }
            std::vector<entt::entity> ships;
            for (int i = 0; i < count; ++i)
            {
                const Vec3 at = random.pointInSphere();
                ships.push_back(w.agent(
                    {at.x * room, at.y * room, at.z * room},
                    {.speed = 30.0F,
                     .order = FlightOrder::Chase,
                     .target =
                         ships.empty()
                             ? entt::entity{entt::null}
                             : ships[static_cast<std::size_t>(random.range(0, static_cast<int>(ships.size()) - 1))]}));
            }
            w.start();
            w.run(1.0F);
            const auto before = std::chrono::steady_clock::now();
            for (int i = 0; i < 120; ++i)
            {
                w.flight->fixedUpdate(c_step);
            }
            const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - before;
            std::cout << count << " agents" << (rocks ? ", 300 rocks" : "") << ": " << took.count() / 120.0
                      << " ms a step\n";
        }
    }
}
