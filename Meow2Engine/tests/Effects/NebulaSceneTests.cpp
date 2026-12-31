/// @file
/// @brief NebulaScene: when lightning flashes, and what it strikes.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory_resource>

namespace Meow2::Effects
{
namespace
{
class NebulaSceneTest : public ::testing::Test
{
protected:
    entt::entity make(const Math::Vec3& at = {})
    {
        const entt::entity entity = m_scene.create("Thing");
        place(entity, at);
        return entity;
    }

    void place(entt::entity entity, const Math::Vec3& at)
    {
        Scene::WorldTransform world{};
        DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(at.x, at.y, at.z));
        m_scene.registry().emplace_or_replace<Scene::WorldTransform>(entity, world);
    }

    /// A stormy nebula without gaps, 400 m wide.
    entt::entity storm(float flashes, float strikes)
    {
        const entt::entity entity = make();
        m_scene.registry().emplace<Nebula>(entity, Nebula{.size = {400.0F, 400.0F, 400.0F},
                                                          .coverage = 1.0F,
                                                          .drift = {},
                                                          .lightning = true,
                                                          .flashesPerMinute = flashes,
                                                          .strikesPerMinute = strikes});
        return entity;
    }

    void step(NebulaScene& nebulas, float seconds, bool playing = true)
    {
        nebulas.update(m_scene, {.seconds = seconds, .playing = playing, .selected = m_selected});
    }

    void step(float seconds, bool playing = true)
    {
        step(m_nebulas, seconds, playing);
    }

    /// How often a target is struck in some minutes.
    int strikesIn(int minutes, entt::entity target)
    {
        int count = 0;
        for (int i = 0; i < minutes * 600; ++i)
        {
            step(0.1F);
            count += static_cast<int>(std::ranges::count(m_nebulas.strikes(), target, &LightningStrike::target));
        }
        return count;
    }

    UuidGenerator m_ids;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource()};
    NebulaScene m_nebulas;
    std::vector<entt::entity> m_selected;
};
} // namespace

TEST_F(NebulaSceneTest, FlashesAtItsRateAndDiesDown)
{
    const entt::entity cloud = storm(60.0F, 0.0F);
    std::vector<std::uint64_t> keys;
    for (int i = 0; i < 3000; ++i) // five minutes
    {
        step(0.1F);
        for (const NebulaFlash& flash : m_nebulas.flashes())
        {
            EXPECT_GT(flash.range, 0.0F);
            EXPECT_GE(flash.intensity, 0.0F);
            keys.push_back(flash.key);
        }
    }
    std::ranges::sort(keys);
    const auto repeats = std::ranges::unique(keys);
    keys.erase(repeats.begin(), repeats.end());
    // 300 streaks are expected; each has one or two lights with keys of their own.
    EXPECT_GT(keys.size(), 200U);
    EXPECT_LT(keys.size(), 800U);

    m_scene.registry().get<Nebula>(cloud).lightning = false;
    for (int i = 0; i < 30; ++i)
    {
        step(0.1F);
    }
    EXPECT_TRUE(m_nebulas.flashes().empty());
}

TEST_F(NebulaSceneTest, DrawsItsStreaks)
{
    storm(600.0F, 0.0F);
    EffectFrame frame;
    for (int i = 0; i < 50 && frame.ribbons.empty(); ++i)
    {
        step(0.05F);
        m_nebulas.addStreaks(frame);
    }
    ASSERT_FALSE(frame.ribbons.empty());
    for (const Ribbon& ribbon : frame.ribbons)
    {
        EXPECT_GE(ribbon.pointCount, 2U);
        EXPECT_LE(ribbon.firstPoint + ribbon.pointCount, frame.points.size());
        EXPECT_EQ(ribbon.blend, EffectBlend::Additive);
    }
}

TEST_F(NebulaSceneTest, StrikesOnlyTargetsInside)
{
    storm(0.0F, 60.0F);
    const entt::entity inside = make({5.0F, 0.0F, 0.0F});
    const entt::entity outside = make({500.0F, 0.0F, 0.0F});
    const entt::entity unmarked = make({0.0F, 5.0F, 0.0F});
    const entt::entity off = make({0.0F, 0.0F, 5.0F});
    m_scene.registry().emplace<LightningTarget>(inside);
    m_scene.registry().emplace<LightningTarget>(outside);
    m_scene.registry().emplace<LightningTarget>(off, LightningTarget{.enabled = false});
    int hits = 0;
    for (int i = 0; i < 3000; ++i)
    {
        step(0.1F);
        for (const LightningStrike& strike : m_nebulas.strikes())
        {
            EXPECT_EQ(strike.target, inside);
            EXPECT_NE(strike.target, unmarked);
            EXPECT_NEAR(strike.point.x, 5.0F, 0.01F);
            EXPECT_FLOAT_EQ(strike.strength, 1.0F);
            ++hits;
        }
    }
    EXPECT_GT(hits, 10);
}

TEST_F(NebulaSceneTest, StrikesMoreWhereItIsThick)
{
    storm(0.0F, 60.0F);
    step(0.0F);
    // The thickest and a thin place along a line through the middle.
    Math::Vec3 thick{};
    Math::Vec3 thin{};
    float most = 0.0F;
    float least = 1.0F;
    for (float x = -150.0F; x <= 150.0F; x += 3.0F)
    {
        const float density = m_nebulas.density({x, 0.0F, 0.0F});
        if (density > most)
        {
            most = density;
            thick.x = x;
        }
        if (density < least)
        {
            least = density;
            thin.x = x;
        }
    }
    ASSERT_GT(most, least + 0.3F);
    const entt::entity deep = make(thick);
    m_scene.registry().emplace<LightningTarget>(deep);
    const int often = strikesIn(10, deep);
    place(deep, thin);
    const int seldom = strikesIn(10, deep);
    EXPECT_GT(often, seldom);
}

TEST_F(NebulaSceneTest, NeverStrikesAtRateZeroOrWhileEditing)
{
    const entt::entity cloud = storm(0.0F, 0.0F);
    const entt::entity ship = make();
    m_scene.registry().emplace<LightningTarget>(ship);
    EXPECT_EQ(strikesIn(5, ship), 0);
    m_scene.registry().get<Nebula>(cloud).strikesPerMinute = 6000.0F;
    for (int i = 0; i < 100; ++i)
    {
        step(0.1F, false);
        EXPECT_TRUE(m_nebulas.strikes().empty());
    }
}

TEST_F(NebulaSceneTest, IsTheSameStormEveryTime)
{
    storm(30.0F, 60.0F);
    m_scene.registry().emplace<LightningTarget>(make({5.0F, 0.0F, 0.0F}));
    NebulaScene other;
    for (int i = 0; i < 1000; ++i)
    {
        step(0.1F);
        step(other, 0.1F);
        ASSERT_EQ(m_nebulas.strikes().size(), other.strikes().size()) << i;
        ASSERT_EQ(m_nebulas.flashes().size(), other.flashes().size()) << i;
        for (std::size_t f = 0; f < other.flashes().size(); ++f)
        {
            ASSERT_FLOAT_EQ(m_nebulas.flashes()[f].position.x, other.flashes()[f].position.x);
        }
    }
}

TEST_F(NebulaSceneTest, StrikesWhenAsked)
{
    storm(0.0F, 0.0F);
    const entt::entity ship = make({20.0F, 10.0F, 0.0F});
    const entt::entity away = make({900.0F, 0.0F, 0.0F});
    step(0.0F);
    EXPECT_FALSE(m_nebulas.strike(m_scene, away));
    ASSERT_TRUE(m_nebulas.strike(m_scene, ship));
    step(0.02F);
    ASSERT_EQ(m_nebulas.strikes().size(), 1U);
    EXPECT_EQ(m_nebulas.strikes().front().target, ship);
    // The bolt ends at what it hit, and goes with it.
    place(ship, {30.0F, 10.0F, 0.0F});
    step(0.02F);
    EXPECT_TRUE(m_nebulas.strikes().empty()); // once
    EffectFrame frame;
    m_nebulas.addStreaks(frame);
    const bool reaches = std::ranges::any_of(
        frame.points, [](const RibbonPoint& point)
        { return std::hypot(point.position.x - 30.0F, point.position.y - 10.0F, point.position.z) < 0.5F; });
    EXPECT_TRUE(reaches);
}

TEST_F(NebulaSceneTest, IsNotIn2DScenes)
{
    storm(600.0F, 0.0F);
    step(0.1F);
    EXPECT_EQ(m_nebulas.volumes().size(), 1U);
    Scene::Environment environment{};
    environment.mode = Scene::SceneMode::TwoD;
    Scene::setEnvironment(m_scene, environment);
    step(0.1F);
    EXPECT_TRUE(m_nebulas.volumes().empty());
    EXPECT_FLOAT_EQ(m_nebulas.density({}), 0.0F);
}
} // namespace Meow2::Effects
