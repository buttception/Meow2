/// @file
/// @brief Tests for 2D lights without a GPU: gathering them from a scene, the grid a view gets, and what blocks them
///        (#306).

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Graphics/Renderer/Bounce2D.h>
#include <Meow2/Graphics/Renderer/Lights2D.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Renderer;

std::shared_ptr<const Occluder2D> box(float left, float bottom, float right, float top, bool clockwise = false)
{
    Occluder2D made;
    made.outlines = {{{left, bottom}, {right, bottom}, {right, top}, {left, top}}};
    if (clockwise)
    {
        std::ranges::reverse(made.outlines.front());
    }
    finishOccluder(made);
    return std::make_shared<const Occluder2D>(std::move(made));
}

/// @brief How far a light's shadow map lets light go in a direction (degrees from +X); infinity where nothing blocks
/// it.
float reach(const std::vector<float>& map, float degrees)
{
    const auto index = static_cast<std::size_t>(degrees / 360.0F * static_cast<float>(c_shadowDirections2D));
    return map[index] > 0.0F ? 1.0F / map[index] : std::numeric_limits<float>::infinity();
}

std::vector<float> mapOf(const Light2DDesc& light, const std::vector<std::shared_ptr<const Occluder2D>>& occluders)
{
    std::vector<float> map(c_shadowMapSize2D);
    shadowMap2D(light, occluders, std::span<float, c_shadowMapSize2D>{map});
    return map;
}

/// @brief An orthographic camera's matrix at (x, y), `height` units high and twice as wide.
Math::Mat4 cameraAt(float x, float y, float height)
{
    return {1.0F / height, 0.0F, 0.0F, 0.0F, 0.0F,        2.0F / height,      0.0F, 0.0F,
            0.0F,          0.0F, 0.1F, 0.0F, -x / height, -2.0F * y / height, 0.5F, 1.0F};
}

/// @brief The sum of the triangles' windings at a point.
float windingAt(const std::vector<SolidVertex2D>& vertices, Math::Vec2 at)
{
    const auto side = [&at](Math::Vec2 a, Math::Vec2 b)
    {
        return (b.x - a.x) * (at.y - a.y) - (b.y - a.y) * (at.x - a.x) > 0.0F;
    };
    float sum = 0.0F;
    for (std::size_t i = 0; i < vertices.size(); i += 3)
    {
        const bool first = side(vertices[i].position, vertices[i + 1].position);
        if (first == side(vertices[i + 1].position, vertices[i + 2].position) &&
            first == side(vertices[i + 2].position, vertices[i].position))
        {
            sum += vertices[i].winding;
        }
    }
    return sum;
}
} // namespace

// #308: the map of bounced light covers the view with room to spare, and stays put while the camera moves.
TEST(Bounce2D, AreaFollowsTheCameraInSteps)
{
    const std::optional<Bounce2DArea> area = bounce2DArea(cameraAt(3.0F, 2.0F, 10.0F), 1600, 800);
    ASSERT_TRUE(area);
    EXPECT_FLOAT_EQ(area->texelSize, 0.025F) << "a texel for 2 x 2 pixels";
    EXPECT_EQ(area->width % 32, 0U);
    EXPECT_LE(area->origin.x, 3.0F - 10.0F - 2.4F) << "an eighth of the longer side more";
    EXPECT_GE(area->origin.x + static_cast<float>(area->width) * area->texelSize, 3.0F + 10.0F + 2.4F);
    EXPECT_LE(area->origin.y, 2.0F - 5.0F - 2.4F);
    EXPECT_GE(area->origin.y + static_cast<float>(area->height) * area->texelSize, 2.0F + 5.0F + 2.4F);

    const float step = 32.0F * area->texelSize;
    for (int i = 0; i < 200; ++i)
    {
        const std::optional<Bounce2DArea> moved =
            bounce2DArea(cameraAt(3.0F + 0.037F * static_cast<float>(i), 2.0F, 10.0F), 1600, 800);
        ASSERT_TRUE(moved);
        EXPECT_EQ(moved->width, area->width) << "the textures aren't made again";
        EXPECT_EQ(moved->height, area->height);
        const float steps = (moved->origin.x - area->origin.x) / step;
        EXPECT_NEAR(steps, std::round(steps), 0.01F);
    }
    EXPECT_LE(bounce2DArea(cameraAt(0.0F, 0.0F, 10.0F), 7680, 3840)->width, 2048U) << "large views get larger texels";

    Math::Mat4 perspective = cameraAt(0.0F, 0.0F, 10.0F);
    perspective._34 = 1.0F;
    EXPECT_FALSE(bounce2DArea(perspective, 1600, 800));
    EXPECT_FALSE(bounce2DArea(cameraAt(std::nanf(""), 0.0F, 10.0F), 1600, 800));
}

TEST(Bounce2D, SolidsCountOnceAndTheirHolesNot)
{
    // A room: a square with a square hole, as a tilemap's outline has it, and a slanted block that overlaps it.
    Occluder2D room;
    room.outlines = {{{-4.0F, -4.0F}, {4.0F, -4.0F}, {4.0F, 4.0F}, {-4.0F, 4.0F}},
                     {{-3.0F, -3.0F}, {-3.0F, 3.0F}, {3.0F, 3.0F}, {3.0F, -3.0F}}};
    finishOccluder(room);
    Occluder2D slanted;
    slanted.outlines = {{{0.0F, -3.5F}, {2.0F, -1.5F}, {0.0F, 0.5F}, {-2.0F, -1.5F}}};
    finishOccluder(slanted);
    Occluder2D line;
    line.outlines = {{{-2.0F, 2.0F}, {2.0F, 2.0F}}};
    line.closed = false;
    finishOccluder(line);
    const std::vector<std::shared_ptr<const Occluder2D>> occluders{std::make_shared<const Occluder2D>(room),
                                                                   std::make_shared<const Occluder2D>(slanted),
                                                                   std::make_shared<const Occluder2D>(line)};
    const Bounce2DArea area{.origin = {-5.0F, -5.0F}, .texelSize = 0.1F, .width = 96, .height = 96};
    std::vector<SolidVertex2D> vertices;
    solidTriangles2D(occluders, area, vertices);
    EXPECT_FLOAT_EQ(windingAt(vertices, {-3.55F, 0.13F}), 1.0F) << "in the wall";
    EXPECT_FLOAT_EQ(windingAt(vertices, {0.17F, 3.52F}), 1.0F);
    EXPECT_FLOAT_EQ(windingAt(vertices, {-2.51F, 1.03F}), 0.0F) << "in the room";
    EXPECT_FLOAT_EQ(windingAt(vertices, {0.11F, -1.42F}), 1.0F) << "in the block";
    EXPECT_FLOAT_EQ(windingAt(vertices, {1.71F, -0.63F}), 0.0F) << "beside its slanted side";
    EXPECT_FLOAT_EQ(windingAt(vertices, {0.12F, -3.23F}), 2.0F) << "where both are";
    EXPECT_FLOAT_EQ(windingAt(vertices, {4.41F, 0.12F}), 0.0F) << "outside";
    EXPECT_FLOAT_EQ(windingAt(vertices, {0.13F, 2.01F}), 1.0F) << "on the line";
    EXPECT_FLOAT_EQ(windingAt(vertices, {0.13F, 1.83F}), 0.0F) << "below it";

    // Far away: nothing to draw. Cut by the area's edge: still right.
    solidTriangles2D(occluders, {.origin = {50.0F, 0.0F}, .texelSize = 0.1F, .width = 96, .height = 96}, vertices);
    EXPECT_TRUE(vertices.empty());
    solidTriangles2D(occluders, {.origin = {-3.5F, 0.0F}, .texelSize = 0.1F, .width = 32, .height = 32}, vertices);
    EXPECT_FLOAT_EQ(windingAt(vertices, {-3.25F, 1.13F}), 1.0F);
    EXPECT_FLOAT_EQ(windingAt(vertices, {-2.25F, 1.13F}), 0.0F);
}

TEST(Lights2D, GathersEachKind)
{
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log{logSystem.createLogger("Engine")};
    Jobs::JobSystem jobs{{.threadCount = 2}, log};
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy hierarchy{scene, jobs};
    const auto add = [&](const Scene::Light& light, const Math::Transform& transform)
    {
        const entt::entity entity = scene.create("Light");
        hierarchy.add(entity, transform);
        scene.registry().emplace<Scene::Light>(entity, light);
        return entity;
    };
    add({.type = Scene::LightType::Point, .color = {1.0F, 0.5F, 0.0F, 1.0F}, .intensity = 2.0F, .range = 4.0F},
        {.position = {3.0F, 1.0F, -2.0F}, .rotation = {}});
    add({.type = Scene::LightType::Spot,
         .range = 4.0F,
         .innerAngle = 10.0F,
         .outerAngle = 120.0F,
         .castShadows = true,
         .limitLayers = true,
         .firstLayer = -1,
         .lastLayer = 2},
        {.position = {}, .rotation = Math::fromEuler({0.0F, 0.0F, Math::toRadians(90.0F)})});
    add({.type = Scene::LightType::Global, .intensity = 0.5F, .range = 0.0F, .castShadows = true}, {});
    add({.enabled = false}, {});
    add({.intensity = std::nanf("")}, {});
    hierarchy.update();

    std::vector<Light2DDesc> lights;
    gatherLights2D(scene, lights);
    ASSERT_EQ(lights.size(), 3U) << "the one that's off and the broken one are left out";
    const auto kind = [&lights](Light2DKind wanted)
    {
        return *std::ranges::find(lights, wanted, &Light2DDesc::kind);
    };
    const Light2DDesc point = kind(Light2DKind::Point);
    EXPECT_FLOAT_EQ(point.position.x, 3.0F);
    EXPECT_FLOAT_EQ(point.position.z, -2.0F);
    EXPECT_FLOAT_EQ(point.color.y, 1.0F) << "colour x intensity";
    EXPECT_LT(point.firstLayer, -1000000) << "every sorting layer";
    const Light2DDesc spot = kind(Light2DKind::Spot);
    EXPECT_NEAR(spot.direction.x, -1.0F, 1e-5F) << "its +Y, a quarter turn counter-clockwise";
    EXPECT_NEAR(spot.direction.y, 0.0F, 1e-5F);
    EXPECT_NEAR(spot.outerAngle, Math::toRadians(120.0F), 1e-5F) << "wider than half a circle is fine in 2D";
    EXPECT_EQ(spot.firstLayer, -1);
    EXPECT_EQ(spot.lastLayer, 2);
    EXPECT_FALSE(kind(Light2DKind::Global).castShadows) << "it comes from everywhere";

    std::vector<LightDesc> in3D;
    gatherLights(scene, in3D);
    EXPECT_TRUE(std::ranges::none_of(in3D, [](const LightDesc& light) { return light.range == 0.0F; }))
        << "a global light isn't a 3D one";
}

TEST(Lights2D, GridListsTheLightsThatReachACell)
{
    SpriteLighting lighting;
    for (int i = 0; i < 40; ++i)
    {
        lighting.lights.push_back({.position = {static_cast<float>(i), 5.0F, 0.0F}, .range = 1.5F});
    }
    lighting.lights.push_back({.position = {500.0F, 0.0F, 0.0F}, .range = 10.0F}); // nowhere near
    lighting.lights.push_back({.kind = Light2DKind::Global});
    LightGrid2D grid;
    buildLightGrid2D(lighting, {0.0F, 0.0F}, {40.0F, 10.0F}, grid);
    ASSERT_EQ(grid.lights.size(), 41U);
    EXPECT_EQ(grid.words, 2U);
    EXPECT_EQ(grid.wide, c_maxLightCells2D);
    EXPECT_LT(grid.high, c_maxLightCells2D) << "square cells";
    EXPECT_TRUE(grid.shadowMaps.empty());
    EXPECT_EQ(grid.lights.front().position.w, 0.0F) << "global ones first";

    std::uint32_t most = 0;
    for (std::uint32_t y = 0; y < grid.high; ++y)
    {
        for (std::uint32_t x = 0; x < grid.wide; ++x)
        {
            const Math::Vec2 middle{grid.origin.x + (static_cast<float>(x) + 0.5F) * grid.cellSize,
                                    grid.origin.y + (static_cast<float>(y) + 0.5F) * grid.cellSize};
            std::uint32_t here = 0;
            for (std::uint32_t i = 0; i < grid.lights.size(); ++i)
            {
                const bool listed = (grid.cells[(y * grid.wide + x) * grid.words + i / 32] & (1U << (i % 32))) != 0;
                const Math::Vec4& at = grid.lights[i].position;
                if (at.w == 0.0F || std::hypot(middle.x - at.x, middle.y - at.y) < 1.0F / at.w)
                {
                    EXPECT_TRUE(listed) << "light " << i << " reaches the middle of " << x << ", " << y;
                }
                here += listed ? 1U : 0U;
            }
            most = std::max(most, here);
        }
    }
    EXPECT_LE(most, 6U) << "a few of the 41";

    // Too many: the farthest are left out, and counted.
    lighting.lights.assign(c_maxLights2D + 7, {.position = {20.0F, 5.0F, 0.0F}, .range = 5.0F});
    buildLightGrid2D(lighting, {0.0F, 0.0F}, {40.0F, 10.0F}, grid);
    EXPECT_EQ(grid.lights.size(), c_maxLights2D);
    EXPECT_EQ(grid.dropped, 7U);

    // A single point in view must not divide by zero.
    buildLightGrid2D(lighting, {1.0F, 1.0F}, {1.0F, 1.0F}, grid);
    EXPECT_GE(grid.wide, 1U);
    EXPECT_GT(grid.cellSize, 0.0F);
}

TEST(Lights2D, ShadowMapHoldsTheFarSideOfABox)
{
    const Light2DDesc light{.position = {0.0F, 0.0F, 0.0F}, .range = 20.0F};
    for (const bool clockwise : {false, true})
    {
        const std::vector<float> map = mapOf(light, {box(4.0F, -1.0F, 6.0F, 1.0F, clockwise)});
        EXPECT_NEAR(reach(map, 0.1F), 6.0F, 0.01F) << "lit through to its far side";
        EXPECT_NEAR(reach(map, 359.8F), 6.0F, 0.01F) << "across the start of the circle";
        EXPECT_TRUE(std::isinf(reach(map, 20.0F))) << "past its corner";
        EXPECT_TRUE(std::isinf(reach(map, 180.0F)));
        // The corner at (6, 1) is at 9.46 degrees, the one at (4, 1) at 14.04: between them the top blocks.
        EXPECT_NEAR(reach(map, 12.0F), 1.0F / std::sin(12.0F * std::numbers::pi_v<float> / 180.0F), 0.1F);
        // The last of the coarser versions holds the nearest of all.
        const float nearest = *std::max_element(map.begin(), map.begin() + c_shadowDirections2D);
        EXPECT_FLOAT_EQ(map[c_shadowMapSize2D - 2], nearest);
    }
    // Two walls: the nearer counts. A wall out of reach doesn't.
    const std::vector<float> two = mapOf(light, {box(8.0F, -1.0F, 9.0F, 1.0F), box(4.0F, -1.0F, 6.0F, 1.0F)});
    EXPECT_NEAR(reach(two, 0.1F), 6.0F, 0.01F);
    EXPECT_TRUE(std::isinf(reach(mapOf(light, {box(30.0F, -1.0F, 31.0F, 1.0F)}), 0.1F)));
}

TEST(Lights2D, NoLightSlipsThroughCorners)
{
    // Rooms of many sizes round the light, each a ring (a hole in a solid block): no direction may escape.
    for (int i = 0; i < 50; ++i)
    {
        const float half = 1.0F + 0.137F * static_cast<float>(i);
        Occluder2D room;
        room.outlines = {{{-half - 1.0F, -half - 1.0F},
                          {half + 1.0F, -half - 1.0F},
                          {half + 1.0F, half + 1.0F},
                          {-half - 1.0F, half + 1.0F}},
                         {{-half, -half}, {-half, half}, {half, half}, {half, -half}}}; // the hole: clockwise
        finishOccluder(room);
        const std::vector<float> map = mapOf({.position = {0.1F, 0.2F, 0.0F}, .range = 50.0F},
                                             {std::make_shared<const Occluder2D>(std::move(room))});
        EXPECT_GT(*std::min_element(map.begin(), map.begin() + c_shadowDirections2D), 0.0F) << half;
    }
}

TEST(Lights2D, ALightInsideAShapeIsNotBlockedByIt)
{
    const std::vector<float> inside = mapOf({.range = 20.0F}, {box(-1.0F, -1.0F, 1.0F, 1.0F)});
    EXPECT_EQ(*std::ranges::max_element(inside), 0.0F) << "a torch within its carrier's collider";

    // An open line has no inside: it blocks from where it is, from both sides.
    Occluder2D line;
    line.outlines = {{{-5.0F, 2.0F}, {5.0F, 2.0F}}};
    line.closed = false;
    finishOccluder(line);
    const auto shared = std::make_shared<const Occluder2D>(std::move(line));
    EXPECT_NEAR(reach(mapOf({.range = 20.0F}, {shared}), 90.0F), 2.0F, 0.01F);
    EXPECT_NEAR(reach(mapOf({.position = {0.0F, 5.0F, 0.0F}, .range = 20.0F}, {shared}), 270.0F), 3.0F, 0.01F);
}
