/// @file
/// @brief Tests for NavigationScene: agents walking through scenes, by transform and by physics. Skipped in a build
///        without a navigation library.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Navigation/NavigationScene.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string_view>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Navigation;
using Math::Vec3;

constexpr float c_step = 1.0F / 60.0F;

class NavigationSceneTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!navigationAvailable())
        {
            GTEST_SKIP() << "this build has no navigation";
        }
        Scene::registerSceneComponents(m_components);
        Physics::registerPhysicsComponents(m_components);
        Physics2D::registerPhysics2DComponents(m_components);
        registerNavigationComponents(m_components);
        m_components.registerAll(m_scene);
    }

    entt::entity make(std::string_view name, const Vec3& position = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = m_scene.create(name);
        m_transforms.add(entity, {.position = position, .rotation = {}}, parent);
        return entity;
    }

    /// @brief A static box with its bottom at `at`.
    entt::entity box(const Vec3& at, const Vec3& size)
    {
        const entt::entity entity = make("Box", {at.x, at.y + size.y * 0.5F, at.z});
        m_scene.registry().emplace<Physics::Collider>(entity, Physics::Collider{.size = size});
        return entity;
    }

    /// @brief A floor 30 m wide with its top at 0, and a wall along X with a gap at its right end (x = 11 to 15).
    entt::entity level()
    {
        box({0, -1, 0}, {30, 1, 30});
        return box({-2, 0, 0}, {26, 3, 0.5F});
    }

    entt::entity agent(const Vec3& at, const NavAgent& component = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = make("Agent", at, parent);
        m_scene.registry().emplace<NavAgent>(entity, component);
        return entity;
    }

    /// @brief The navigation, with 3D physics when `physics` is asked for.
    void start(bool physics = false)
    {
        m_transforms.update();
        if (physics)
        {
            Result<std::unique_ptr<Physics::PhysicsWorld>> world =
                Physics::PhysicsWorld::create({.library = m_library, .jobs = m_jobs, .log = m_log}, {});
            ASSERT_TRUE(world) << world.error().message;
            m_world = std::move(*world);
            m_physics = std::make_unique<Physics::PhysicsScene>(Physics::PhysicsSceneDeps{.scene = m_scene,
                                                                                          .transforms = m_transforms,
                                                                                          .world = *m_world,
                                                                                          .meshes = m_meshes,
                                                                                          .meshOf = {},
                                                                                          .log = m_log});
            m_physics->build();
        }
        m_navigation = std::make_unique<NavigationScene>(
            NavigationSceneDeps{.scene = m_scene,
                                .transforms = m_transforms,
                                .jobs = m_jobs,
                                .log = m_log,
                                .physics = m_physics.get(),
                                .world = m_world.get(),
                                .physics2D = m_physics2D.get(),
                                .world2D = m_world2D.get(),
                                .readBaked = [this](AssetId) -> Result<std::vector<std::byte>>
                                {
                                    return m_file;
                                }});
        const Result<void> built = m_navigation->build();
        ASSERT_TRUE(built) << built.error().message;
    }

    void TearDown() override
    {
        m_navigation.reset();
        m_physics.reset();
        m_world.reset();
        m_physics2D.reset();
        m_world2D.reset();
    }

    /// @brief Steps until a condition or for some seconds.
    /// @return Whether the condition came true.
    bool runUntil(float seconds, const std::function<bool()>& done)
    {
        for (int i = 0; i < static_cast<int>(seconds / c_step); ++i)
        {
            m_navigation->fixedUpdate(c_step);
            if (m_physics != nullptr)
            {
                m_physics->step(c_step);
            }
            if (m_physics2D != nullptr)
            {
                m_physics2D->step(c_step);
            }
            if (done())
            {
                return true;
            }
        }
        return false;
    }

    Vec3 at(entt::entity entity)
    {
        m_transforms.update();
        const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(entity).matrix;
        return {m._41, m._42, m._43};
    }

    static float flat(const Vec3& a, const Vec3& b)
    {
        return std::hypot(a.x - b.x, a.z - b.z);
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    Physics::PhysicsLibrary m_library{m_log};
    Physics2D::PhysicsLibrary2D m_library2D{m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    Physics::CollisionMeshes m_meshes;
    std::vector<std::byte> m_file; ///< What readBaked gives.
    std::unique_ptr<Physics::PhysicsWorld> m_world;
    std::unique_ptr<Physics::PhysicsScene> m_physics;
    std::unique_ptr<Physics2D::PhysicsWorld2D> m_world2D;
    std::unique_ptr<Physics2D::PhysicsScene2D> m_physics2D;
    std::unique_ptr<NavigationScene> m_navigation;
};

TEST_F(NavigationSceneTest, AgentsWalk)
{
    level();
    const entt::entity cart = make("Cart", {1, 0, 0});
    const entt::entity walker = agent({-11, 0.5F, -5}, {}, cart); // its origin half a metre up, under a parent
    start();
    EXPECT_EQ(m_navigation->status(walker), NavMoveStatus::Idle);
    const Vec3 goal{-10, 0, 5};
    ASSERT_EQ(m_navigation->moveTo(walker, goal), NavMoveStatus::Moving);
    EXPECT_GE(m_navigation->pathOf(walker).size(), 3U);
    bool crossedWall = false;
    float farthest = -100.0F;
    float fastest = 0.0F;
    Vec3 last = at(walker);
    ASSERT_TRUE(runUntil(30.0F,
                         [&]
                         {
                             const Vec3 now = at(walker);
                             crossedWall = crossedWall || (std::abs(now.z) < 0.25F && now.x < 11.0F);
                             farthest = std::max(farthest, now.x);
                             fastest = std::max(fastest, flat(now, last) / c_step);
                             EXPECT_NEAR(now.y, 0.5F, 0.1F);
                             last = now;
                             return *m_navigation->moveTo(walker, goal) != NavMoveStatus::Moving;
                         }));
    EXPECT_EQ(m_navigation->status(walker), NavMoveStatus::Arrived);
    EXPECT_LT(flat(at(walker), goal), 0.25F);
    EXPECT_FALSE(crossedWall);
    EXPECT_GT(farthest, 11.0F);
    EXPECT_NEAR(fastest, 3.5F, 0.3F);
    // It faces the way it walked last, −X.
    const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(walker).matrix;
    EXPECT_LT(m._31, -0.8F);
    EXPECT_EQ(m_navigation->moveTo(walker, goal), NavMoveStatus::Arrived) << "asking again, it's there";

    // Nowhere to stand there: failed at once, and stopping makes it idle.
    EXPECT_EQ(m_navigation->moveTo(walker, {200, 0, 0}), NavMoveStatus::Failed);
    m_navigation->stopMoving(walker);
    EXPECT_EQ(m_navigation->status(walker), NavMoveStatus::Idle);
    EXPECT_FALSE(m_navigation->moveTo(cart, goal)) << "not an agent";

    // Following an entity, which moves on.
    const entt::entity leader = make("Leader", {-5, 0, 8});
    m_scene.registry().get<NavAgent>(walker).target = leader;
    ASSERT_TRUE(runUntil(10.0F, [&] { return m_navigation->status(walker) == NavMoveStatus::Arrived; }));
    m_transforms.setLocal(leader, {.position = {5, 0, 8}, .rotation = {}});
    ASSERT_TRUE(runUntil(10.0F, [&] { return flat(at(walker), {5, 0, 8}) < 0.3F; }));
    EXPECT_TRUE(m_navigation->errors().empty());
}

TEST_F(NavigationSceneTest, PhysicsMovesTheBodies)
{
    if (!Physics::physicsAvailable())
    {
        GTEST_SKIP() << "this build has no physics";
    }
    level();
    const entt::entity character = agent({-3, 0, -5});
    m_scene.registry().emplace<Physics::CharacterController>(character);
    const entt::entity ball = agent({3, 0.4F, -5}, {.stoppingDistance = 0.5F});
    m_scene.registry().emplace<Physics::RigidBody>(ball);
    m_scene.registry().emplace<Physics::Collider>(
        ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere, .radius = 0.4F});
    start(true);
    ASSERT_EQ(m_navigation->moveTo(character, {-3, 0, 5}), NavMoveStatus::Moving);
    ASSERT_EQ(m_navigation->moveTo(ball, {3, 0, 5}), NavMoveStatus::Moving);
    EXPECT_TRUE(runUntil(30.0F,
                         [&]
                         {
                             return m_navigation->status(character) == NavMoveStatus::Arrived &&
                                    m_navigation->status(ball) == NavMoveStatus::Arrived;
                         }));
    EXPECT_LT(flat(at(character), {-3, 0, 5}), 0.3F);
    EXPECT_NEAR(at(character).y, 0.0F, 0.1F);
    EXPECT_LT(flat(at(ball), {3, 0, 5}), 1.0F);
    // It stands still once there.
    const Vec3 before = at(character);
    runUntil(0.5F, [] { return false; });
    EXPECT_LT(flat(at(character), before), 0.05F);
}

TEST_F(NavigationSceneTest, AgentsAvoidEachOther)
{
    box({0, -1, 0}, {30, 1, 30});
    std::vector<entt::entity> walkers;
    std::vector<Vec3> goals;
    for (int i = 0; i < 6; ++i)
    {
        const float side = i % 2 == 0 ? 1.0F : -1.0F;
        const Vec3 from{static_cast<float>(i / 2) * 1.5F - 1.5F, 0, side * 7.0F};
        walkers.push_back(agent(from));
        goals.push_back({from.x, 0, -from.z});
    }
    start();
    float nearest = 100.0F;
    EXPECT_TRUE(runUntil(20.0F,
                         [&]
                         {
                             bool all = true;
                             for (std::size_t i = 0; i < walkers.size(); ++i)
                             {
                                 all = *m_navigation->moveTo(walkers[i], goals[i]) == NavMoveStatus::Arrived && all;
                                 for (std::size_t j = i + 1; j < walkers.size(); ++j)
                                 {
                                     nearest = std::min(nearest, flat(at(walkers[i]), at(walkers[j])));
                                 }
                             }
                             return all;
                         }));
    EXPECT_GT(nearest, 0.55F) << "two radii of 0.4, a little squeezing allowed";

    // All to one place: they gather around it, and none waits for ever.
    EXPECT_TRUE(runUntil(20.0F,
                         [&]
                         {
                             bool all = true;
                             for (const entt::entity walker : walkers)
                             {
                                 all = *m_navigation->moveTo(walker, {0, 0, 0}) == NavMoveStatus::Arrived && all;
                             }
                             return all;
                         }));
}

TEST_F(NavigationSceneTest, LinksAndDoors)
{
    box({0, -1, -6}, {8, 1, 8});
    box({0, 0, 6}, {8, 1, 8});
    const entt::entity jump = make("Jump", {0, 0, -2.6F});
    m_scene.registry().emplace<NavLink>(jump, NavLink{.end = {0, 1, 5.2F}, .arcHeight = 1.5F, .enabled = false});
    const entt::entity walker = agent({0, 0, -8});
    start();
    ASSERT_EQ(m_navigation->links().size(), 1U);
    EXPECT_TRUE(m_navigation->links()[0].attached);
    const Vec3 goal{0, 1, 8};
    static_cast<void>(m_navigation->moveTo(walker, goal));
    ASSERT_TRUE(runUntil(20.0F, [&] { return m_navigation->status(walker) == NavMoveStatus::Failed; }));
    EXPECT_LT(at(walker).z, -2.0F) << "closed: as near as it gets";
    m_scene.registry().get<NavLink>(jump).enabled = true;
    m_navigation->stopMoving(walker);
    static_cast<void>(m_navigation->moveTo(walker, goal));
    float highest = 0.0F;
    int inAir = 0;
    ASSERT_TRUE(runUntil(20.0F,
                         [&]
                         {
                             const Vec3 now = at(walker);
                             highest = std::max(highest, now.y);
                             inAir += std::abs(now.z) < 2.0F ? 1 : 0;
                             return m_navigation->status(walker) == NavMoveStatus::Arrived;
                         }));
    EXPECT_NEAR(highest, 2.1F, 0.25F) << "an arc over the straight line";
    EXPECT_NEAR(static_cast<float>(inAir) * c_step, 4.0F / 3.5F, 0.15F) << "at its own speed";
    EXPECT_NEAR(at(walker).y, 1.0F, 0.12F);
}

// A link destroyed under someone's feet, among others: they still land where it led.
TEST_F(NavigationSceneTest, LinkGoneWhileCrossing)
{
    box({0, -1, -6}, {8, 1, 8});
    box({0, 0, 6}, {8, 1, 8});
    const entt::entity jump = make("Jump", {0, 0, -2.6F});
    m_scene.registry().emplace<NavLink>(jump, NavLink{.end = {0, 1, 5.2F}, .arcHeight = 1.5F});
    const entt::entity walker = agent({0, 0, -4});
    start();
    static_cast<void>(m_navigation->moveTo(walker, {0, 1, 8}));
    ASSERT_TRUE(runUntil(10.0F, [&] { return at(walker).z > -1.0F; }));
    m_scene.destroy(jump);
    float highest = 0.0F;
    ASSERT_TRUE(runUntil(10.0F,
                         [&]
                         {
                             highest = std::max(highest, at(walker).y);
                             return m_navigation->status(walker) == NavMoveStatus::Arrived;
                         }));
    EXPECT_NEAR(highest, 2.1F, 0.25F) << "the jump goes on as it began";
    EXPECT_NEAR(at(walker).z, 8.0F, 0.6F);
    EXPECT_TRUE(m_navigation->links().empty());
}

// The mesh put together anew in the middle of a jump (the level grew): the walker doesn't keep the jump's height.
TEST_F(NavigationSceneTest, LevelGrowsWhileCrossing)
{
    box({0, -1, 0}, {8, 1, 16});
    const entt::entity jump = make("Hop", {0, 0, -3});
    m_scene.registry().emplace<NavLink>(jump, NavLink{.end = {0, 0, 6}, .arcHeight = 1.5F});
    box({0, 0, 0}, {8, 2, 1});
    const entt::entity walker = agent({0, 0, -6});
    start();
    static_cast<void>(m_navigation->moveTo(walker, {0, 0, 6}));
    ASSERT_TRUE(runUntil(10.0F, [&] { return at(walker).y > 0.5F; }));
    const std::uint32_t before = m_navigation->mesh()->generation();
    box({200, -1, 0}, {120, 1, 120});
    ASSERT_TRUE(runUntil(1.0F, [&] { return m_navigation->mesh()->generation() != before; }));
    ASSERT_TRUE(runUntil(20.0F, [&] { return m_navigation->status(walker) == NavMoveStatus::Arrived; }));
    EXPECT_NEAR(at(walker).y, 0.0F, 0.12F);
}

TEST_F(NavigationSceneTest, FollowsTheLevel)
{
    const entt::entity wall = level();
    const entt::entity walker = agent({-10, 0, -5});
    start();
    static_cast<void>(m_navigation->moveTo(walker, {-10, 0, 5}));
    runUntil(0.5F, [] { return false; });
    const std::size_t corners = m_navigation->pathOf(walker).size();
    EXPECT_GE(corners, 3U);
    // The wall goes: the way becomes straight, while walking.
    m_transforms.setLocal(wall, {.position = {0, -50, 0}, .rotation = {}});
    ASSERT_TRUE(runUntil(6.0F, [&] { return m_navigation->status(walker) == NavMoveStatus::Arrived; }))
        << "straight over, not the 13 s around";
    EXPECT_LT(flat(at(walker), {-10, 0, 5}), 0.3F);

    // A crate with NavObstacle blocks where it rests, not on its way.
    const entt::entity crate = make("Crate", {5, 0.5F, 5});
    m_scene.registry().emplace<Physics::RigidBody>(crate);
    m_scene.registry().emplace<Physics::Collider>(crate, Physics::Collider{.size = {2, 1, 2}});
    m_scene.registry().emplace<NavObstacle>(crate);
    runUntil(0.5F, [] { return false; });
    EXPECT_FALSE(m_navigation->nearestPoint({5, 0, 5}, 0.3F));
    float x = 5.0F;
    runUntil(1.0F,
             [&]
             {
                 x -= 0.1F;
                 m_transforms.setLocal(crate, {.position = {x, 0.5F, 5}, .rotation = {}});
                 return false;
             });
    EXPECT_TRUE(m_navigation->nearestPoint({5, 0, 5}, 0.3F));
    runUntil(0.5F, [] { return false; });
    EXPECT_FALSE(m_navigation->nearestPoint({x, 0, 5}, 0.3F));
    m_scene.destroy(crate);
    runUntil(0.5F, [] { return false; });
    EXPECT_TRUE(m_navigation->nearestPoint({x, 0, 5}, 0.3F));
}

TEST_F(NavigationSceneTest, UsesTheBakedMesh)
{
    const entt::entity wall = level();
    start();
    EXPECT_EQ(m_navigation->bakeState(), NavBakeState::None);
    m_file = m_navigation->mesh()->save();
    setNavigationSettings(m_scene, {.baked = AssetId{m_ids.next(IdKind::Asset)}});
    ASSERT_TRUE(m_navigation->build());
    EXPECT_EQ(m_navigation->bakeState(), NavBakeState::Current);
    EXPECT_TRUE(m_navigation->findPath({-10, 0, -5}, {-10, 0, 5}));

    m_transforms.setLocal(wall, {.position = {0, -50, 0}, .rotation = {}});
    EXPECT_GT(m_navigation->refresh(true), 0U);
    EXPECT_EQ(m_navigation->bakeState(), NavBakeState::Outdated);
    ASSERT_TRUE(m_navigation->build());
    EXPECT_NEAR(m_navigation->findPath({-10, 0, -5}, {-10, 0, 5})->length, 10.0F, 0.1F) << "built, not the old one";

    m_file.resize(m_file.size() / 2);
    ASSERT_TRUE(m_navigation->build());
    EXPECT_EQ(m_navigation->bakeState(), NavBakeState::Unusable);
    EXPECT_TRUE(m_navigation->mesh());

    // Another agent is another mesh.
    setNavigationSettings(m_scene, {.mesh = {.agentRadius = 3.0F}});
    m_navigation->refresh(true);
    EXPECT_FALSE(m_navigation->findPath({-10, 0, -5}, {-10, 0, 5})->complete == false);
}

TEST_F(NavigationSceneTest, WalksIn2D)
{
    Scene::setEnvironment(m_scene, {.mode = Scene::SceneMode::TwoD});
    auto& registry = m_scene.registry();
    registry.emplace<Physics2D::Collider2D>(make("Wall"), Physics2D::Collider2D{.width = 12.0F, .height = 1.0F});
    const entt::entity ghost = agent({-3, -3, 2}); // moved by its transform
    const entt::entity ball = agent({3, -3, 0});
    registry.emplace<Physics2D::RigidBody2D>(ball, Physics2D::RigidBody2D{.gravityScale = 0.0F});
    registry.emplace<Physics2D::Collider2D>(
        ball, Physics2D::Collider2D{.shape = Physics2D::ColliderShape2D::Circle, .radius = 0.35F});
    if (Physics2D::physicsAvailable())
    {
        Result<std::unique_ptr<Physics2D::PhysicsWorld2D>> world =
            Physics2D::PhysicsWorld2D::create({.library = m_library2D, .jobs = m_jobs, .log = m_log}, {});
        ASSERT_TRUE(world);
        m_world2D = std::move(*world);
        m_transforms.update();
        m_physics2D = std::make_unique<Physics2D::PhysicsScene2D>(Physics2D::PhysicsScene2DDeps{
            .scene = m_scene, .transforms = m_transforms, .world = *m_world2D, .log = m_log});
        m_physics2D->build();
    }
    start();
    ASSERT_EQ(m_navigation->moveTo(ghost, {-3, 3, 0}), NavMoveStatus::Moving);
    ASSERT_EQ(m_navigation->moveTo(ball, {3, 3, 0}), NavMoveStatus::Moving);
    EXPECT_TRUE(runUntil(20.0F,
                         [&]
                         {
                             EXPECT_EQ(at(ghost).z, 2.0F) << "its own Z";
                             return m_navigation->status(ghost) == NavMoveStatus::Arrived &&
                                    m_navigation->status(ball) == NavMoveStatus::Arrived;
                         }));
    EXPECT_NEAR(at(ghost).x, -3.0F, 0.25F);
    EXPECT_NEAR(at(ghost).y, 3.0F, 0.25F);
    EXPECT_NEAR(at(ball).y, 3.0F, 0.3F);
    for (int i = 0; i < 20; ++i)
    {
        const auto point = m_navigation->randomPoint({0, 3, 0}, 2.0F);
        ASSERT_TRUE(point);
        EXPECT_GT(point->y, 0.8F);
        EXPECT_EQ(point->z, 0.0F);
    }
}
} // namespace
