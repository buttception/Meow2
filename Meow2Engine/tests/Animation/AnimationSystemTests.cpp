/// @file
/// @brief Animators playing clips on entities, and the joint matrices of skinned meshes.

#include "Assets/SkinnedBar.h"

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory_resource>
#include <vector>

namespace Meow2::Animation
{
namespace
{
namespace fs = std::filesystem;

/// The bar of SkinnedBar.h with an entity per node under "Model".
class AnimationSystemTest : public ::testing::Test
{
protected:
    AnimationSystemTest()
        : m_logSystem({.appName = "Test", .directory = {}, .console = true})
        , m_log(m_logSystem.createLogger("Animation"))
        , m_jobs({.threadCount = 2}, m_log)
        , m_scene(m_ids, *std::pmr::new_delete_resource())
        , m_hierarchy(m_scene, m_jobs)
        , m_system(m_scene, m_hierarchy, m_library, m_jobs)
    {
    }

    void SetUp() override
    {
        const fs::path folder =
            fs::temp_directory_path() / std::format("meow2-animation-{}-{}", c_configName,
                                                    ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::create_directories(folder);
        {
            std::ofstream file{folder / "bar.gltf", std::ios::binary};
            file << Assets::Testing::skinnedBarGltf();
        }
        FileSystem::FileSystem files{m_log};
        ASSERT_TRUE(files.mountDirectory("test", folder).has_value());
        Result<Assets::ImportedModel> model = Assets::importGltf(files, "test/bar.gltf", m_log);
        ASSERT_TRUE(model) << model.error().message;
        m_model = std::move(*model);
        std::error_code error;
        fs::remove_all(folder, error);

        m_mesh = AssetId{m_ids.next<IdKind::Asset>()};
        m_bend = AssetId{m_ids.next<IdKind::Asset>()};
        m_grow = AssetId{m_ids.next<IdKind::Asset>()};
        m_library.addModel(m_model, std::array{m_mesh}, std::array{m_bend, m_grow});
        m_root = m_scene.create("Model");
        m_hierarchy.add(m_root);
        for (const Assets::ImportedNode& node : m_model.nodes)
        {
            m_nodes.push_back(m_scene.create(node.name));
            m_hierarchy.add(m_nodes.back(), node.local,
                            node.parent < 0 ? m_root : m_nodes[static_cast<std::size_t>(node.parent)]);
        }
        m_scene.registry().emplace<SkinnedMesh>(m_nodes[0], SkinnedMesh{.root = m_root, .skin = 0, .weights = {0.0F}});
    }

    Animator& animate(AssetId clip)
    {
        return m_scene.registry().emplace_or_replace<Animator>(m_root, Animator{.animation = clip});
    }

    /// How far Top is turned, in degrees.
    float turned()
    {
        const Math::Quat& q = m_scene.registry().get<Scene::LocalTransform>(m_nodes[2]).value.rotation;
        return Math::toDegrees(2.0F * std::atan2(std::hypot(q.x, q.y, q.z), std::abs(q.w)));
    }

    /// The morph weight.
    float weight()
    {
        return m_scene.registry().get<SkinnedMesh>(m_nodes[0]).weights.at(0);
    }

    /// Where a model-space point goes when it follows one joint only.
    Math::Vec3 follow(std::size_t joint, const Math::Vec3& point)
    {
        m_hierarchy.update();
        std::vector<Math::Mat4> matrices;
        m_system.jointMatrices(m_scene.registry().get<SkinnedMesh>(m_nodes[0]), m_library.rigOfMesh(m_mesh), matrices);
        if (joint >= matrices.size())
        {
            ADD_FAILURE() << "no matrix for joint " << joint;
            return {};
        }
        return Math::storeVec3(DirectX::XMVector3TransformCoord(Math::load(point), Math::load(matrices[joint])));
    }

    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    UuidGenerator m_ids;
    Jobs::JobSystem m_jobs;
    AnimationLibrary m_library;
    Scene::Scene m_scene;
    Scene::TransformHierarchy m_hierarchy;
    AnimationSystem m_system;
    Assets::ImportedModel m_model;
    AssetId m_mesh;
    AssetId m_bend;
    AssetId m_grow;
    entt::entity m_root = entt::null;
    std::vector<entt::entity> m_nodes; ///< Bar, Bottom, Top.
};

void expectNear(const Math::Vec3& actual, const Math::Vec3& expected)
{
    EXPECT_NEAR(actual.x, expected.x, 1e-5F);
    EXPECT_NEAR(actual.y, expected.y, 1e-5F);
    EXPECT_NEAR(actual.z, expected.z, 1e-5F);
}
} // namespace

TEST_F(AnimationSystemTest, PlaysAClip)
{
    Animator& animator = animate(m_grow); // 2 s
    std::vector<float>& weights = m_scene.registry().get<SkinnedMesh>(m_nodes[0]).weights;
    m_system.update(0.5F);
    EXPECT_FLOAT_EQ(animator.time, 0.0F) << "the first frame shows the start";
    m_system.update(0.5F);
    EXPECT_FLOAT_EQ(animator.time, 0.5F);
    EXPECT_FLOAT_EQ(weights[0], 0.25F);
    m_system.update(2.0F);
    EXPECT_FLOAT_EQ(animator.time, 0.5F) << "looped";

    animator.speed = -0.5F;
    m_system.update(2.0F);
    EXPECT_FLOAT_EQ(animator.time, 1.5F) << "backwards through the start";

    animator.speed = 2.0F;
    animator.loop = false;
    m_system.update(1.0F);
    EXPECT_FLOAT_EQ(animator.time, 2.0F);
    EXPECT_FALSE(animator.playing) << "stops at the end";
    EXPECT_FLOAT_EQ(weights[0], 1.0F);

    animator.time = 1.0F; // moved by hand while stopped
    m_system.update(1.0F);
    EXPECT_FLOAT_EQ(weights[0], 0.5F);
    weights[0] = 0.9F;
    m_system.update(1.0F);
    EXPECT_FLOAT_EQ(weights[0], 0.9F) << "a still Animator leaves its entities to others";
}

TEST_F(AnimationSystemTest, BindsByNodeName)
{
    Animator& animator = animate(m_bend);
    animator.loop = false;
    // Another "Top", elsewhere in the tree: only the one under Bottom is the clip's.
    const entt::entity other = m_scene.create("Top");
    m_hierarchy.add(other, {}, m_root);
    m_system.update(0.0F);
    m_system.update(1.0F);
    const Scene::Scene::Registry& registry = m_scene.registry();
    EXPECT_NEAR(registry.get<Scene::LocalTransform>(m_nodes[2]).value.rotation.w, 0.70710678F, 1e-5F);
    EXPECT_FLOAT_EQ(registry.get<Scene::LocalTransform>(m_nodes[2]).value.position.y, 1.0F) << "not animated: kept";
    EXPECT_FLOAT_EQ(registry.get<Scene::LocalTransform>(other).value.rotation.w, 1.0F);

    // Without its entity the clip has nothing to move; a new one with the name is found.
    m_scene.destroy(m_nodes[2]);
    animator.time = 0.5F;
    m_system.update(0.0F);
    const entt::entity again = m_scene.create("Top");
    m_hierarchy.add(again, {}, m_nodes[1]);
    animator.time = 1.0F;
    m_system.update(0.0F);
    EXPECT_NEAR(registry.get<Scene::LocalTransform>(again).value.rotation.w, 0.70710678F, 1e-5F);

    // A joint whose transform was removed is skipped.
    m_scene.registry().remove<Scene::LocalTransform>(again);
    animator.time = 0.25F;
    m_system.update(0.0F);
    EXPECT_FALSE(registry.all_of<Scene::LocalTransform>(again));
}

TEST_F(AnimationSystemTest, JointMatricesPlaceTheMesh)
{
    expectNear(follow(0, {0.5F, 0.0F, 0.0F}), {0.5F, 0.0F, 0.0F}); // at rest; the mesh node's own 5 m don't count
    expectNear(follow(1, {0.5F, 2.0F, 0.0F}), {0.5F, 2.0F, 0.0F});

    // The model's entity moves everything.
    m_hierarchy.setLocal(m_root, {.position = {0.0F, 0.0F, 3.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    expectNear(follow(1, {0.0F, 2.0F, 0.0F}), {0.0F, 2.0F, 3.0F});
    m_hierarchy.setLocal(m_root, {});

    animate(m_bend).loop = false;
    m_system.update(0.0F);
    m_system.update(1.0F);
    expectNear(follow(0, {0.0F, 1.0F, 0.0F}), {0.0F, 1.0F, 0.0F});
    expectNear(follow(1, {0.0F, 2.0F, 0.0F}), {1.0F, 1.0F, 0.0F}); // glTF's -X is the engine's +X

    // A joint without an entity stays at rest under its parent.
    m_scene.destroy(m_nodes[2]);
    m_hierarchy.setLocal(m_nodes[1], {.position = {0.0F, 0.0F, 1.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
    expectNear(follow(1, {0.0F, 2.0F, 0.0F}), {0.0F, 2.0F, 1.0F});
}

TEST_F(AnimationSystemTest, FadesBetweenAnimations)
{
    Animator& animator = animate(m_bend);
    animator.time = 1.0F; // turned by 90 degrees, and held there
    animator.loop = false;
    animator.speed = 0.0F;
    m_system.update(0.1F);
    EXPECT_NEAR(turned(), 90.0F, 0.01F);

    // "Grow" doesn't move Top: it goes back to rest, as the fade goes on.
    animator.animation = m_grow;
    animator.speed = 1.0F;
    animator.fade = 1.0F;
    m_system.update(0.5F);
    EXPECT_FLOAT_EQ(animator.time, 0.0F) << "another animation starts at its beginning";
    EXPECT_NEAR(turned(), 90.0F, 0.01F) << "from the pose shown";
    m_system.update(0.5F);
    EXPECT_NEAR(turned(), 45.0F, 0.01F);
    EXPECT_NEAR(weight(), 0.125F, 1e-4F) << "half of 0.25";
    m_system.update(0.5F);
    EXPECT_NEAR(turned(), 0.0F, 0.01F);
    EXPECT_NEAR(weight(), 0.5F, 1e-4F);

    // At once, without a fade.
    animator.animation = m_bend;
    animator.fade = 0.0F;
    m_system.update(0.5F);
    m_system.update(0.5F);
    EXPECT_NEAR(turned(), 45.0F, 0.01F);
    EXPECT_NEAR(weight(), 0.0F, 1e-4F) << "what only the old one moved is at rest";
}

TEST_F(AnimationSystemTest, InterruptedFadeDoesNotJump)
{
    Animator& animator = animate(m_bend);
    animator.time = 1.0F;
    animator.loop = false;
    animator.speed = 0.0F;
    m_system.update(0.0F);
    animator.animation = m_grow;
    animator.fade = 1.0F;
    m_system.update(0.0F);
    m_system.update(0.5F);
    const float shown = turned();
    EXPECT_NEAR(shown, 45.0F, 0.01F);

    m_system.play(m_root, m_bend, {.fade = 1.0F, .speed = 0.0F}); // at 0 degrees
    m_system.update(0.001F);
    EXPECT_NEAR(turned(), shown, 0.5F);
    float last = turned();
    for (int i = 0; i < 100; ++i)
    {
        m_system.update(0.0125F);
        EXPECT_LE(turned(), last + 1e-3F) << "smoothly to 0";
        EXPECT_LT(last - turned(), 3.0F);
        last = turned();
    }
    EXPECT_NEAR(last, 0.0F, 0.01F);
}

TEST_F(AnimationSystemTest, BlendsByValue)
{
    animate({});
    auto& blend = m_scene.registry().emplace<AnimationBlend>(
        m_root, AnimationBlend{.animations = {m_grow, m_bend}, .positions = {4.0F, 0.0F}, .value = 2.0F}); // any order
    Animator& animator = m_scene.registry().get<Animator>(m_root);
    m_system.update(0.0F);
    m_system.update(0.75F); // of 1.5 s, between 1 s and 2 s
    EXPECT_NEAR(animator.time, 0.75F, 1e-5F);
    EXPECT_NEAR(turned(), 22.5F, 0.01F) << "half way through the bend, half of it";
    EXPECT_NEAR(weight(), 0.25F, 1e-4F);

    blend.smoothing = 0.0F;
    blend.value = -3.0F; // before the first: only the bend
    m_system.update(0.0F);
    EXPECT_NEAR(turned(), 45.0F, 0.01F) << "still half way through";
    EXPECT_NEAR(weight(), 0.0F, 1e-4F);
    blend.value = 9.0F;
    m_system.update(0.0F);
    EXPECT_NEAR(turned(), 0.0F, 0.01F);
    EXPECT_NEAR(weight(), 0.5F, 1e-4F);

    // Smoothed: part of the way at first, all of it after a while.
    blend.smoothing = 0.1F;
    blend.value = 0.0F;
    animator.speed = 0.0F;
    m_system.update(0.05F);
    EXPECT_GT(weight(), 0.1F);
    for (int i = 0; i < 40; ++i)
    {
        m_system.update(0.05F);
    }
    EXPECT_NEAR(weight(), 0.0F, 1e-4F);
}

TEST_F(AnimationSystemTest, OneShotReturnsToTheBlend)
{
    Animator& animator = animate({});
    animator.speed = 0.5F;
    m_scene.registry().emplace<AnimationBlend>(m_root, AnimationBlend{.animations = {m_grow}, .positions = {0.0F}});
    m_system.update(0.0F);
    m_system.play(m_root, m_bend, {.fade = 0.0F, .loop = false});
    m_system.update(0.0F);
    m_system.update(0.5F);
    EXPECT_NEAR(turned(), 45.0F, 0.01F);
    m_system.play(m_root, m_bend, {.fade = 0.0F, .loop = false}); // every frame: it just goes on
    m_system.update(0.5F);
    EXPECT_NEAR(turned(), 90.0F, 0.01F);
    ASSERT_EQ(m_system.events().size(), 1U);
    EXPECT_EQ(m_system.events()[0].kind, AnimationEventKind::End);
    EXPECT_EQ(m_system.events()[0].name, "Bend");
    EXPECT_FALSE(animator.animation.isValid());
    m_system.update(0.1F);
    EXPECT_NEAR(turned(), 0.0F, 0.01F);
    EXPECT_FLOAT_EQ(animator.speed, 0.5F) << "the blend's own";
    EXPECT_TRUE(animator.playing);
    EXPECT_TRUE(m_system.events().empty());

    // Told not to, it holds its last pose, until stop().
    m_system.play(m_root, m_bend, {.fade = 0.0F, .loop = false, .returnToBlend = false});
    m_system.update(0.0F);
    m_system.update(5.0F);
    m_system.update(5.0F);
    EXPECT_NEAR(turned(), 90.0F, 0.01F);
    m_system.stop(m_root, 0.0F);
    m_system.update(0.1F);
    EXPECT_NEAR(turned(), 0.0F, 0.01F);
}

TEST_F(AnimationSystemTest, FiresEvents)
{
    m_library.setEvents(
        m_bend, {{.time = 0.0F, .name = "start"}, {.time = 0.25F, .name = "a"}, {.time = 0.75F, .name = "b"}}); // 1 s
    m_library.setEvents(m_grow, {{.time = 1.0F, .name = "grown"}});
    Animator& animator = animate(m_bend);
    const auto heard = [this](float seconds)
    {
        m_system.update(seconds);
        std::string names;
        for (const AnimationEvent& event : m_system.events())
        {
            names += event.name + " ";
        }
        return names;
    };
    EXPECT_EQ(heard(0.1F), "start ");
    EXPECT_EQ(heard(0.25F), "a ");
    EXPECT_EQ(heard(0.0F), "") << "standing on a mark doesn't repeat it";
    EXPECT_EQ(heard(0.25F), "");
    EXPECT_EQ(heard(0.5F), "b start ") << "reaching the end is reaching the start";
    EXPECT_EQ(heard(2.0F), "a b start a b start ") << "a long frame: each round";
    animator.speed = -1.0F;
    EXPECT_EQ(heard(0.5F), "b ") << "backwards";
    EXPECT_EQ(heard(0.75F), "a start b ");

    // In a blend, the heavier animation's only.
    animator.speed = 1.0F;
    animator.fade = 0.0F;
    animator.animation = {};
    auto& blend = m_scene.registry().emplace<AnimationBlend>(
        m_root,
        AnimationBlend{.animations = {m_bend, m_grow}, .positions = {0.0F, 1.0F}, .value = 0.9F, .smoothing = 0.0F});
    m_system.update(0.0F);
    EXPECT_EQ(heard(1.0F), "grown "); // past its middle
    blend.value = 0.0F;
    EXPECT_EQ(heard(0.3F), "b ");
}

TEST_F(AnimationSystemTest, PreviewLeavesTheSceneAlone)
{
    animate(m_grow);
    const entt::entity sword = m_scene.create("Sword");
    m_hierarchy.add(sword, {.position = {0.0F, 1.0F, 0.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}}, m_nodes[2]);
    m_hierarchy.update();
    const Scene::Scene::Registry& registry = m_scene.registry();
    const auto place = [&registry, sword]
    {
        const auto& world = registry.get<Scene::WorldTransform>(sword).matrix;
        return Math::Vec3{world.m[3][0], world.m[3][1], world.m[3][2]};
    };
    expectNear(place(), {0.0F, 2.0F, 0.0F});
    m_system.setPreview(m_root, m_bend, 1.0F);
    m_system.applyPreview();
    expectNear(place(), {1.0F, 1.0F, 0.0F}); // held by Top, which is no joint of the sword's own
    EXPECT_FLOAT_EQ(registry.get<Scene::LocalTransform>(m_nodes[2]).value.rotation.w, 1.0F);

    m_system.setPreview(m_root, m_grow, 1.0F);
    m_hierarchy.update();
    m_system.applyPreview();
    const auto& skinned = registry.get<SkinnedMesh>(m_nodes[0]);
    ASSERT_EQ(m_system.weightsOf(m_nodes[0], skinned).size(), 1U);
    EXPECT_FLOAT_EQ(m_system.weightsOf(m_nodes[0], skinned)[0], 0.5F);
    EXPECT_FLOAT_EQ(skinned.weights[0], 0.0F);

    m_system.setPreview(m_root, m_bend, 1.0F);
    m_system.applyPreview();
    m_system.setPreview(entt::null, {}, 0.0F);
    m_hierarchy.update();
    m_system.applyPreview();
    expectNear(place(), {0.0F, 2.0F, 0.0F});
    EXPECT_FLOAT_EQ(m_system.weightsOf(m_nodes[0], skinned)[0], 0.0F);
}

TEST_F(AnimationSystemTest, FindsClipsByName)
{
    const std::shared_ptr<const Rig> rig = m_library.rigOfMesh(m_mesh);
    EXPECT_EQ(*m_library.findClip("Grow", rig.get()), m_grow);
    EXPECT_EQ(*m_library.findClip("Grow", nullptr), m_grow);
    EXPECT_FALSE(m_library.findClip("Fly", rig.get()).has_value());
    // A second model with the same names: the own one first; without a model it's unclear.
    const AssetId mesh{m_ids.next<IdKind::Asset>()};
    const std::array clips{AssetId{m_ids.next<IdKind::Asset>()}, AssetId{m_ids.next<IdKind::Asset>()}};
    m_library.addModel(m_model, std::array{mesh}, clips);
    EXPECT_EQ(*m_library.findClip("Grow", rig.get()), m_grow);
    EXPECT_EQ(*m_library.findClip("Grow", m_library.rigOfMesh(mesh).get()), clips[1]);
    EXPECT_FALSE(m_library.findClip("Grow", nullptr).has_value());
}

// given many characters, some playing and some blending, each at its own time, when they're updated together (on jobs),
// then each has the pose it would have alone
TEST_F(AnimationSystemTest, CrowdsPoseLikeOneAlone)
{
    constexpr int c_count = 100;
    Scene::Scene::Registry& registry = m_scene.registry();
    std::vector<std::vector<entt::entity>> crowd;
    std::vector<entt::entity> roots;
    for (int i = 0; i < c_count; ++i)
    {
        roots.push_back(m_scene.create("Model"));
        m_hierarchy.add(roots.back());
        std::vector<entt::entity>& nodes = crowd.emplace_back();
        for (const Assets::ImportedNode& node : m_model.nodes)
        {
            nodes.push_back(m_scene.create(node.name));
            m_hierarchy.add(nodes.back(), node.local,
                            node.parent < 0 ? roots.back() : nodes[static_cast<std::size_t>(node.parent)]);
        }
        registry.emplace<SkinnedMesh>(nodes[0], SkinnedMesh{.root = roots.back(), .skin = 0, .weights = {0.0F}});
        const bool blends = i % 3 == 0;
        registry.emplace<Animator>(roots.back(), Animator{.animation = blends ? AssetId{} : m_bend,
                                                          .time = blends ? 0.0F : static_cast<float>(i) * 0.005F});
        if (blends)
        {
            registry.emplace<AnimationBlend>(
                roots.back(), AnimationBlend{.animations = {m_bend, m_grow}, .positions = {0.0F, 1.0F}, .value = 0.5F});
        }
    }
    // The one alone blends too; the others are checked against the file.
    animate({});
    registry.emplace<AnimationBlend>(
        m_root, AnimationBlend{.animations = {m_bend, m_grow}, .positions = {0.0F, 1.0F}, .value = 0.5F});
    m_system.update(0.0F);
    m_system.update(0.1F);
    EXPECT_GT(turned(), 0.0F);
    EXPECT_GT(weight(), 0.0F);
    for (int i = 0; i < c_count; ++i)
    {
        SCOPED_TRACE(i);
        const std::vector<entt::entity>& nodes = crowd[static_cast<std::size_t>(i)];
        const Math::Quat& turn = registry.get<Scene::LocalTransform>(nodes[2]).value.rotation;
        const bool blends = i % 3 == 0;
        const Math::Quat expected = blends ? registry.get<Scene::LocalTransform>(m_nodes[2]).value.rotation
                                           : Assets::animatedTransform(m_model.animations[0], 2, m_model.nodes[2].local,
                                                                       static_cast<float>(i) * 0.005F + 0.1F)
                                                 .rotation;
        EXPECT_NEAR(turn.x, expected.x, 1e-5F);
        EXPECT_NEAR(turn.y, expected.y, 1e-5F);
        EXPECT_NEAR(turn.z, expected.z, 1e-5F);
        EXPECT_NEAR(turn.w, expected.w, 1e-5F);
        EXPECT_FLOAT_EQ(registry.get<SkinnedMesh>(nodes[0]).weights.at(0), blends ? weight() : 0.0F);
    }
}

// given a model whose joint is missing, when one with its name is added below the right parent, then it's moved from
// then on; and no longer once it belongs to another parent
TEST_F(AnimationSystemTest, FindsJointsThatComeAndGo)
{
    m_scene.destroy(m_nodes[2]);
    animate(m_bend);
    m_system.update(0.0F);
    m_system.update(0.25F);

    m_nodes[2] = m_scene.create("Top");
    m_hierarchy.add(m_nodes[2], m_model.nodes[2].local, m_nodes[1]);
    m_system.update(0.25F);
    const float found = turned();
    EXPECT_GT(found, 0.0F);

    m_hierarchy.setParent(m_nodes[2], entt::null);
    m_system.update(0.25F);
    EXPECT_FLOAT_EQ(turned(), found);
}

// given an animator nobody sees, when time passes, then its pose waits while its time and events go on; when it's
// caught up, it's posed as if it had never waited
TEST_F(AnimationSystemTest, UnseenKeepTheirPose)
{
    Animator& animator = animate(m_bend); // 1 s
    animator.loop = false;
    m_system.update(0.0F);
    m_system.update(0.1F);
    const float before = turned();
    m_system.setRate(m_root, {.interval = 1024, .shown = false});
    std::size_t ends = 0;
    for (int i = 0; i < 4; ++i)
    {
        m_system.update(0.1F);
        ends += m_system.events().size();
        EXPECT_FLOAT_EQ(turned(), before);
    }
    EXPECT_NEAR(m_scene.registry().get<Animator>(m_root).time, 0.5F, 1e-5F);
    const std::optional<PoseTurn> turn = m_system.turnOf(m_root);
    ASSERT_TRUE(turn);
    EXPECT_EQ(turn->now - turn->posedAt, 4U);
    EXPECT_FALSE(turn->rate.shown);

    EXPECT_EQ(m_system.catchUp(std::array{m_root}), 1U);
    const float caught = turned();
    EXPECT_GT(std::abs(caught - before), 1.0F);
    EXPECT_EQ(m_system.catchUp(std::array{m_root}), 0U) << "nothing left to do";
    for (int i = 0; i < 6; ++i)
    {
        m_system.update(0.1F);
        ends += m_system.events().size();
    }
    EXPECT_EQ(ends, 1U) << "its end was told on time";
    EXPECT_EQ(m_system.catchUp(std::array{m_root}), 1U);
    const float last = turned();

    // The same moments with a pose every update.
    Animator& again = animate(m_bend);
    again.loop = false;
    m_system.setRate(m_root, {});
    m_system.play(m_root, m_bend, {.fade = 0.0F, .loop = false, .restart = true});
    m_system.update(0.0F);
    for (int i = 0; i < 5; ++i)
    {
        m_system.update(0.1F);
    }
    EXPECT_NEAR(turned(), caught, 0.01F);
    for (int i = 0; i < 6; ++i)
    {
        m_system.update(0.1F);
    }
    EXPECT_NEAR(turned(), last, 0.01F);
}

// given animators posed every 4th update, when updated 8 times, then each is posed twice, not all at once, and one
// that stops is left alone
TEST_F(AnimationSystemTest, SmallOnesTakeTurns)
{
    std::vector<entt::entity> roots{m_root};
    animate(m_bend).speed = 0.1F;
    for (int i = 0; i < 7; ++i)
    {
        const entt::entity root = m_scene.create("Another");
        m_hierarchy.add(root);
        const entt::entity bar = m_scene.create("Bar");
        m_hierarchy.add(bar, {}, root);
        m_scene.registry().emplace<Animator>(root, Animator{.animation = m_bend, .speed = 0.1F});
        roots.push_back(root);
    }
    m_system.update(0.0F);
    std::vector<std::uint64_t> last;
    for (const entt::entity root : roots)
    {
        m_system.setRate(root, {.interval = 4, .shown = true, .hold = 2});
        last.push_back(m_system.turnOf(root).value_or(PoseTurn{}).posedAt);
    }
    std::vector<int> poses(roots.size());
    int most = 0;
    for (int i = 0; i < 8; ++i)
    {
        m_system.update(0.1F);
        int now = 0;
        for (std::size_t r = 0; r < roots.size(); ++r)
        {
            const std::optional<PoseTurn> turn = m_system.turnOf(roots[r]);
            ASSERT_TRUE(turn);
            EXPECT_EQ(turn->rate.hold, 2U);
            if (turn->posedAt != last[r])
            {
                EXPECT_EQ((turn->now + turn->place) % 4, 0U);
                EXPECT_EQ(turn->posedAt, turn->now);
                last[r] = turn->posedAt;
                ++poses[r];
                ++now;
            }
        }
        most = std::max(most, now);
    }
    EXPECT_EQ(poses, std::vector<int>(roots.size(), 2));
    EXPECT_EQ(most, 2) << "spread evenly over the updates";

    m_scene.registry().get<Animator>(m_root).playing = false;
    for (int i = 0; i < 9; ++i)
    {
        m_system.update(0.1F);
    }
    EXPECT_FALSE(m_system.turnOf(m_root)) << "still: its joints may be moved by something else";
}
} // namespace Meow2::Animation
