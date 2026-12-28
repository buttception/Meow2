/// @file
/// @brief EffectScene: when particles are made, how long they count as alive, and where trails and beams lead.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory_resource>

namespace Meow2::Effects
{
namespace
{
class EffectSceneTest : public ::testing::Test
{
protected:
    entt::entity make(const Math::Vec3& at = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = m_scene.create("Effect");
        place(entity, at);
        if (parent != entt::null)
        {
            m_scene.registry().emplace<Scene::Parent>(entity, Scene::Parent{.entity = parent});
        }
        return entity;
    }

    void place(entt::entity entity, const Math::Vec3& at)
    {
        Scene::WorldTransform world{};
        DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(at.x, at.y, at.z));
        m_scene.registry().emplace_or_replace<Scene::WorldTransform>(entity, world);
    }

    ParticleEmitter& emitter(entt::entity entity, const ParticleEmitter& settings)
    {
        return m_scene.registry().emplace<ParticleEmitter>(entity, settings);
    }

    void step(float seconds, bool playing = true)
    {
        m_effects.update(m_scene, {.seconds = seconds, .playing = playing, .selected = m_selected});
    }

    /// The first emitter's batch; an empty one when there's none.
    [[nodiscard]] ParticleBatch batch()
    {
        return m_effects.frame().emitters.empty() ? ParticleBatch{} : m_effects.frame().emitters.front();
    }

    [[nodiscard]] std::uint64_t alive()
    {
        return batch().spawned - batch().firstAlive;
    }

    UuidGenerator m_ids;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource()};
    EffectScene m_effects;
    std::vector<entt::entity> m_selected;
};
} // namespace

// T1: 100 a second is 100 after a second however long the frames are, and those past their life leave the window.
TEST_F(EffectSceneTest, SpawnsAtItsRate)
{
    emitter(make(), {.rate = 100.0F, .lifetimeMin = 0.2F, .lifetimeMax = 0.5F});
    float total = 0.0F;
    for (int i = 0; total < 0.9999F; ++i)
    {
        const float seconds = std::min(i % 3 == 0 ? 0.033F : 0.007F, 1.0F - total);
        step(seconds);
        total += seconds;
    }
    EXPECT_NEAR(static_cast<double>(batch().spawned), 100.0, 1.0);
    EXPECT_NEAR(static_cast<double>(alive()), 50.0, 5.0) << "half a second's worth";
    EXPECT_NEAR(batch().time, 1.0, 1e-3);

    // By distance: a fast missile leaves as many per metre as a slow one.
    m_effects.clear();
    m_scene.registry().clear<ParticleEmitter>();
    const entt::entity missile = make();
    emitter(missile, {.rate = 0.0F, .ratePerMetre = 10.0F, .inheritVelocity = 0.5F});
    step(0.1F);
    place(missile, {0.0F, 0.0F, 7.0F});
    step(0.1F);
    EXPECT_EQ(batch().spawned, 70U);
    EXPECT_NEAR(batch().inherited.z, 35.0F, 0.01F) << "half of 70 m/s";
    EXPECT_EQ(batch().before._43, 0.0F) << "made along the way from here";
    EXPECT_EQ(batch().now._43, 7.0F);
}

// T2: a burst comes at the start, once or with every cycle; never more than maxParticles count as alive.
TEST_F(EffectSceneTest, BurstsOnceOrEveryCycle)
{
    const entt::entity entity = make();
    ParticleEmitter& once = emitter(
        entity, {.loop = false, .duration = 0.5F, .rate = 0.0F, .burst = 20, .lifetimeMin = 2.0F, .lifetimeMax = 2.0F});
    step(0.1F);
    EXPECT_EQ(batch().spawned, 20U);
    EXPECT_EQ(batch().burst, 20U);
    for (int i = 0; i < 10; ++i)
    {
        step(0.1F);
    }
    EXPECT_EQ(batch().spawned, 20U);
    EXPECT_FALSE(once.playing) << "over";
    EXPECT_TRUE(m_effects.isPlaying(m_scene, entity)) << "but they still live";
    step(1.0F);
    EXPECT_TRUE(m_effects.frame().emitters.empty());
    EXPECT_FALSE(m_effects.isPlaying(m_scene, entity));

    m_scene.registry().replace<ParticleEmitter>(
        entity,
        ParticleEmitter{
            .duration = 0.5F, .rate = 0.0F, .burst = 20, .maxParticles = 50, .lifetimeMin = 9.0F, .lifetimeMax = 9.0F});
    m_effects.clear();
    for (int i = 0; i < 18; ++i) // 1.8 s: at 0, 0.5, 1 and 1.5
    {
        step(0.1F);
    }
    EXPECT_EQ(batch().spawned, 80U);
    EXPECT_EQ(alive(), 50U) << "the oldest made room";
}

// T3: scripts stop, restart and emit, for an entity and everything under it.
TEST_F(EffectSceneTest, StopsRestartsAndEmits)
{
    const entt::entity root = make();
    const entt::entity child = make({}, root);
    emitter(child, {.playing = false, .rate = 100.0F, .lifetimeMin = 0.3F, .lifetimeMax = 0.3F});
    m_scene.registry().emplace<Beam>(child, Beam{.on = false});
    step(0.1F);
    EXPECT_TRUE(m_effects.frame().emitters.empty());
    EXPECT_FALSE(m_effects.isPlaying(m_scene, root));

    EXPECT_TRUE(m_effects.play(m_scene, root));
    EXPECT_TRUE(m_scene.registry().get<Beam>(child).on);
    step(0.1F);
    EXPECT_EQ(batch().spawned, 10U);
    EXPECT_TRUE(m_effects.isPlaying(m_scene, root));

    EXPECT_TRUE(m_effects.stop(m_scene, root));
    step(0.1F);
    EXPECT_EQ(batch().spawned, 10U);
    EXPECT_EQ(alive(), 10U) << "those made live on";
    EXPECT_TRUE(m_effects.frame().ribbons.empty()) << "the beam goes at once";
    EXPECT_TRUE(m_effects.emitParticles(m_scene, root, 7));
    step(0.05F);
    EXPECT_EQ(batch().spawned, 17U) << "though it's stopped";
    EXPECT_EQ(batch().burst, 7U);
    step(0.5F);
    EXPECT_FALSE(m_effects.isPlaying(m_scene, root));

    const entt::entity plain = make();
    EXPECT_FALSE(m_effects.play(m_scene, plain)) << "nothing to play";
    EXPECT_FALSE(m_effects.emitParticles(m_scene, plain, 5));
}

// T4: the smoke and the trail of a destroyed missile stay until they die in a game, and go at once while editing.
TEST_F(EffectSceneTest, LivesOnAfterItsEntity)
{
    for (const bool playing : {true, false})
    {
        const entt::entity missile = make();
        emitter(missile, {.rate = 100.0F, .lifetimeMin = 0.5F, .lifetimeMax = 0.5F});
        m_scene.registry().emplace<Trail>(missile, Trail{.duration = 0.5F});
        for (int i = 1; i <= 3; ++i)
        {
            place(missile, {0.0F, 0.0F, static_cast<float>(i)});
            step(0.1F, playing);
        }
        const std::uint64_t key = batch().key;
        const std::uint64_t made = batch().spawned;
        m_scene.destroy(missile);
        step(0.1F, playing);
        if (!playing)
        {
            EXPECT_TRUE(m_effects.frame().emitters.empty());
            EXPECT_TRUE(m_effects.frame().ribbons.empty());
            break;
        }
        EXPECT_EQ(batch().key, key);
        EXPECT_EQ(batch().spawned, made) << "but no new ones";
        EXPECT_EQ(m_effects.frame().ribbons.size(), 1U);
        step(0.6F, playing);
        EXPECT_TRUE(m_effects.frame().emitters.empty());
        EXPECT_TRUE(m_effects.frame().ribbons.empty());
    }
}

// T5: a trail follows its entity, forgets what's older than its duration and fades when the entity stands still.
TEST_F(EffectSceneTest, RecordsATrail)
{
    const entt::entity ship = make();
    m_scene.registry().emplace<Trail>(
        ship, Trail{.duration = 0.5F, .widthStart = 2.0F, .widthEnd = 0.0F, .minDistance = 1.0F});
    step(0.05F);
    EXPECT_TRUE(m_effects.frame().ribbons.empty()) << "it hasn't moved";
    for (int i = 1; i <= 40; ++i) // 10 m/s for 2 s
    {
        place(ship, {static_cast<float>(i) * 0.5F, 0.0F, 0.0F});
        step(0.05F);
    }
    ASSERT_EQ(m_effects.frame().ribbons.size(), 1U);
    const std::vector<RibbonPoint>& points = m_effects.frame().points;
    EXPECT_EQ(points.front().position.x, 20.0F) << "at the ship";
    EXPECT_NEAR(points.back().position.x, 15.0F, 0.05F) << "half a second ago";
    EXPECT_NEAR(points.front().width, 2.0F, 1e-4F);
    EXPECT_NEAR(points.back().width, 0.0F, 1e-4F);
    EXPECT_NEAR(points[2].tangent.x, -1.0F, 1e-4F);
    EXPECT_LE(points.size(), 8U) << "a point a metre";
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        EXPECT_LT(points[i].position.x, points[i - 1].position.x);
    }
    step(0.25F);
    ASSERT_FALSE(m_effects.frame().points.empty());
    EXPECT_NEAR(m_effects.frame().points.back().position.x, 17.5F, 0.1F) << "standing still, it shortens";
    step(0.3F);
    step(0.05F);
    EXPECT_TRUE(m_effects.frame().ribbons.empty());

    // Turned off and on elsewhere: a new one, without a line between the two places.
    place(ship, {21.0F, 0.0F, 0.0F});
    step(0.05F);
    m_scene.registry().get<Trail>(ship).emitting = false;
    step(0.05F);
    place(ship, {500.0F, 0.0F, 0.0F});
    m_scene.registry().get<Trail>(ship).emitting = true;
    step(0.05F);
    place(ship, {501.0F, 0.0F, 0.0F});
    step(0.05F);
    for (const Ribbon& ribbon : m_effects.frame().ribbons)
    {
        const std::span strip = std::span{m_effects.frame().points}.subspan(ribbon.firstPoint, ribbon.pointCount);
        EXPECT_LT(std::abs(strip.front().position.x - strip.back().position.x), 10.0F);
    }
}

// T6: a beam reaches to its target, or its length ahead; an electric one strays but ends in the same places.
TEST_F(EffectSceneTest, ReachesForItsTarget)
{
    const entt::entity gun = make({1.0F, 0.0F, 0.0F});
    Beam& beam = m_scene.registry().emplace<Beam>(gun, Beam{.length = 5.0F});
    step(0.01F);
    ASSERT_EQ(m_effects.frame().points.size(), 2U) << "straight";
    EXPECT_EQ(m_effects.frame().points.back().position.z, 5.0F);
    beam.target = make({1.0F, 3.0F, 0.0F});
    beam.jitter = 0.4F;
    step(0.01F);
    std::vector<RibbonPoint> before = m_effects.frame().points;
    EXPECT_GT(before.size(), 16U);
    EXPECT_EQ(before.front().position.y, 0.0F);
    EXPECT_NEAR(before.back().position.y, 3.0F, 1e-5F);
    EXPECT_NEAR(before.back().position.x, 1.0F, 1e-5F);
    EXPECT_TRUE(
        std::ranges::any_of(before, [](const RibbonPoint& p) { return std::abs(p.position.x - 1.0F) > 0.02F; }));
    EXPECT_TRUE(std::ranges::all_of(before, [](const RibbonPoint& p) { return std::abs(p.position.x - 1.0F) < 1.0F; }));
    step(0.1F);
    EXPECT_NE(before[7].position.x, m_effects.frame().points[7].position.x) << "another path, 20 times a second";
    m_scene.destroy(beam.target);
    step(0.01F);
    EXPECT_NEAR(m_effects.frame().points.back().position.z, 5.0F, 1e-5F) << "ahead again";
    beam.on = false;
    step(0.01F);
    EXPECT_TRUE(m_effects.frame().ribbons.empty());
}

// T7: while editing, an explosion shows again and again when it (or what it's under) is selected, and changes nothing.
TEST_F(EffectSceneTest, PreviewsTheSelection)
{
    const entt::entity root = make();
    const entt::entity child = make({}, root);
    ParticleEmitter& burst = emitter(child, {.loop = false,
                                             .duration = 0.1F,
                                             .rate = 0.0F,
                                             .burst = 5,
                                             .lifetimeMin = 0.2F,
                                             .lifetimeMax = 0.2F,
                                             .destroyWhenDone = true});
    step(0.1F, false);
    EXPECT_TRUE(m_effects.frame().emitters.empty()) << "not selected";
    m_selected = {root};
    std::uint64_t most = 0;
    for (int i = 0; i < 30; ++i)
    {
        step(0.1F, false);
        most = std::max(most, batch().spawned);
        EXPECT_TRUE(m_effects.finished().empty());
    }
    EXPECT_GE(most, 10U) << "shown more than once";
    EXPECT_TRUE(burst.playing);
}

// destroyWhenDone names the entity once everything under it is over, in a game only.
TEST_F(EffectSceneTest, SaysWhatIsFinished)
{
    const entt::entity explosion = make();
    emitter(explosion, {.loop = false,
                        .duration = 0.1F,
                        .rate = 0.0F,
                        .burst = 5,
                        .lifetimeMin = 0.1F,
                        .lifetimeMax = 0.1F,
                        .destroyWhenDone = true});
    const entt::entity smoke = make({}, explosion);
    emitter(smoke, {.loop = false, .duration = 0.1F, .rate = 100.0F, .lifetimeMin = 0.5F, .lifetimeMax = 0.5F});
    for (int i = 0; i < 4; ++i)
    {
        step(0.1F);
        EXPECT_TRUE(m_effects.finished().empty()) << "the smoke lives longer";
    }
    step(0.3F);
    ASSERT_EQ(m_effects.finished().size(), 1U);
    EXPECT_EQ(m_effects.finished().front(), explosion);
}

// T8: nonsense in a file or from a script never reaches the renderer.
TEST_F(EffectSceneTest, RefusesBadNumbers)
{
    constexpr float c_nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float c_infinity = std::numeric_limits<float>::infinity();
    const entt::entity bad = make();
    emitter(bad, {.duration = c_nan,
                  .rate = c_infinity,
                  .burst = -5,
                  .maxParticles = 2'000'000'000,
                  .lifetimeMin = -1.0F,
                  .lifetimeMax = 1.0e9F,
                  .speedMin = c_nan,
                  .gravity = c_nan,
                  .sizeStart = -2.0F,
                  .colorStart = {c_nan, c_infinity, -1.0F, 5.0F},
                  .brightness = 1.0e30F,
                  .columns = 0,
                  .rows = -3});
    m_scene.registry().emplace<Trail>(bad, Trail{.duration = c_nan, .minDistance = 0.0F, .textureLength = -1.0F});
    m_scene.registry().emplace<Beam>(bad, Beam{.length = c_nan, .jitter = c_infinity, .scroll = c_nan});
    const entt::entity nowhere = make({c_nan, 0.0F, 0.0F});
    emitter(nowhere, {});
    m_scene.registry().emplace<Trail>(nowhere);
    m_scene.registry().emplace<Beam>(nowhere);
    for (int i = 0; i < 5; ++i)
    {
        place(bad, {static_cast<float>(i), 0.0F, 0.0F});
        step(i == 3 ? c_nan : 0.1F);
    }
    static_cast<void>(m_effects.emitParticles(m_scene, bad, std::numeric_limits<std::uint32_t>::max()));
    step(0.1F);
    ASSERT_LE(m_effects.frame().emitters.size(), 1U);
    for (const ParticleBatch& each : m_effects.frame().emitters)
    {
        const ParticleEmitter& s = each.settings;
        EXPECT_LE(each.spawned - each.firstAlive, 100'000U);
        EXPECT_GE(s.lifetimeMax, s.lifetimeMin);
        EXPECT_LE(s.lifetimeMax, 60.0F);
        EXPECT_GE(s.columns, 1);
        EXPECT_GE(s.rows, 1);
        for (const float value : {s.duration, s.rate, s.speedMin, s.speedMax, s.gravity, s.sizeStart, s.colorStart.r,
                                  s.colorStart.g, s.colorStart.b, s.colorStart.a, each.gravity.y, each.inherited.x})
        {
            EXPECT_TRUE(std::isfinite(value));
        }
    }
    for (const RibbonPoint& point : m_effects.frame().points)
    {
        for (const float value : {point.position.x, point.position.y, point.position.z, point.width, point.along,
                                  point.tangent.x, point.color.r, point.color.a})
        {
            EXPECT_TRUE(std::isfinite(value));
        }
    }
}
} // namespace Meow2::Effects
