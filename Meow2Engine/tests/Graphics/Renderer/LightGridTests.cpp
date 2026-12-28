/// @file
/// @brief Tests for point and spot lights without a GPU: their bounds, a view's list and depth bins, and gathering them
///        from a scene (#300).

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Graphics/Renderer/LightGrid.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory_resource>
#include <numbers>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Renderer;

float distance(const Math::Vec3& a, const Math::Vec3& b)
{
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}
} // namespace

TEST(LightGrid, SpotBoundsHoldTheCone)
{
    for (const float outer : {0.1F, 0.5F, std::numbers::pi_v<float> / 4.0F, 1.0F, 1.4F})
    {
        const LightDesc light{.spot = true, .position = {1.0F, 2.0F, 3.0F}, .range = 5.0F, .outerAngle = outer};
        const Math::Sphere bounds = lightBounds(light);
        // The tip, the middle of the cap and points on its rim.
        EXPECT_LE(distance(bounds.center, light.position), bounds.radius + 1e-4F) << outer;
        EXPECT_LE(distance(bounds.center, {1.0F, 2.0F, 8.0F}), bounds.radius + 1e-4F) << outer;
        for (float around = 0.0F; around < 6.3F; around += 0.7F)
        {
            const float across = 5.0F * std::sin(outer);
            const Math::Vec3 rim{1.0F + across * std::cos(around), 2.0F + across * std::sin(around),
                                 3.0F + 5.0F * std::cos(outer)};
            EXPECT_LE(distance(bounds.center, rim), bounds.radius + 1e-4F) << outer;
        }
        EXPECT_LE(bounds.radius, light.range + 1e-4F);
    }
}

TEST(LightGrid, BinsHoldEveryLightThatReachesThem)
{
    Math::Random random{3};
    std::vector<LightDesc> lights;
    for (int i = 0; i < 400; ++i)
    {
        lights.push_back(
            {.position = {random.range(-30.0F, 30.0F), random.range(-30.0F, 30.0F), random.range(-20.0F, 80.0F)},
             .range = random.range(0.2F, 6.0F)});
    }
    lights.push_back({.position = {0.0F, 0.0F, 5.0F}, .intensity = 0.0F}); // dark: left out
    const Math::CameraMatrices camera = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.5F);
    LightGrid grid;
    buildLightGrid(lights, camera.view, Math::frustumFromCamera(camera), grid);

    ASSERT_GT(grid.lights.size(), 50U);
    ASSERT_LT(grid.lights.size(), 400U) << "lights out of view are dropped";
    for (std::size_t i = 1; i < grid.lights.size(); ++i)
    {
        EXPECT_LE(grid.lights[i - 1].bounds.z, grid.lights[i].bounds.z) << "nearest first";
    }
    std::uint64_t listed = 0;
    for (std::uint32_t i = 0; i < grid.lights.size(); ++i)
    {
        const Shader::LightData& light = grid.lights[i];
        EXPECT_GT(light.color.x, 0.0F);
        for (float z = std::max(light.bounds.z - light.color.w, 0.0F); z <= light.bounds.z + light.color.w; z += 0.1F)
        {
            const auto bin = static_cast<std::uint32_t>(z * grid.binScale);
            if (bin < MEOW2_LIGHT_BINS)
            {
                EXPECT_LE(grid.bins[bin] & 0xFFFFU, i);
                EXPECT_GE(grid.bins[bin] >> 16U, i);
            }
        }
    }
    for (const std::uint32_t range : grid.bins)
    {
        listed += range == MEOW2_LIGHT_BIN_EMPTY ? 0U : (range >> 16U) - (range & 0xFFFFU) + 1U;
    }
    EXPECT_LT(listed, grid.lights.size() * MEOW2_LIGHT_BINS / 2) << "a bin's range is much shorter than the list";
}

TEST(LightGrid, KeepsTheNearestAndHandlesNone)
{
    const Math::CameraMatrices camera = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F);
    const Math::Frustum frustum = Math::frustumFromCamera(camera);
    LightGrid grid;
    buildLightGrid({}, camera.view, frustum, grid);
    EXPECT_TRUE(grid.lights.empty());
    EXPECT_EQ(grid.bins[0], MEOW2_LIGHT_BIN_EMPTY);

    std::vector<LightDesc> lights;
    for (int i = 0; i < 1100; ++i)
    {
        lights.push_back({.position = {0.0F, 0.0F, 1100.0F - static_cast<float>(i)}, .range = 0.4F});
    }
    buildLightGrid(lights, camera.view, frustum, grid);
    EXPECT_EQ(grid.lights.size(), MEOW2_MAX_LIGHTS);
    EXPECT_EQ(grid.dropped, 76U);
    EXPECT_FLOAT_EQ(grid.lights[0].position.z, 1.0F) << "the nearest is kept";
}

TEST(LightGrid, GathersFromTheScene)
{
    Log::LogSystem logs{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logs.createLogger("Test");
    Jobs::JobSystem jobs{{.threadCount = 2}, log};
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy hierarchy{scene, jobs};
    const auto add = [&](const Scene::Light& light, const Math::Transform& transform)
    {
        const entt::entity entity = scene.create("Light");
        hierarchy.add(entity, transform);
        scene.registry().emplace<Scene::Light>(entity, light);
    };
    // Turned to look along +X, and scaled: the scale doesn't matter.
    add({.type = Scene::LightType::Spot, .outerAngle = 45.0F},
        {.position = {1.0F, 2.0F, 3.0F},
         .rotation = Math::fromEuler({0.0F, std::numbers::pi_v<float> / 2.0F, 0.0F}),
         .scale = {2.0F, 3.0F, 4.0F}});
    add({.enabled = false}, {});
    hierarchy.update();

    std::vector<LightDesc> lights;
    gatherLights(scene, lights);
    ASSERT_EQ(lights.size(), 1U) << "a disabled light isn't there";
    EXPECT_TRUE(lights[0].spot);
    EXPECT_FLOAT_EQ(lights[0].position.y, 2.0F);
    EXPECT_NEAR(lights[0].direction.x, 1.0F, 1e-5F);
    EXPECT_NEAR(lights[0].direction.z, 0.0F, 1e-5F);
    EXPECT_NEAR(lights[0].outerAngle, std::numbers::pi_v<float> / 4.0F, 1e-5F);
}

// #353: a sun among the lamps is in every slice, and the slices stay as fine as without it.
TEST(LightGrid, ALampEverywhereReachesEveryBin)
{
    std::vector<LightDesc> lights;
    for (int i = 0; i < 5; ++i)
    {
        lights.push_back({.position = {0.0F, 0.0F, 5.0F + 10.0F * static_cast<float>(i)}, .range = 4.0F});
    }
    const Math::CameraMatrices camera = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F);
    const Math::Frustum frustum = Math::frustumFromCamera(camera);
    LightGrid without;
    buildLightGrid(lights, camera.view, frustum, without);
    lights.push_back({.position = {0.0F, 0.0F, -5e5F}, .range = 1e9F, .everywhere = true}); // behind the camera
    LightGrid grid;
    buildLightGrid(lights, camera.view, frustum, grid);
    ASSERT_EQ(grid.lights.size(), 6U);
    EXPECT_EQ(grid.sources[0], 5U) << "first";
    EXPECT_EQ(grid.binScale, without.binScale);
    for (std::size_t i = 0; i < grid.bins.size(); ++i)
    {
        EXPECT_EQ(grid.bins.at(i) & 0xFFFFU, 0U) << "bin " << i;
        const std::uint32_t last = without.bins.at(i) == MEOW2_LIGHT_BIN_EMPTY ? 0U : (without.bins.at(i) >> 16U) + 1U;
        EXPECT_EQ(grid.bins.at(i) >> 16U, last) << "bin " << i;
    }
    // Alone, or with everything else behind the camera.
    const std::vector<LightDesc> alone{lights.back()};
    buildLightGrid(alone, camera.view, frustum, grid);
    ASSERT_EQ(grid.lights.size(), 1U);
    EXPECT_EQ(grid.bins[0], 0U);
    EXPECT_EQ(grid.bins.back(), 0U);
}
