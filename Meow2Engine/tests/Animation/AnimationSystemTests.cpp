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
        , m_system(m_scene, m_hierarchy, m_library)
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
} // namespace Meow2::Animation
