/// @file
/// @brief Tests for PhysicsScene and the physics components: bodies built from RigidBody and Collider by Unity's
///        rules, stepped with the scene, and the components in scene files. Skipped in a build without physics.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <memory>
#include <memory_resource>
#include <optional>
#include <utility>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Physics;
using Math::Vec3;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A scene with its hierarchy, the physics components registered, a world, and a PhysicsScene over them.
class PhysicsSceneTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!physicsAvailable())
        {
            GTEST_SKIP() << "this build has no physics";
        }
        Scene::registerSceneComponents(m_components);
        registerPhysicsComponents(m_components);
        m_components.registerAll(m_scene);
        Result<std::unique_ptr<PhysicsWorld>> world =
            PhysicsWorld::create({.library = m_library, .jobs = m_jobs, .log = m_log}, {});
        ASSERT_TRUE(world) << world.error().message;
        m_world = std::move(*world);
        m_physics = std::make_unique<PhysicsScene>(
            PhysicsSceneDeps{.scene = m_scene,
                             .transforms = m_transforms,
                             .world = *m_world,
                             .meshes = m_meshes,
                             .meshOf = [this](const Scene::Scene&, entt::entity entity) -> std::optional<AssetId>
                             {
                                 const auto found = m_meshOf.find(entity);
                                 return found != m_meshOf.end() ? std::optional<AssetId>{found->second} : std::nullopt;
                             },
                             .log = m_log,
                             .heightMapOf = [this](AssetId texture) -> std::optional<HeightMap>
                             {
                                 for (const auto& [id, map] : m_heightMaps)
                                 {
                                     if (id == texture)
                                     {
                                         return map;
                                     }
                                 }
                                 return std::nullopt;
                             }});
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

    /// @brief A static floor whose top is at y = 0: a Collider without a RigidBody.
    entt::entity addFloor()
    {
        const entt::entity floor = make("Floor", {.position = {0.0F, -0.5F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
        m_scene.registry().emplace<Collider>(floor, Collider{.size = {40.0F, 1.0F, 40.0F}});
        return floor;
    }

    /// @brief Steps `seconds` at 60 Hz.
    void run(float seconds)
    {
        for (int i = 0; i < static_cast<int>(seconds / c_step + 0.5F); ++i)
        {
            m_physics->step(c_step);
        }
    }

    /// @brief An entity's world position.
    Vec3 worldPosition(entt::entity entity)
    {
        const Math::Mat4& m = m_scene.registry().get<Scene::WorldTransform>(entity).matrix;
        return {m._41, m._42, m._43};
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    PhysicsLibrary m_library{m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    CollisionMeshes m_meshes;
    std::map<entt::entity, AssetId> m_meshOf;
    std::vector<std::pair<AssetId, HeightMap>> m_heightMaps; ///< What heightMapOf finds.
    std::unique_ptr<PhysicsWorld> m_world;
    std::unique_ptr<PhysicsScene> m_physics;
};
} // namespace

// T2: a Collider alone is static scenery; a RigidBody with a Collider falls onto it and rests there, and its
// LocalTransform follows.
TEST_F(PhysicsSceneTest, StaticAndDynamic)
{
    const entt::entity floor = addFloor();
    const entt::entity box = make("Box", {.position = {0.0F, 5.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(box);
    m_scene.registry().emplace<Collider>(box);
    EXPECT_TRUE(m_physics->build().empty());
    EXPECT_EQ(m_physics->bodyCount(), 2U);
    ASSERT_TRUE(m_physics->bodyOf(floor));
    ASSERT_TRUE(m_physics->bodyOf(box));
    run(3.0F);
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(box).value.position.y, 0.5F, 0.03F) << "on the floor";
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(floor).value.position.y, -0.5F, 1e-6F) << "static";

    // A RigidBody without any Collider is skipped with a reason.
    m_scene.registry().emplace<RigidBody>(make("Empty"));
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("no Collider"), std::string::npos) << warnings[0];
}

// #343 T7: entities made while the world runs get bodies through add(), next to the ones already there, and destroyed
//          ones take theirs with them: a box falls through where the ground was.
TEST_F(PhysicsSceneTest, EntitiesComeAndGo)
{
    const entt::entity ground = addFloor();
    EXPECT_TRUE(m_physics->build().empty());
    run(0.1F);
    const entt::entity box = make("Box", {.position = {3.0F, 5.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(box);
    m_scene.registry().emplace<Collider>(box, Collider{});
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
    const entt::entity ship = make("Ship", {.position = {0.0F, 2.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(ship);
    m_scene.registry().emplace<Collider>(ship);
    const std::vector<entt::entity> ships{ship};
    m_transforms.placeNew(ships);
    EXPECT_TRUE(m_physics->add(ships).empty());
    const entt::entity pod = make("Pod", {}, ship);
    m_scene.registry().emplace<Collider>(pod);
    const std::vector<entt::entity> pods{pod};
    m_transforms.placeNew(pods);
    const std::vector<std::string> warnings = m_physics->add(pods);
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Pod"), std::string::npos) << warnings[0];
}

// T3: a RigidBody's children's Colliders make one compound body; the children move with it.
TEST_F(PhysicsSceneTest, CompoundFromChildren)
{
    addFloor();
    const entt::entity chair = make("Chair", {.position = {0.0F, 3.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(chair);
    const entt::entity left =
        make("Left", {.position = {-1.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}}, chair);
    const entt::entity right =
        make("Right", {.position = {1.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}}, chair);
    m_scene.registry().emplace<Collider>(left, Collider{.size = {0.5F, 0.5F, 0.5F}});
    m_scene.registry().emplace<Collider>(right, Collider{.size = {0.5F, 0.5F, 0.5F}});
    EXPECT_TRUE(m_physics->build().empty());
    EXPECT_EQ(m_physics->bodyCount(), 2U) << "the floor and one chair";
    EXPECT_FALSE(m_physics->bodyOf(left)) << "a child Collider is part of its RigidBody's body";
    run(3.0F);
    EXPECT_NEAR(worldPosition(chair).y, 0.25F, 0.03F) << "resting on its two boxes";
    EXPECT_NEAR(worldPosition(left).x, -1.0F, 0.02F) << "the children kept their places";
    EXPECT_NEAR(worldPosition(right).y, 0.25F, 0.03F);

    // A child Collider that can't be used (a mesh nothing shows) is left out with a reason; the body keeps the rest.
    m_scene.registry().emplace<Collider>(make("Broken", {}, chair), Collider{.shape = ColliderShape::Mesh});
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Broken"), std::string::npos) << warnings[0];
    EXPECT_TRUE(m_physics->bodyOf(chair)) << "still a body, from its two boxes";
}

// T4: an entity's world scale scales its Collider, and the centre offset moves the shape.
TEST_F(PhysicsSceneTest, ScaleAndOffset)
{
    const entt::entity wide = make("Wide", {.position = {}, .rotation = {}, .scale = {4.0F, 1.0F, 4.0F}});
    m_scene.registry().emplace<Collider>(wide); // a 1 m box, 4 m wide by scale
    const entt::entity moved = make("Moved", {.position = {}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    m_scene.registry().emplace<Collider>(moved, Collider{.center = {0.0F, 0.0F, 10.0F}});
    EXPECT_TRUE(m_physics->build().empty());
    const Vec3 down{0.0F, -10.0F, 0.0F};
    EXPECT_TRUE(m_world->castRay(Vec3{1.9F, 5.0F, 0.0F}, down)) << "inside the scaled box";
    EXPECT_FALSE(m_world->castRay(Vec3{2.1F, 5.0F, 0.0F}, down)) << "outside it";
    const std::optional<RayHit> offset = m_world->castRay(Vec3{0.0F, 5.0F, 10.0F}, down);
    ASSERT_TRUE(offset) << "the shape is 10 m along Z from its entity";
    EXPECT_EQ(offset->userData, static_cast<std::uint64_t>(entt::to_integral(moved)));
}

// T5: a mesh Collider uses the entity's mesh: triangles on static scenery, a convex hull on a RigidBody.
TEST_F(PhysicsSceneTest, MeshColliders)
{
    const AssetId quad = m_ids.next<IdKind::Asset>();
    m_meshes.add(quad, CollisionMesh{.positions = {{-10, 0, -10}, {-10, 0, 10}, {10, 0, 10}, {10, 0, -10}},
                                     .indices = {0, 1, 2, 0, 2, 3}});
    const entt::entity ground = make("Ground");
    m_scene.registry().emplace<Collider>(ground, Collider{.shape = ColliderShape::Mesh});
    m_meshOf[ground] = quad;

    const AssetId rock = m_ids.next<IdKind::Asset>();
    m_meshes.add(rock, CollisionMesh{.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, .indices = {0, 1, 2}});
    const entt::entity thrown = make("Rock", {.position = {3.0F, 4.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(thrown);
    m_scene.registry().emplace<Collider>(thrown, Collider{.shape = ColliderShape::Mesh});
    m_meshOf[thrown] = rock;

    const entt::entity ball = make("Ball", {.position = {0.0F, 3.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(ball);
    m_scene.registry().emplace<Collider>(ball, Collider{.shape = ColliderShape::Sphere, .radius = 0.25F});

    EXPECT_TRUE(m_physics->build().empty());
    EXPECT_EQ(m_physics->bodyCount(), 3U);
    run(3.0F);
    EXPECT_NEAR(worldPosition(ball).y, 0.25F, 0.03F) << "the ball rests on the mesh's triangles";
    EXPECT_GT(worldPosition(thrown).y, -0.1F) << "the hull landed on it too";
    EXPECT_LT(worldPosition(thrown).y, 1.0F);

    // A mesh Collider whose entity shows no known mesh is skipped with a reason.
    m_scene.registry().emplace<Collider>(make("Unknown"), Collider{.shape = ColliderShape::Mesh});
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("mesh"), std::string::npos) << warnings[0];
}

// T6: a kinematic body goes where its transform is moved, and pushes a dynamic body out of the way.
TEST_F(PhysicsSceneTest, KinematicFollowsTransform)
{
    const entt::entity pusher = make("Pusher");
    m_scene.registry().emplace<RigidBody>(pusher, RigidBody{.motion = MotionType::Kinematic});
    m_scene.registry().emplace<Collider>(pusher);
    const entt::entity pushed = make("Pushed", {.position = {1.5F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(pushed, RigidBody{.gravityScale = 0.0F});
    m_scene.registry().emplace<Collider>(pushed);
    EXPECT_TRUE(m_physics->build().empty());
    for (int i = 1; i <= 60; ++i)
    {
        m_transforms.setLocal(
            pusher, {.position = {static_cast<float>(i) * 0.05F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
        m_physics->step(c_step);
    }
    EXPECT_NEAR(m_world->position(*m_physics->bodyOf(pusher)).x, 3.0F, 1e-3F) << "the body followed its transform";
    EXPECT_GT(worldPosition(pushed).x, 3.9F) << "pushed ahead of the pusher (its centre ≥ 1 m in front)";
}

// T7: RigidBody and Collider survive a scene file round trip.
TEST_F(PhysicsSceneTest, ComponentsRoundTrip)
{
    const entt::entity entity = make("Crate");
    m_scene.registry().emplace<RigidBody>(
        entity, RigidBody{.motion = MotionType::Kinematic, .mass = 12.5F, .gravityScale = 0.5F, .continuous = true});
    m_scene.registry().emplace<Collider>(entity, Collider{.shape = ColliderShape::Capsule,
                                                          .center = {0.0F, 1.0F, 0.0F},
                                                          .radius = 0.3F,
                                                          .height = 1.8F,
                                                          .friction = 0.8F,
                                                          .sensor = true});
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.RigidBody]"), std::string::npos) << *text;
    EXPECT_NE(text->find("capsule"), std::string::npos) << *text;

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(m_scene.idOf(entity));
    ASSERT_TRUE(found);
    const RigidBody& body = copy.registry().get<RigidBody>(*found);
    EXPECT_EQ(body.motion, MotionType::Kinematic);
    EXPECT_FLOAT_EQ(body.mass, 12.5F);
    EXPECT_FLOAT_EQ(body.gravityScale, 0.5F);
    EXPECT_TRUE(body.continuous);
    const Collider& collider = copy.registry().get<Collider>(*found);
    EXPECT_EQ(collider.shape, ColliderShape::Capsule);
    EXPECT_FLOAT_EQ(collider.center.y, 1.0F);
    EXPECT_FLOAT_EQ(collider.height, 1.8F);
    EXPECT_FLOAT_EQ(collider.friction, 0.8F);
    EXPECT_TRUE(collider.sensor);
}

// T5 (#248): Joint components hold bodies to the world and to each other, a CharacterController walks and jumps
// from setCharacterInput(), its LocalTransform follows, and both components round-trip through scene files.
TEST_F(PhysicsSceneTest, CharacterAndJointComponents)
{
    addFloor();
    const entt::entity held = make("Held", {.position = {5.0F, 3.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(held);
    m_scene.registry().emplace<Collider>(held);
    m_scene.registry().emplace<Joint>(held, Joint{.type = JointType::Fixed});
    const entt::entity chained = make("Chained", {.position = {6.5F, 3.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(chained);
    m_scene.registry().emplace<Collider>(chained);
    m_scene.registry().emplace<Joint>(chained, Joint{.type = JointType::Hinge,
                                                     .connected = held,
                                                     .anchor = {-0.75F, 0.0F, 0.0F},
                                                     .limited = true,
                                                     .minLimit = -10.0F,
                                                     .maxLimit = 10.0F});
    const entt::entity loose = make("Loose");
    m_scene.registry().emplace<Joint>(loose);
    const entt::entity player = make("Player");
    m_scene.registry().emplace<CharacterController>(player, CharacterController{.playerInput = true});

    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Loose: its Joint needs a body"), std::string::npos) << warnings[0];
    EXPECT_EQ(m_physics->jointCount(), 2U);
    EXPECT_EQ(m_physics->characterCount(), 1U);
    ASSERT_TRUE(m_physics->characterOf(player));
    EXPECT_FALSE(m_physics->characterOf(held));

    m_physics->setCharacterInput(player, Vec3{1.0F, 0.0F, 0.0F}, false);
    run(1.0F);
    EXPECT_NEAR(worldPosition(held).y, 3.0F, 0.02F) << "fixed to the world";
    EXPECT_NEAR(worldPosition(chained).y, 3.0F, 0.1F) << "hinged to the held box, ±10°";
    const Math::Transform& walked = m_scene.registry().get<Scene::LocalTransform>(player).value;
    EXPECT_NEAR(walked.position.x, 4.0F, 0.3F) << "1 s at its 4 m/s";
    EXPECT_NEAR(walked.position.y, 0.0F, 0.05F);

    m_physics->setCharacterInput(player, Vec3{}, true);
    run(0.3F);
    EXPECT_GT(m_scene.registry().get<Scene::LocalTransform>(player).value.position.y, 0.6F) << "jumped";
    run(1.5F);
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(player).value.position.y, 0.0F, 0.05F) << "landed once";
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(player).value.position.x, 4.0F, 0.3F) << "stood still";

    // Scene files.
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.Joint]"), std::string::npos) << *text;
    EXPECT_NE(text->find("[entity.CharacterController]"), std::string::npos) << *text;
    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> copiedChained = copy.find(m_scene.idOf(chained));
    const std::optional<entt::entity> copiedHeld = copy.find(m_scene.idOf(held));
    const std::optional<entt::entity> copiedPlayer = copy.find(m_scene.idOf(player));
    ASSERT_TRUE(copiedChained && copiedHeld && copiedPlayer);
    const Joint& joint = copy.registry().get<Joint>(*copiedChained);
    EXPECT_EQ(joint.type, JointType::Hinge);
    EXPECT_EQ(joint.connected, *copiedHeld) << "the connected entity found again by its id";
    EXPECT_FLOAT_EQ(joint.anchor.x, -0.75F);
    EXPECT_TRUE(joint.limited);
    EXPECT_FLOAT_EQ(joint.maxLimit, 10.0F);
    EXPECT_TRUE(copy.registry().get<CharacterController>(*copiedPlayer).playerInput);
}

// T6 (#248): a picture becomes a height map, and a height-field Collider made from one is static terrain of its
// size; a missing picture or a height field under a RigidBody is skipped with a reason.
TEST_F(PhysicsSceneTest, HeightFieldFromTexture)
{
    Assets::Image picture{.width = 4, .height = 4, .pixels = std::vector<std::byte>(4 * 4 * 4)};
    for (std::size_t texel = 0; texel < 16; ++texel)
    {
        picture.pixels[texel * 4] = static_cast<std::byte>((texel % 4) * 85); // red rises along X: 0, 85, 170, 255
    }
    const HeightMap map = heightMapFromImage(picture);
    ASSERT_EQ(map.sampleCount, 4U);
    ASSERT_EQ(map.heights.size(), 16U);
    EXPECT_FLOAT_EQ(map.heights[0], 0.0F);
    EXPECT_NEAR(map.heights[1], 1.0F / 3.0F, 1e-6F);
    EXPECT_FLOAT_EQ(map.heights[15], 1.0F);
    Assets::Image wide{.width = 16, .height = 8, .pixels = std::vector<std::byte>(16 * 8 * 4)};
    EXPECT_EQ(heightMapFromImage(wide, 5).sampleCount, 5U) << "capped, and square";
    EXPECT_EQ(heightMapFromImage(Assets::Image{}).sampleCount, 0U);

    const AssetId texture = m_ids.next<IdKind::Asset>();
    m_heightMaps.emplace_back(texture, map);
    const entt::entity terrain = make("Terrain");
    m_scene.registry().emplace<Collider>(
        terrain, Collider{.shape = ColliderShape::HeightField, .size = {6.0F, 3.0F, 6.0F}, .heightMap = texture});
    const entt::entity missing = make("Missing", {.position = {50.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<Collider>(
        missing, Collider{.shape = ColliderShape::HeightField, .heightMap = m_ids.next<IdKind::Asset>()});
    const entt::entity body = make("Body", {.position = {-50.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}});
    m_scene.registry().emplace<RigidBody>(body);
    m_scene.registry().emplace<Collider>(body, Collider{.shape = ColliderShape::HeightField, .heightMap = texture});

    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 3U) << "Missing, and Body twice: its height field, then no usable Collider";
    ASSERT_TRUE(m_physics->bodyOf(terrain));
    // 6 m square centred on the entity, 3 m high at white: x = -3 is height 0, x = 3 is height 3.
    for (const float x : {-2.0F, 0.0F, 2.0F})
    {
        const std::optional<RayHit> hit = m_world->castRay(Vec3{x, 10.0F, 0.5F}, Vec3{0.0F, -20.0F, 0.0F});
        ASSERT_TRUE(hit) << x;
        EXPECT_NEAR(hit->point.y, (x + 3.0F) * 0.5F, 0.02F) << x;
    }
    EXPECT_FALSE(m_world->castRay(Vec3{4.0F, 10.0F, 0.0F}, Vec3{0.0F, -20.0F, 0.0F})) << "off its edge";
}

// #362 T3: a body is in the layer of the nearest PhysicsLayer at or above it; an unknown name is said and counts as
//          Default. teleport() takes a dynamic body along.
TEST_F(PhysicsSceneTest, BodiesTakeTheirLayer)
{
    const Result<Physics::CollisionLayers> layers =
        Physics::CollisionLayers::create({{.name = "Ships", .ignores = {"Ghosts"}}, {.name = "Ghosts", .ignores = {}}});
    ASSERT_TRUE(layers);
    m_physics.reset(); // the world is made anew, with the layers
    Result<std::unique_ptr<PhysicsWorld>> world =
        PhysicsWorld::create({.library = m_library, .jobs = m_jobs, .log = m_log},
                             {.layerCount = layers->count(), .layerMasks = layers->masks()});
    ASSERT_TRUE(world) << world.error().message;
    m_world = std::move(*world);
    m_physics = std::make_unique<PhysicsScene>(PhysicsSceneDeps{.scene = m_scene,
                                                                .transforms = m_transforms,
                                                                .world = *m_world,
                                                                .meshes = m_meshes,
                                                                .meshOf = {},
                                                                .log = m_log,
                                                                .layers = &*layers});

    const auto place = [this](std::string_view name, float x, entt::entity parent = entt::null)
    {
        const entt::entity entity =
            make(name, {.position = {x, 0.0F, 0.0F}, .rotation = {}, .scale = {1, 1, 1}}, parent);
        m_scene.registry().emplace<Collider>(entity);
        return entity;
    };
    const entt::entity ship = place("Ship", 0.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(ship, Physics::PhysicsLayer{.layer = "Ships"});
    place("Turret", 10.0F, ship); // the ship's layer
    const entt::entity ghost = place("Ghost", 20.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(ghost, Physics::PhysicsLayer{.layer = "Ghosts"});
    m_scene.registry().emplace<RigidBody>(ghost, RigidBody{.gravityScale = 0.0F});
    place("Rock", 30.0F);
    const entt::entity lost = place("Lost", 40.0F);
    m_scene.registry().emplace<Physics::PhysicsLayer>(lost, Physics::PhysicsLayer{.layer = "Nowhere"});
    m_transforms.update();
    const std::vector<std::string> warnings = m_physics->build();
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].find("Nowhere"), std::string::npos) << warnings[0];

    const auto hits = [this](float x, std::uint32_t layer)
    {
        return m_world->castRay({x, 5.0F, 0.0F}, {0.0F, -10.0F, 0.0F}, {.layerMask = 1U << layer}).has_value();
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
    m_physics->teleport(ghost, {0.2F, 0.0F, 0.0F}, Math::Quat{});
    run(0.5F);
    EXPECT_NEAR(worldPosition(ghost).x, 0.2F, 1e-3F);
}
