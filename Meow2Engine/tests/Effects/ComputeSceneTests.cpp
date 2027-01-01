/// @file
/// @brief ComputeScene: when programs run, and what values they run with.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <vector>

namespace Meow2::Effects
{
namespace
{
constexpr std::string_view c_program = R"(version = 1
shader = "Swarm.hlsl"
[[buffer]]
name = "points"
stride = 32
count = 100
[[buffer]]
name = "hits"
count = 2
read = "float"
[[value]]
name = "speed"
default = 2
[[value]]
name = "target"
type = "float3"
[[step]]
entry = "csMove"
over = "points"
[draw]
buffer = "points"
)";

class ComputeSceneTest : public ::testing::Test
{
protected:
    ComputeSceneTest()
    {
        const Result<Assets::ComputeProgram> program = Assets::parseComputeProgram(c_program, "Swarm.m2compute");
        EXPECT_TRUE(program) << program.error().message;
        m_program = std::make_shared<const Assets::ComputeProgram>(program.value());
        m_entity = m_scene.create("Swarm");
        Scene::WorldTransform world{};
        DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(1.0F, 2.0F, 3.0F));
        m_scene.registry().emplace<Scene::WorldTransform>(m_entity, world);
        m_scene.registry().emplace<ComputeEffect>(m_entity, ComputeEffect{.program = m_id});
    }

    void step(float seconds, bool playing = true)
    {
        m_compute.update(m_scene, {.seconds = seconds, .playing = playing});
    }

    [[nodiscard]] float value(std::size_t index) const
    {
        float number = 0.0F;
        std::memcpy(&number, m_compute.runs().front().values.data() + index * sizeof(number), sizeof(number));
        return number;
    }

    UuidGenerator m_ids;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource()};
    AssetId m_id = m_ids.next<IdKind::Asset>();
    std::shared_ptr<const Assets::ComputeProgram> m_program;
    ComputeScene m_compute{[this](AssetId program)
                           {
                               return ComputeSource{program == m_id ? m_program : nullptr, nullptr};
                           }};
    entt::entity m_entity{};
};
} // namespace

TEST_F(ComputeSceneTest, RunsOnlyWhilePlaying)
{
    step(0.5F, false);
    EXPECT_TRUE(m_compute.runs().empty());
    step(0.5F);
    ASSERT_EQ(m_compute.runs().size(), 1U);
    EXPECT_DOUBLE_EQ(m_compute.runs()[0].time, 0.5);
    EXPECT_EQ(m_compute.runs()[0].origin.z, 3.0F);
    m_scene.registry().get<ComputeEffect>(m_entity).playing = false;
    step(0.5F);
    ASSERT_EQ(m_compute.runs().size(), 1U) << "it stands still, and is still drawn";
    EXPECT_DOUBLE_EQ(m_compute.runs()[0].time, 0.5);
    m_scene.registry().get<ComputeEffect>(m_entity).program = m_ids.next<IdKind::Asset>();
    step(0.5F);
    EXPECT_TRUE(m_compute.runs().empty()) << "no such program";
}

TEST_F(ComputeSceneTest, ValuesComeFromTheComponentAndScripts)
{
    step(0.1F);
    ASSERT_EQ(m_compute.runs()[0].values.size(), 16U);
    EXPECT_EQ(value(0), 2.0F);
    m_scene.registry().get<ComputeEffect>(m_entity).values = {"speed=7", "target=1, 2, 3", "gone=4"};
    step(0.1F);
    EXPECT_EQ(value(0), 7.0F);
    EXPECT_EQ(value(3), 3.0F);
    EXPECT_TRUE(m_compute.setValue(m_scene, m_entity, "speed", std::array{9.0}));
    step(0.1F);
    EXPECT_EQ(value(0), 9.0F) << "a script's wins";
    EXPECT_FALSE(m_compute.setValue(m_scene, m_entity, "speed", std::array{1.0, 2.0}));
    EXPECT_FALSE(m_compute.setValue(m_scene, m_entity, "sped", std::array{1.0}));
    EXPECT_FALSE(m_compute.setValue(m_scene, m_scene.create("Other"), "speed", std::array{1.0}));
    m_scene.registry().get<ComputeEffect>(m_entity).values = {"speed=fast"};
    m_compute.clear();
    step(0.1F);
    EXPECT_EQ(value(0), 2.0F) << "what can't be read is the default again";
}

TEST_F(ComputeSceneTest, RestartStartsOverAndOldResultsAreLeftOut)
{
    step(1.0F);
    const ComputeRun before = m_compute.runs()[0];
    EXPECT_TRUE(m_compute.read(m_scene, m_entity, "hits")->empty()) << "nothing has come yet";
    const ComputeResult result{.key = before.key, .starts = before.starts, .buffer = "hits", .words = {0x3F800000U, 0}};
    m_compute.setResults(std::array{result});
    EXPECT_EQ(*m_compute.read(m_scene, m_entity, "hits"), (std::vector{1.0, 0.0}));
    EXPECT_FALSE(m_compute.read(m_scene, m_entity, "points")) << "not marked to be read";
    EXPECT_FALSE(m_compute.read(m_scene, m_entity, "misses"));

    EXPECT_TRUE(m_compute.setValue(m_scene, m_entity, "speed", std::array{9.0}));
    EXPECT_TRUE(m_compute.restart(m_scene, m_entity));
    m_compute.setResults(std::array{result}); // on its way when it was restarted
    EXPECT_TRUE(m_compute.read(m_scene, m_entity, "hits")->empty());
    step(0.25F);
    EXPECT_DOUBLE_EQ(m_compute.runs()[0].time, 0.25);
    EXPECT_NE(m_compute.runs()[0].starts, before.starts);
    EXPECT_EQ(m_compute.runs()[0].key, before.key);
    EXPECT_EQ(value(0), 9.0F);
}

TEST_F(ComputeSceneTest, GoneEntitiesAreForgotten)
{
    step(1.0F);
    const std::uint64_t key = m_compute.runs()[0].key;
    m_scene.registry().remove<ComputeEffect>(m_entity);
    step(1.0F);
    EXPECT_TRUE(m_compute.runs().empty());
    EXPECT_FALSE(m_compute.restart(m_scene, m_entity));
    m_scene.registry().emplace<ComputeEffect>(m_entity, ComputeEffect{.program = m_id});
    step(1.0F);
    ASSERT_EQ(m_compute.runs().size(), 1U);
    EXPECT_NE(m_compute.runs()[0].key, key) << "another one: the renderer must not go on with the old buffers";
    EXPECT_DOUBLE_EQ(m_compute.runs()[0].time, 1.0);
}
} // namespace Meow2::Effects
