/// @file
/// @brief Tests for PhysicsScene2D and the 2D physics components: bodies built from RigidBody2D and Collider2D by
///        Unity's rules, stepped with the scene, and the components in scene files. Skipped without 2D physics.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <string_view>

namespace
{
using namespace Meow2;
using namespace Meow2::Physics2D;
using Math::Vec3;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A scene with its hierarchy, the 2D physics components registered, a 2D world, and a PhysicsScene2D.
class PhysicsScene2DTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!physicsAvailable())
        {
            GTEST_SKIP() << "this build has no 2D physics";
        }
        Scene::registerSceneComponents(m_components);
        registerPhysics2DComponents(m_components);
        m_components.registerAll(m_scene);
        Result<std::unique_ptr<PhysicsWorld2D>> world =
            PhysicsWorld2D::create({.library = m_library, .jobs = m_jobs, .log = m_log}, {});
        ASSERT_TRUE(world) << world.error().message;
        m_world = std::move(*world);
        m_physics = std::make_unique<PhysicsScene2D>(
            PhysicsScene2DDeps{.scene = m_scene, .transforms = m_transforms, .world = *m_world, .log = m_log});
    }

    void TearDown() override
    {
        m_physics.reset(); // its bodies before the world
        m_world.reset();
    }

    /// @brief An entity with a transform.
    entt::entity make(std::string_view name, const Math::Transform& local = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = m_scene.create(name);
        m_transforms.add(entity, local, parent);
        return entity;
    }

    /// @brief A transform at (x, y, z), turned `angle` about Z.
    static Math::Transform at(float x, float y, float z = 0.0F, float angle = 0.0F)
    {
        Math::Quat rotation;
        DirectX::XMStoreFloat4(&rotation, DirectX::XMQuaternionRotationAxis(DirectX::XMVectorSet(0, 0, 1, 0), angle));
        return {.position = {x, y, z}, .rotation = rotation, .scale = {1.0F, 1.0F, 1.0F}};
    }

    /// @brief Static ground whose top is at y = 0: a Collider2D without a RigidBody2D.
    entt::entity addGround()
    {
        const entt::entity ground = make("Ground", at(0.0F, -0.5F));
        m_scene.registry().emplace<Collider2D>(ground, Collider2D{.width = 40.0F, .height = 1.0F});
        return ground;
    }

    void run(float seconds)
    {
        for (int i = 0; i < static_cast<int>(seconds / c_step + 0.5F); ++i)
        {
            m_physics->step(c_step);
        }
    }

    Vec3 worldPosition(entt::entity entity)
    {
        const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(entity).matrix;
        return {m._41, m._42, m._43};
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    PhysicsLibrary2D m_library{m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    std::unique_ptr<PhysicsWorld2D> m_world;
    std::unique_ptr<PhysicsScene2D> m_physics;
};
} // namespace

// #256 T1: a RigidBody2D with a Collider2D falls onto static ground and its LocalTransform follows, keeping its Z;
//          a RigidBody2D without a collider is skipped with a warning.
TEST_F(PhysicsScene2DTest, BodyFallsOntoGround)
{
    const entt::entity ground = addGround();
    const entt::entity crate = make("Crate", at(0.0F, 4.0F, 2.5F));
    m_scene.registry().emplace<RigidBody2D>(crate);
    m_scene.registry().emplace<Collider2D>(crate, Collider2D{.width = 1.0F, .height = 1.0F});
    const entt::entity empty = make("Empty", at(5.0F, 5.0F));
    m_scene.registry().emplace<RigidBody2D>(empty);
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Empty"), std::string::npos);
    EXPECT_EQ(m_physics->bodyCount(), 2U);
    EXPECT_TRUE(m_physics->bodyOf(ground));
    EXPECT_FALSE(m_physics->bodyOf(empty));

    run(3.0F);
    const Vec3 rest = worldPosition(crate);
    EXPECT_NEAR(rest.y, 0.5F, 0.02F) << "resting on the ground";
    EXPECT_NEAR(rest.x, 0.0F, 0.02F) << "landed where it fell (it may settle a few millimetres)";
    EXPECT_FLOAT_EQ(rest.z, 2.5F) << "its Z kept";
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(crate).value.position.y, 0.5F, 0.02F);
}

// #256 T2: shapes follow the entity's scale; children's colliders join their RigidBody2D's body; a circle rolls
//          down a slope turned by its entity's rotation, and its entity turns with it.
TEST_F(PhysicsScene2DTest, ShapesChildrenAndRotation)
{
    addGround();
    // A dumbbell: a body with two child circles 1 m either side.
    const entt::entity bar = make("Bar", at(0.0F, 3.0F));
    m_scene.registry().emplace<RigidBody2D>(bar, RigidBody2D{.fixedRotation = true});
    for (const float side : {-1.0F, 1.0F})
    {
        const entt::entity ball = make("Ball", at(side, 0.0F), bar);
        m_scene.registry().emplace<Collider2D>(ball, Collider2D{.shape = ColliderShape2D::Circle, .radius = 0.25F});
    }
    // A box scaled twice as tall: 1 × 2 from a 1 × 1 collider.
    Math::Transform tall = at(5.0F, 3.0F);
    tall.scale = {1.0F, 2.0F, 1.0F};
    const entt::entity pillar = make("Pillar", tall);
    m_scene.registry().emplace<RigidBody2D>(pillar, RigidBody2D{.fixedRotation = true});
    m_scene.registry().emplace<Collider2D>(pillar, Collider2D{});
    // A slope turned 20° (static), and a wheel on it.
    const entt::entity slope = make("Slope", at(-10.0F, 2.0F, 0.0F, -0.35F));
    m_scene.registry().emplace<Collider2D>(slope, Collider2D{.width = 8.0F, .height = 0.2F});
    const entt::entity wheel = make("Wheel", at(-12.0F, 4.0F));
    m_scene.registry().emplace<RigidBody2D>(wheel);
    m_scene.registry().emplace<Collider2D>(wheel, Collider2D{.shape = ColliderShape2D::Circle, .radius = 0.3F});
    EXPECT_TRUE(m_physics->build().empty());
    EXPECT_EQ(m_physics->bodyCount(), 5U) << "ground, bar (two parts), pillar, slope, wheel";

    run(1.0F);
    const float wheelAngle = [&]
    {
        const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(wheel).matrix;
        return std::atan2(m._12, m._11);
    }();
    run(2.0F);
    EXPECT_NEAR(worldPosition(bar).y, 0.25F, 0.02F) << "resting on its two child circles";
    EXPECT_NEAR(worldPosition(pillar).y, 1.0F, 0.02F) << "2 m tall: its centre 1 m up";
    EXPECT_GT(worldPosition(wheel).x, -10.0F) << "rolled down to the right";
    EXPECT_NE(wheelAngle, 0.0F) << "and turned as it rolled (its entity's rotation about Z)";
}

// #256 T3: a kinematic body follows its entity and pushes a dynamic one; a one-way Collider2D lets a body jump up
//          through it and holds it on top.
TEST_F(PhysicsScene2DTest, KinematicAndOneWay)
{
    addGround();
    const entt::entity pusher = make("Pusher", at(-3.0F, 0.5F));
    m_scene.registry().emplace<RigidBody2D>(pusher, RigidBody2D{.motion = MotionType::Kinematic});
    m_scene.registry().emplace<Collider2D>(pusher);
    const entt::entity crate = make("Crate", at(0.0F, 0.5F));
    m_scene.registry().emplace<RigidBody2D>(crate);
    m_scene.registry().emplace<Collider2D>(crate);
    const entt::entity platform = make("Platform", at(10.0F, 2.0F));
    m_scene.registry().emplace<Collider2D>(platform, Collider2D{.width = 4.0F, .height = 0.2F, .oneWay = true});
    const entt::entity jumper = make("Jumper", at(10.0F, 0.25F));
    m_scene.registry().emplace<RigidBody2D>(jumper, RigidBody2D{.fixedRotation = true});
    m_scene.registry().emplace<Collider2D>(jumper, Collider2D{.width = 0.5F, .height = 0.5F});
    ASSERT_TRUE(m_physics->build().empty());

    m_world->setLinearVelocity(*m_physics->bodyOf(jumper), Math::Vec2{0.0F, 9.0F});
    for (int i = 1; i <= 120; ++i)
    {
        m_transforms.setLocal(pusher, at(-3.0F + 4.0F * static_cast<float>(i) / 120.0F, 0.5F));
        m_physics->step(c_step);
    }
    EXPECT_NEAR(worldPosition(pusher).x, 1.0F, 1e-4F) << "moved by its entity";
    EXPECT_GT(worldPosition(crate).x, 1.9F) << "pushed out of the way";
    EXPECT_NEAR(worldPosition(jumper).y, 2.1F + 0.25F, 0.02F) << "up through the platform, standing on it";
}

// #256 T4: both components round-trip through a scene file, enums by name.
TEST_F(PhysicsScene2DTest, ComponentsRoundTrip)
{
    const entt::entity entity = make("Hero");
    m_scene.registry().emplace<RigidBody2D>(
        entity, RigidBody2D{.motion = MotionType::Kinematic, .mass = 3.0F, .fixedRotation = true});
    m_scene.registry().emplace<Collider2D>(entity, Collider2D{.shape = ColliderShape2D::Capsule,
                                                              .offsetY = 0.5F,
                                                              .height = 1.8F,
                                                              .radius = 0.4F,
                                                              .friction = 0.2F,
                                                              .oneWay = true});
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.RigidBody2D]"), std::string::npos) << *text;
    EXPECT_NE(text->find("\"capsule\""), std::string::npos) << *text;

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(m_scene.idOf(entity));
    ASSERT_TRUE(found);
    const RigidBody2D& body = copy.registry().get<RigidBody2D>(*found);
    EXPECT_EQ(body.motion, MotionType::Kinematic);
    EXPECT_FLOAT_EQ(body.mass, 3.0F);
    EXPECT_TRUE(body.fixedRotation);
    const Collider2D& collider = copy.registry().get<Collider2D>(*found);
    EXPECT_EQ(collider.shape, ColliderShape2D::Capsule);
    EXPECT_FLOAT_EQ(collider.offsetY, 0.5F);
    EXPECT_FLOAT_EQ(collider.height, 1.8F);
    EXPECT_FLOAT_EQ(collider.radius, 0.4F);
    EXPECT_FLOAT_EQ(collider.friction, 0.2F);
    EXPECT_TRUE(collider.oneWay);
}
