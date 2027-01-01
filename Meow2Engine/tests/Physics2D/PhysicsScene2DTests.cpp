/// @file
/// @brief Tests for PhysicsScene2D and the 2D physics components: bodies built from RigidBody2D and Collider2D by
///        Unity's rules, stepped with the scene, and the components in scene files. Skipped without 2D physics.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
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

// #343 T7: entities made while the world runs get bodies through add(), next to the ones already there, and destroyed
//          ones take theirs with them: a box falls through where the ground was.
TEST_F(PhysicsScene2DTest, EntitiesComeAndGo)
{
    const entt::entity ground = addGround();
    EXPECT_TRUE(m_physics->build().empty());
    run(0.1F);
    const entt::entity box = make("Box", at(3.0F, 5.0F));
    m_scene.registry().emplace<RigidBody2D>(box);
    m_scene.registry().emplace<Collider2D>(box, Collider2D{.width = 1.0F, .height = 1.0F});
    const std::vector<entt::entity> added{box};
    m_transforms.placeNew(added);
    EXPECT_NEAR(worldPosition(box).x, 3.0F, 1e-6F) << "in place before the next update";
    EXPECT_TRUE(m_physics->add(added).empty());
    EXPECT_EQ(m_physics->bodyCount(), 2U);
    ASSERT_TRUE(m_physics->bodyOf(box));
    run(3.0F);
    EXPECT_NEAR(worldPosition(box).y, 0.5F, 0.03F) << "landed on the ground made before it";
    EXPECT_NEAR(worldPosition(box).x, 3.0F, 0.03F);

    m_scene.destroy(ground);
    run(0.5F);
    EXPECT_EQ(m_physics->bodyCount(), 1U);
    EXPECT_FALSE(m_physics->bodyOf(ground));
    EXPECT_LT(worldPosition(box).y, 0.3F) << "nothing invisible left to stand on";
    m_scene.destroy(box);
    run(0.1F);
    EXPECT_EQ(m_physics->bodyCount(), 0U);

    // A collider under a body that has its shapes already is skipped with a reason.
    const entt::entity ship = make("Ship", at(0.0F, 2.0F));
    m_scene.registry().emplace<RigidBody2D>(ship);
    m_scene.registry().emplace<Collider2D>(ship);
    const std::vector<entt::entity> ships{ship};
    m_transforms.placeNew(ships);
    EXPECT_TRUE(m_physics->add(ships).empty());
    const entt::entity pod = make("Pod", {}, ship);
    m_scene.registry().emplace<Collider2D>(pod);
    const std::vector<entt::entity> pods{pod};
    m_transforms.placeNew(pods);
    const std::vector<std::string> warnings = m_physics->add(pods);
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Pod"), std::string::npos) << warnings[0];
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

// #270 T10: Joint2D components become joints: a lamp hangs from a static beam on a rod, a sign swings from the world
//           on a hinge; a joint on an entity without a body, or connected to one without a body, warns and is skipped.
TEST_F(PhysicsScene2DTest, BuildsJointsFromComponents)
{
    const entt::entity beam = make("Beam", at(0.0F, 6.0F));
    m_scene.registry().emplace<Collider2D>(beam, Collider2D{.width = 4.0F, .height = 0.2F});
    const entt::entity lamp = make("Lamp", at(0.0F, 4.0F));
    m_scene.registry().emplace<RigidBody2D>(lamp);
    m_scene.registry().emplace<Collider2D>(lamp, Collider2D{.shape = ColliderShape2D::Circle, .radius = 0.2F});
    // A rod from the lamp's centre to the beam's centre, 2 m (no max given: as long as they're apart at Play).
    m_scene.registry().emplace<Joint2D>(lamp, Joint2D{.type = JointType::Distance, .connected = beam});

    const entt::entity sign = make("Sign", at(5.0F, 4.0F));
    m_scene.registry().emplace<RigidBody2D>(sign);
    m_scene.registry().emplace<Collider2D>(sign, Collider2D{.width = 1.0F, .height = 0.5F});
    // Hinged to the world at its top-left corner, local (-0.5, 0.25), within ±30°.
    m_scene.registry().emplace<Joint2D>(sign, Joint2D{.type = JointType::Hinge,
                                                      .anchorX = -0.5F,
                                                      .anchorY = 0.25F,
                                                      .limited = true,
                                                      .minLimit = -30.0F,
                                                      .maxLimit = 30.0F});

    const entt::entity loose = make("Loose", at(-5.0F, 4.0F));
    m_scene.registry().emplace<Joint2D>(loose);
    const entt::entity empty = make("Empty", at(-8.0F, 4.0F));
    const entt::entity tied = make("Tied", at(-8.0F, 3.0F));
    m_scene.registry().emplace<RigidBody2D>(tied);
    m_scene.registry().emplace<Collider2D>(tied);
    m_scene.registry().emplace<Joint2D>(tied, Joint2D{.connected = empty});

    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 2U);
    EXPECT_TRUE(std::ranges::any_of(warnings, [](const std::string& w) { return w.starts_with("Loose:"); }));
    EXPECT_TRUE(std::ranges::any_of(warnings, [](const std::string& w) { return w.starts_with("Tied:"); }));
    EXPECT_EQ(m_physics->jointCount(), 2U);

    m_world->setLinearVelocity(*m_physics->bodyOf(lamp), Math::Vec2{3.0F, 0.0F});
    run(2.0F);
    const Vec3 lampAt = worldPosition(lamp);
    EXPECT_NEAR(std::hypot(lampAt.x, lampAt.y - 6.0F), 2.0F, 0.02F) << "swinging on its 2 m rod";
    EXPECT_GT(std::abs(lampAt.x), 0.05F) << "it was pushed: it swings";

    const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(sign).matrix;
    const float angle = std::atan2(m._12, m._11);
    EXPECT_NEAR(angle, -30.0F * std::numbers::pi_v<float> / 180.0F, 0.05F) << "hanging at its limit";
    const Vec3 signAt = worldPosition(sign);
    const float hingeX = signAt.x + (-0.5F * m._11) + (0.25F * m._21);
    const float hingeY = signAt.y + (-0.5F * m._12) + (0.25F * m._22);
    EXPECT_NEAR(hingeX, 4.5F, 0.02F) << "its corner stays on the hinge";
    EXPECT_NEAR(hingeY, 4.25F, 0.02F);
    EXPECT_LT(worldPosition(tied).y, -5.0F) << "its joint skipped: it fell freely";
}

// #270 T11: a CharacterController2D falls onto a static Collider2D, walks with setCharacterInput, jumps, and its
//           entity follows its feet.
TEST_F(PhysicsScene2DTest, CharacterControllerWalksAndJumps)
{
    addGround();
    const entt::entity hero = make("Hero", at(0.0F, 2.0F, 1.5F));
    m_scene.registry().emplace<CharacterController2D>(hero, CharacterController2D{.moveSpeed = 4.0F});
    const entt::entity other = make("Other", at(5.0F, 0.0F));
    ASSERT_TRUE(m_physics->build().empty());
    EXPECT_EQ(m_physics->characterCount(), 1U);
    ASSERT_TRUE(m_physics->characterOf(hero));
    EXPECT_FALSE(m_physics->characterOf(other));

    run(1.5F);
    EXPECT_NEAR(worldPosition(hero).y, 0.0F, 0.02F) << "standing: its feet, the entity's origin, on the ground";
    EXPECT_EQ(m_world->characterGround(*m_physics->characterOf(hero)), GroundState::OnGround);
    EXPECT_FLOAT_EQ(worldPosition(hero).z, 1.5F) << "its Z kept";

    m_physics->setCharacterInput(hero, 1.0F, false);
    run(0.5F);
    EXPECT_NEAR(worldPosition(hero).x, 2.0F, 0.1F) << "walked at its move speed";
    m_physics->setCharacterInput(hero, 0.0F, true);
    float highest = 0.0F;
    for (int i = 0; i < 60; ++i)
    {
        m_physics->step(c_step);
        highest = std::max(highest, worldPosition(hero).y);
    }
    // 7 m/s with Earth's gravity: 2.5 m.
    EXPECT_NEAR(highest, 2.5F, 0.15F) << "jumped once";
    run(1.0F);
    EXPECT_NEAR(worldPosition(hero).y, 0.0F, 0.02F) << "and landed";
    m_physics->setCharacterInput(other, 1.0F, true); // not a character: ignored
}

// #270 T12: Joint2D and CharacterController2D round-trip through a scene file, the connected entity by its id.
TEST_F(PhysicsScene2DTest, JointAndCharacterComponentsRoundTrip)
{
    const entt::entity anchor = make("Anchor");
    const entt::entity swing = make("Swing");
    m_scene.registry().emplace<Joint2D>(swing, Joint2D{.type = JointType::Slider,
                                                       .connected = anchor,
                                                       .anchorX = 0.5F,
                                                       .anchorY = -0.25F,
                                                       .axisAngle = 90.0F,
                                                       .limited = true,
                                                       .minLimit = -1.0F,
                                                       .maxLimit = 2.0F,
                                                       .connectedAnchorX = 3.0F,
                                                       .connectedAnchorY = 4.0F,
                                                       .collideConnected = true});
    m_scene.registry().emplace<CharacterController2D>(swing, CharacterController2D{.height = 1.2F,
                                                                                   .radius = 0.25F,
                                                                                   .maxSlope = 40.0F,
                                                                                   .stepHeight = 0.1F,
                                                                                   .moveSpeed = 6.0F,
                                                                                   .jumpSpeed = 9.0F,
                                                                                   .playerInput = true});
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.Joint2D]"), std::string::npos) << *text;
    EXPECT_NE(text->find("\"slider\""), std::string::npos) << *text;

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(m_scene.idOf(swing));
    const std::optional<entt::entity> foundAnchor = copy.find(m_scene.idOf(anchor));
    ASSERT_TRUE(found);
    ASSERT_TRUE(foundAnchor);
    const Joint2D& joint = copy.registry().get<Joint2D>(*found);
    EXPECT_EQ(joint.type, JointType::Slider);
    EXPECT_EQ(joint.connected, *foundAnchor) << "the connected entity found again by its id";
    EXPECT_FLOAT_EQ(joint.anchorX, 0.5F);
    EXPECT_FLOAT_EQ(joint.anchorY, -0.25F);
    EXPECT_FLOAT_EQ(joint.axisAngle, 90.0F);
    EXPECT_TRUE(joint.limited);
    EXPECT_FLOAT_EQ(joint.minLimit, -1.0F);
    EXPECT_FLOAT_EQ(joint.maxLimit, 2.0F);
    EXPECT_FLOAT_EQ(joint.connectedAnchorX, 3.0F);
    EXPECT_FLOAT_EQ(joint.connectedAnchorY, 4.0F);
    EXPECT_TRUE(joint.collideConnected);
    const CharacterController2D& controller = copy.registry().get<CharacterController2D>(*found);
    EXPECT_FLOAT_EQ(controller.height, 1.2F);
    EXPECT_FLOAT_EQ(controller.radius, 0.25F);
    EXPECT_FLOAT_EQ(controller.maxSlope, 40.0F);
    EXPECT_FLOAT_EQ(controller.stepHeight, 0.1F);
    EXPECT_FLOAT_EQ(controller.moveSpeed, 6.0F);
    EXPECT_FLOAT_EQ(controller.jumpSpeed, 9.0F);
    EXPECT_TRUE(controller.playerInput);
}

namespace
{
/// @brief A grid from rows of text: '#' solid, anything else empty.
TileGrid gridOf(std::initializer_list<std::string_view> rows)
{
    TileGrid grid{.width = static_cast<std::int32_t>(rows.begin()->size()),
                  .height = static_cast<std::int32_t>(rows.size()),
                  .cellSize = 1.0F,
                  .solid = {}};
    for (const std::string_view row : rows)
    {
        for (const char cell : row)
        {
            grid.solid.push_back(cell == '#' ? 1 : 0);
        }
    }
    return grid;
}

/// @brief A loop's signed area: negative when it turns clockwise (in the world, +Y up).
float signedArea(const std::vector<Math::Vec2>& loop)
{
    float area = 0.0F;
    for (std::size_t i = 0; i < loop.size(); ++i)
    {
        const Math::Vec2& a = loop[i];
        const Math::Vec2& b = loop[(i + 1) % loop.size()];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5F;
}
} // namespace

// #258 T3: tile outlines: one loop around a run of cells with straight edges merged; an L has six corners; a ring has
// its outside clockwise and its hole counter-clockwise; cells touching only at a corner are separate loops.
TEST(TileOutlines, Shapes)
{
    EXPECT_TRUE(tileOutlines(gridOf({"...", "..."})).empty());

    const auto run = tileOutlines(gridOf({"####"}));
    ASSERT_EQ(run.size(), 1U);
    EXPECT_EQ(run[0].size(), 4U) << "one row of four: a rectangle, the inner corners merged";
    EXPECT_FLOAT_EQ(signedArea(run[0]), -4.0F) << "clockwise, four cells";

    const auto ell = tileOutlines(gridOf({"#.", "##"}));
    ASSERT_EQ(ell.size(), 1U);
    EXPECT_EQ(ell[0].size(), 6U);
    EXPECT_FLOAT_EQ(signedArea(ell[0]), -3.0F);
    // The top-left corner of the map is at the origin, rows going down.
    float lowest = 0.0F;
    for (const Math::Vec2& point : ell[0])
    {
        lowest = std::min(lowest, point.y);
    }
    EXPECT_FLOAT_EQ(lowest, -2.0F);

    const auto ring = tileOutlines(gridOf({"###", "#.#", "###"}));
    ASSERT_EQ(ring.size(), 2U);
    const float a = signedArea(ring[0]);
    const float b = signedArea(ring[1]);
    EXPECT_FLOAT_EQ(std::min(a, b), -9.0F) << "the outside, clockwise";
    EXPECT_FLOAT_EQ(std::max(a, b), 1.0F) << "the hole, counter-clockwise";

    const auto diagonal = tileOutlines(gridOf({"#.", ".#"}));
    ASSERT_EQ(diagonal.size(), 2U);
    EXPECT_EQ(diagonal[0].size(), 4U);
    EXPECT_EQ(diagonal[1].size(), 4U);
}

// #258 T4: a tilemap collider outlines its grid (one body per loop) and a box rests on it; a polygon falls and lands;
// a chain holds it; a chain under a RigidBody2D is refused with a warning.
TEST_F(PhysicsScene2DTest, TilemapPolygonAndChain)
{
    // A floor of tiles: the bottom row of a 6 × 3 map whose top-left corner is at (−3, 0), so its top is at y = −2.
    const entt::entity tiles = make("Tiles", at(-3.0F, 0.0F));
    m_scene.registry().emplace<Collider2D>(tiles, Collider2D{.shape = ColliderShape2D::Tilemap});
    const TileGrid grid = gridOf({"......", "#....#", "######"});
    m_physics = std::make_unique<PhysicsScene2D>(PhysicsScene2DDeps{
        .scene = m_scene,
        .transforms = m_transforms,
        .world = *m_world,
        .log = m_log,
        .tilesOf = [&grid, tiles](const Scene::Scene&, entt::entity entity) -> std::optional<TileGrid>
        {
            return entity == tiles ? std::optional{grid} : std::nullopt;
        }});
    const entt::entity box = make("Box", at(0.0F, 2.0F));
    m_scene.registry().emplace<RigidBody2D>(box, RigidBody2D{.fixedRotation = true});
    m_scene.registry().emplace<Collider2D>(box, Collider2D{.width = 1.0F, .height = 1.0F});
    // A triangle, point up, at x = 10 over a chain floor at y = 0.
    const entt::entity triangle = make("Triangle", at(10.0F, 3.0F));
    m_scene.registry().emplace<RigidBody2D>(triangle);
    m_scene.registry().emplace<Collider2D>(
        triangle, Collider2D{.shape = ColliderShape2D::Polygon, .points = {-0.5F, 0.0F, 0.5F, 0.0F, 0.0F, 0.8F}});
    const entt::entity floor = make("Floor", at(10.0F, 0.0F));
    m_scene.registry().emplace<Collider2D>(
        floor, Collider2D{.shape = ColliderShape2D::Chain, .points = {-5.0F, 0.0F, 0.0F, 0.0F, 5.0F, 0.0F}});
    const entt::entity bad = make("Moving chain", at(20.0F, 0.0F));
    m_scene.registry().emplace<RigidBody2D>(bad);
    m_scene.registry().emplace<Collider2D>(
        bad, Collider2D{.shape = ColliderShape2D::Chain, .points = {0.0F, 0.0F, 1.0F, 0.0F}});

    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 2U) << "the moving chain's collider, and its body without a usable one";
    EXPECT_NE(warnings[0].find("static scenery"), std::string::npos) << warnings[0];
    EXPECT_EQ(m_physics->bodyCount(), 4U) << "one tile outline, the box, the triangle, the chain floor";

    run(3.0F);
    EXPECT_NEAR(worldPosition(box).y, -1.5F, 0.02F) << "on the tiles' top (y = −2), between the two raised ends";
    EXPECT_NEAR(worldPosition(triangle).y, 0.0F, 0.03F) << "its base on the chain";
}

// #362 T4: a body is in the layer of the nearest PhysicsLayer at or above it; an unknown name is said and counts as
//          Default. teleport() takes a dynamic body along.
TEST_F(PhysicsScene2DTest, BodiesTakeTheirLayer)
{
    const Result<Physics::CollisionLayers> layers =
        Physics::CollisionLayers::create({{.name = "Ships", .ignores = {"Ghosts"}}, {.name = "Ghosts", .ignores = {}}});
    ASSERT_TRUE(layers);
    m_physics.reset(); // the world is made anew, with the layers
    Result<std::unique_ptr<PhysicsWorld2D>> world =
        PhysicsWorld2D::create({.library = m_library, .jobs = m_jobs, .log = m_log},
                               {.layerCount = layers->count(), .layerMasks = layers->masks()});
    ASSERT_TRUE(world) << world.error().message;
    m_world = std::move(*world);
    m_physics = std::make_unique<PhysicsScene2D>(PhysicsScene2DDeps{
        .scene = m_scene, .transforms = m_transforms, .world = *m_world, .log = m_log, .layers = &*layers});

    const auto place = [this](std::string_view name, float x, entt::entity parent = entt::null)
    {
        const entt::entity entity =
            make(name, {.position = {x, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}}, parent);
        m_scene.registry().emplace<Collider2D>(entity);
        return entity;
    };
    const entt::entity ship = place("Ship", 0.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(ship, Physics::PhysicsLayer{.layer = "Ships"});
    place("Turret", 10.0F, ship); // the ship's layer
    const entt::entity ghost = place("Ghost", 20.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(ghost, Physics::PhysicsLayer{.layer = "Ghosts"});
    m_scene.registry().emplace<RigidBody2D>(ghost, RigidBody2D{.gravityScale = 0.0F});
    place("Rock", 30.0F);
    const entt::entity lost = place("Lost", 40.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(lost, Physics::PhysicsLayer{.layer = "Nowhere"});
    m_transforms.update();
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Nowhere"), std::string::npos) << warnings[0];

    const auto hits = [this](float x, std::uint32_t layer)
    {
        return m_world->castRay({x, 5.0F}, {0.0F, -10.0F}, {.layerMask = 1U << layer}).has_value();
    };
    EXPECT_TRUE(hits(0.0F, 1));
    EXPECT_FALSE(hits(0.0F, 0));
    EXPECT_TRUE(hits(10.0F, 1)) << "under the ship";
    EXPECT_TRUE(hits(20.0F, 2));
    EXPECT_TRUE(hits(30.0F, 0));
    EXPECT_TRUE(hits(40.0F, 0)) << "no such layer: Default";

    // The ghost is put inside the ship, and stays there: the two layers pass through each other.
    m_scene.registry().get<Scene::LocalTransform>(ghost).value.position = {0.2F, 0.0F, 0.0F};
    m_transforms.markDirty(ghost);
    m_physics->teleport(ghost, {0.2F, 0.0F}, 0.0F);
    run(0.5F);
    EXPECT_NEAR(worldPosition(ghost).x, 0.2F, 1e-3F);
}
