/// @file
/// @brief Tests for stars without a GPU: which one is a camera's main light, and how the others light it (#353).

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Graphics/Renderer/Suns.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/Star.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <memory_resource>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Renderer;

/// @brief A star whose light falls off from 1000 m.
StarDesc starAt(std::uint64_t key, const Math::Vec3& position)
{
    return {.key = key, .position = position, .radius = 100.0F, .intensity = 2.0F, .falloffDistance = 1000.0F};
}

/// @brief The scene's own sun, straight up.
constexpr SunLight c_sun{
    .direction = {0.0F, 1.0F, 0.0F}, .color = {1.0F, 1.0F, 1.0F, 1.0F}, .intensity = 1.0F, .angle = 0.01F};
} // namespace

TEST(Suns, WithoutStarsTheSunIsUntouched)
{
    ViewSuns suns;
    chooseSuns(c_sun, {}, {}, suns);
    EXPECT_EQ(suns.key, 0U);
    EXPECT_EQ(suns.main.intensity, c_sun.intensity);
    EXPECT_EQ(suns.main.angle, c_sun.angle);
    EXPECT_TRUE(suns.lamps.empty());
    EXPECT_TRUE(suns.seen.empty());
}

TEST(Suns, LightFallsOffWithDistance)
{
    StarDesc star = starAt(1, {});
    EXPECT_NEAR(starLight(star, 1000.0F), 2.0F, 1e-4F);
    EXPECT_NEAR(starLight(star, 2000.0F), 0.5F, 1e-4F);
    EXPECT_NEAR(starLight(star, 100.0F), 8.0F, 1e-4F) << "four times at most";
    star.falloffDistance = 0.0F;
    EXPECT_EQ(starLight(star, 10.0F), 2.0F);
    EXPECT_EQ(starLight(star, 1e6F), 2.0F);
}

// Flying from one star to the other and back: the nearer is the main light, and near the middle the one that was stays.
TEST(Suns, TheBrightestIsTheMainLight)
{
    const std::array stars{starAt(1, {-5000.0F, 0.0F, 0.0F}), starAt(2, {5000.0F, 0.0F, 0.0F})};
    const SunLight dark{};
    ViewSuns suns;
    const auto at = [&](float x)
    {
        chooseSuns(dark, stars, {x, 0.0F, 0.0F}, suns);
        return suns.key;
    };
    EXPECT_EQ(at(-3000.0F), 1U);
    EXPECT_NEAR(suns.main.direction.x, -1.0F, 1e-4F);
    EXPECT_NEAR(suns.main.angle, 2.0F * std::asin(100.0F / 2000.0F), 1e-4F);
    EXPECT_EQ(at(50.0F), 1U) << "hardly brighter: no change";
    EXPECT_EQ(at(3000.0F), 2U);
    EXPECT_NEAR(suns.main.direction.x, 1.0F, 1e-4F);
    EXPECT_EQ(at(-50.0F), 2U) << "nor on the way back";
    EXPECT_EQ(at(-3000.0F), 1U);
}

// Three suns: one main light and two lamps that arrive as bright as they should, whatever the distance.
TEST(Suns, TheOthersLightAsLamps)
{
    const std::array stars{starAt(1, {0.0F, 0.0F, 1000.0F}), starAt(2, {0.0F, 0.0F, -4000.0F})};
    ViewSuns suns;
    chooseSuns(c_sun, stars, {}, suns);
    EXPECT_EQ(suns.key, 1U);
    ASSERT_EQ(suns.lamps.size(), 2U);
    ASSERT_EQ(suns.seen.size(), 3U);
    const auto arriving = [](const LightDesc& lamp)
    {
        const Math::Vec3& at = lamp.position;
        return lamp.intensity / (at.x * at.x + at.y * at.y + at.z * at.z);
    };
    EXPECT_NEAR(arriving(suns.lamps[0]), 1.0F, 1e-3F) << "the scene's own sun";
    EXPECT_GT(suns.lamps[0].position.y, 1e5F);
    EXPECT_NEAR(arriving(suns.lamps[1]), 2.0F / 16.0F, 1e-4F);
    for (const LightDesc& lamp : suns.lamps)
    {
        EXPECT_TRUE(lamp.everywhere);
        EXPECT_FALSE(lamp.castShadows);
    }
}

TEST(Suns, FromInsideOneNothingBreaks)
{
    const std::array stars{starAt(1, {})};
    ViewSuns suns;
    chooseSuns(c_sun, stars, {}, suns);
    EXPECT_EQ(suns.key, 1U);
    EXPECT_TRUE(std::isfinite(suns.main.intensity));
    EXPECT_NEAR(std::hypot(suns.main.direction.x, suns.main.direction.y, suns.main.direction.z), 1.0F, 1e-4F);
}

// Bounced light starts over when the suns change, not while a camera drifts by.
TEST(Suns, OnlyLargeChangesCount)
{
    const std::array stars{starAt(1, {0.0F, 0.0F, 1000.0F})};
    ViewSuns first;
    ViewSuns second;
    chooseSuns(c_sun, stars, {}, first);
    chooseSuns(c_sun, stars, {30.0F, 0.0F, 0.0F}, second);
    EXPECT_FALSE(sunsDiffer(first.seen, second.seen));
    chooseSuns(c_sun, stars, {600.0F, 0.0F, 0.0F}, second);
    EXPECT_TRUE(sunsDiffer(first.seen, second.seen));
    chooseSuns(c_sun, {}, {}, second);
    EXPECT_TRUE(sunsDiffer(first.seen, second.seen));
}

TEST(Suns, AreGatheredFromAScene)
{
    Log::LogSystem logs{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logs.createLogger("Test");
    Jobs::JobSystem jobs{{.threadCount = 2}, log};
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy hierarchy{scene, jobs};
    const auto add = [&](const Math::Vec3& position, const Scene::Star& star)
    {
        const entt::entity entity = scene.create("Star");
        Math::Transform transform;
        transform.position = position;
        hierarchy.add(entity, transform);
        scene.registry().emplace<Scene::Star>(entity, star);
    };
    add({1.0F, 2.0F, 3.0F}, {.radius = 7.0F});
    add({}, {.enabled = false});
    add({}, {.radius = 0.0F});
    hierarchy.update();
    std::vector<StarDesc> stars;
    gatherStars(scene, stars);
    ASSERT_EQ(stars.size(), 1U);
    EXPECT_EQ(stars[0].position.z, 3.0F);
    EXPECT_EQ(stars[0].radius, 7.0F);
    EXPECT_NE(stars[0].key, 0U);
}
