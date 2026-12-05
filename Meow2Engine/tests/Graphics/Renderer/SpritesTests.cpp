/// @file
/// @brief Tests for sprites without a GPU: regions and animation frames, the quads of simple, flipped and 9-sliced
///        sprites, gathering them from a scene, their drawing order, and their components in scene files.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <tuple>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Renderer;

Math::Mat4 identity()
{
    Math::Mat4 matrix;
    DirectX::XMStoreFloat4x4(&matrix, DirectX::XMMatrixIdentity());
    return matrix;
}

/// @brief A 256 × 128 texture at heap index 7.
constexpr SpriteTexture c_texture{.heapIndex = 7, .width = 256, .height = 128};

void expectVec3(const Math::Vec3& actual, float x, float y, float z, const char* what)
{
    EXPECT_NEAR(actual.x, x, 1e-5F) << what;
    EXPECT_NEAR(actual.y, y, 1e-5F) << what;
    EXPECT_NEAR(actual.z, z, 1e-5F) << what;
}

void expectVec2(const Math::Vec2& actual, float x, float y, const char* what)
{
    EXPECT_NEAR(actual.x, x, 1e-6F) << what;
    EXPECT_NEAR(actual.y, y, 1e-6F) << what;
}
} // namespace

// T1: a region defaults to the whole texture, is clipped to it, and an animation picks its frames from a grid over it:
//     left to right, top to bottom, at its speed, looping or stopping on the last.
TEST(Sprites, RegionsAndAnimationFrames)
{
    const SpriteRenderer whole{};
    EXPECT_EQ(spriteRegion(whole, nullptr, {256, 128}, 0.0), (std::array<std::int32_t, 4>{0, 0, 256, 128}));
    const SpriteRenderer part{.regionX = 32, .regionY = 16, .regionWidth = 64, .regionHeight = 48};
    EXPECT_EQ(spriteRegion(part, nullptr, {256, 128}, 0.0), (std::array<std::int32_t, 4>{32, 16, 64, 48}));
    const SpriteRenderer overhanging{.regionX = 200, .regionY = 100, .regionWidth = 100, .regionHeight = 100};
    EXPECT_EQ(spriteRegion(overhanging, nullptr, {256, 128}, 0.0), (std::array<std::int32_t, 4>{200, 100, 56, 28}))
        << "clipped to the texture";

    // A 4 × 2 sheet of 64 × 64 frames; frames 2 to 6 at 10 per second.
    SpriteAnimation walk{.columns = 4, .rows = 2, .firstFrame = 2, .frameCount = 5, .framesPerSecond = 10.0F};
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 0.0), (std::array<std::int32_t, 4>{128, 0, 64, 64})) << "frame 2";
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 0.25), (std::array<std::int32_t, 4>{0, 64, 64, 64}))
        << "0.25 s: frame 4, the second row";
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 0.55), (std::array<std::int32_t, 4>{128, 0, 64, 64}))
        << "0.55 s: round again to frame 2";
    walk.loop = false;
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 9.0), (std::array<std::int32_t, 4>{128, 64, 64, 64}))
        << "not looping: stays on frame 6";
    walk.playing = false;
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 9.0), (std::array<std::int32_t, 4>{128, 0, 64, 64}))
        << "stopped: the first frame";
    walk.playing = true;
    walk.loop = true;
    EXPECT_EQ(spriteRegion(whole, &walk, {256, 128}, 1e9), (std::array<std::int32_t, 4>{128, 0, 64, 64}))
        << "a clock that has run for years still gives a frame (1e10 frames: a whole number of rounds)";
}

// T2: a simple sprite is one quad, its size the region's pixels over pixelsPerUnit, its pivot at the entity's origin,
//     its texture coordinates the region's, mirrored by a flip, moved and turned by the entity's transform.
TEST(Sprites, SimpleQuads)
{
    std::vector<SpriteQuad> quads;
    const SpriteRenderer sprite{.color = Math::Color{0.5F, 1.0F, 1.0F, 0.25F},
                                .regionX = 64,
                                .regionY = 32,
                                .regionWidth = 128,
                                .regionHeight = 64,
                                .pixelsPerUnit = 64.0F,
                                .sortingLayer = 3,
                                .order = -2};
    buildSpriteQuads(sprite, nullptr, c_texture, identity(), 0.0, 9, quads);
    ASSERT_EQ(quads.size(), 1U);
    const SpriteQuad& quad = quads[0];
    // 2 × 1 units, centred on the origin.
    expectVec3(quad.origin, -1.0F, -0.5F, 0.0F, "bottom-left corner");
    expectVec3(quad.axisX, 2.0F, 0.0F, 0.0F, "width");
    expectVec3(quad.axisY, 0.0F, 1.0F, 0.0F, "height");
    // The bottom-left corner shows the region's bottom-left texel; texture v runs down.
    expectVec2(quad.uv0, 64.0F / 256.0F, 96.0F / 128.0F, "uv0");
    expectVec2(quad.uv1, 192.0F / 256.0F, 32.0F / 128.0F, "uv1");
    EXPECT_EQ(quad.texture, 7U);
    EXPECT_EQ(quad.sortingLayer, 3);
    EXPECT_EQ(quad.order, -2);
    EXPECT_EQ(quad.entity, 9U);
    EXPECT_FLOAT_EQ(quad.color.a, 0.25F);

    // A pivot at the bottom-left corner, mirrored left to right.
    quads.clear();
    SpriteRenderer flipped = sprite;
    flipped.pivotX = 0.0F;
    flipped.pivotY = 0.0F;
    flipped.flipX = true;
    buildSpriteQuads(flipped, nullptr, c_texture, identity(), 0.0, 0, quads);
    ASSERT_EQ(quads.size(), 1U);
    expectVec3(quads[0].origin, 0.0F, 0.0F, 0.0F, "pivot at the corner");
    expectVec2(quads[0].uv0, 192.0F / 256.0F, 96.0F / 128.0F, "flipped: the region's right edge on the left");
    expectVec2(quads[0].uv1, 64.0F / 256.0F, 32.0F / 128.0F, "flipped uv1");

    // Turned 90° and moved: the width now points up.
    quads.clear();
    Math::Mat4 moved;
    DirectX::XMStoreFloat4x4(&moved, DirectX::XMMatrixRotationZ(std::numbers::pi_v<float> / 2.0F) *
                                         DirectX::XMMatrixTranslation(10.0F, 0.0F, 5.0F));
    buildSpriteQuads(sprite, nullptr, c_texture, moved, 0.0, 0, quads);
    ASSERT_EQ(quads.size(), 1U);
    expectVec3(quads[0].axisX, 0.0F, 2.0F, 0.0F, "turned width");
    expectVec3(quads[0].origin, 10.5F, -1.0F, 5.0F, "turned corner");

    // Nothing for a sprite with no size.
    quads.clear();
    buildSpriteQuads(SpriteRenderer{.pixelsPerUnit = 0.0F}, nullptr, c_texture, identity(), 0.0, 0, quads);
    buildSpriteQuads(SpriteRenderer{.regionX = 300}, nullptr, c_texture, identity(), 0.0, 0, quads);
    EXPECT_TRUE(quads.empty());
}

// T3: a 9-sliced sprite keeps its corners' size and stretches the rest; borders of 0 drop their cells, and borders
//     too wide for the sprite shrink to fit.
TEST(Sprites, NineSlice)
{
    // A 64 × 64 panel with 16-pixel borders at 32 pixels per unit (borders of 0.5), stretched to 4 × 2 units.
    const SpriteRenderer panel{.regionWidth = 64,
                               .regionHeight = 64,
                               .pixelsPerUnit = 32.0F,
                               .pivotX = 0.0F,
                               .pivotY = 0.0F,
                               .drawMode = SpriteDrawMode::Sliced,
                               .width = 4.0F,
                               .height = 2.0F,
                               .borderLeft = 16,
                               .borderRight = 16,
                               .borderTop = 16,
                               .borderBottom = 16};
    std::vector<SpriteQuad> quads;
    buildSpriteQuads(panel, nullptr, c_texture, identity(), 0.0, 0, quads);
    ASSERT_EQ(quads.size(), 9U);
    // The bottom-left corner cell: 0.5 × 0.5 units at the origin, the region's bottom-left 16 × 16 texels.
    expectVec3(quads[0].origin, 0.0F, 0.0F, 0.0F, "corner cell");
    expectVec3(quads[0].axisX, 0.5F, 0.0F, 0.0F, "corner width");
    expectVec3(quads[0].axisY, 0.0F, 0.5F, 0.0F, "corner height");
    expectVec2(quads[0].uv0, 0.0F, 64.0F / 128.0F, "corner uv0");
    expectVec2(quads[0].uv1, 16.0F / 256.0F, 48.0F / 128.0F, "corner uv1");
    // The middle cell stretches: 3 × 1 units from the middle 32 × 32 texels.
    expectVec3(quads[4].origin, 0.5F, 0.5F, 0.0F, "middle cell");
    expectVec3(quads[4].axisX, 3.0F, 0.0F, 0.0F, "middle width");
    expectVec3(quads[4].axisY, 0.0F, 1.0F, 0.0F, "middle height");
    expectVec2(quads[4].uv0, 16.0F / 256.0F, 48.0F / 128.0F, "middle uv0");
    expectVec2(quads[4].uv1, 48.0F / 256.0F, 16.0F / 128.0F, "middle uv1");
    // The top-right cell ends at the sprite's corner.
    expectVec3(quads[8].origin, 3.5F, 1.5F, 0.0F, "top-right cell");

    // Only left and right borders: three cells across.
    SpriteRenderer bar = panel;
    bar.borderTop = 0;
    bar.borderBottom = 0;
    quads.clear();
    buildSpriteQuads(bar, nullptr, c_texture, identity(), 0.0, 0, quads);
    EXPECT_EQ(quads.size(), 3U);

    // Smaller than its borders: they shrink evenly, the middle column and row vanish.
    SpriteRenderer small = panel;
    small.width = 0.5F;
    small.height = 0.5F;
    quads.clear();
    buildSpriteQuads(small, nullptr, c_texture, identity(), 0.0, 0, quads);
    ASSERT_EQ(quads.size(), 4U);
    expectVec3(quads[0].axisX, 0.25F, 0.0F, 0.0F, "shrunk border");
}

// T4: sprites gathered from a scene: those with a texture the lookup finds and a world transform; their animations
//     follow the clock.
TEST(Sprites, GatheredFromAScene)
{
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const AssetId sheet = ids.next<IdKind::Asset>();
    const AssetId missing = ids.next<IdKind::Asset>();
    const auto add = [&scene](const SpriteRenderer& sprite, bool placed)
    {
        const entt::entity entity = scene.create();
        if (placed)
        {
            scene.registry().emplace<Scene::WorldTransform>(entity, Scene::WorldTransform{identity()});
        }
        scene.registry().emplace<SpriteRenderer>(entity, sprite);
        return entity;
    };
    const entt::entity drawn = add({.texture = sheet}, true);
    scene.registry().emplace<SpriteAnimation>(drawn, SpriteAnimation{.columns = 4, .rows = 2, .frameCount = 8});
    add({.texture = missing}, true); // its texture can't be loaded
    add({.texture = sheet}, false);  // no world transform yet
    add({}, true);                   // no texture
    std::vector<AssetId> asked;
    const SpriteTextureLookup lookup = [&](AssetId texture) -> std::optional<SpriteTexture>
    {
        asked.push_back(texture);
        return texture == sheet ? std::optional{c_texture} : std::nullopt;
    };
    std::vector<SpriteQuad> quads{SpriteQuad{}}; // cleared first
    gatherSprites(scene, lookup, 0.2, quads);
    ASSERT_EQ(quads.size(), 1U);
    EXPECT_EQ(quads[0].entity, static_cast<std::uint32_t>(drawn));
    // 0.2 s at 12 frames per second: frame 2, the third of the top row.
    expectVec2(quads[0].uv0, 128.0F / 256.0F, 64.0F / 128.0F, "frame 2");
    EXPECT_EQ(asked.size(), 2U) << "only sprites with a texture and a transform are looked up";
}

// T5: drawing order: sorting layer, then order, then farthest from the camera first, then entity; a sliced sprite's
//     cells keep their order.
TEST(Sprites, SortOrder)
{
    const auto at = [](float z, std::int32_t layer, std::int32_t order, std::uint32_t entity)
    {
        return SpriteQuad{.origin = {0.0F, 0.0F, z},
                          .axisX = {1.0F, 0.0F, 0.0F},
                          .axisY = {0.0F, 1.0F, 0.0F},
                          .sortingLayer = layer,
                          .order = order,
                          .entity = entity};
    };
    std::vector<SpriteQuad> quads{at(1.0F, 1, 0, 1), at(5.0F, 0, 0, 2), at(9.0F, 0, 0, 3),
                                  at(2.0F, 0, 1, 4), at(5.0F, 0, 0, 5), at(-3.0F, -1, 7, 6)};
    sortSprites(quads, Math::Vec3{0.0F, 0.0F, -10.0F}, Math::Vec3{0.0F, 0.0F, 1.0F});
    std::vector<std::uint32_t> order;
    for (const SpriteQuad& quad : quads)
    {
        order.push_back(quad.entity);
    }
    // Layer -1 first; in layer 0 order 0 before order 1, and within order 0 the farthest (z 9) first, then the two at
    // z 5 by entity; layer 1 last.
    EXPECT_EQ(order, (std::vector<std::uint32_t>{6, 3, 2, 5, 4, 1}));
}

// T6: both components round-trip through a scene file, with their enums by name, and the renderer's registration
//     includes them.
TEST(Sprites, ComponentsRoundTrip)
{
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logSystem.createLogger("Engine");
    Jobs::JobSystem jobs{{.threadCount = 1}, log};
    UuidGenerator ids;
    Scene::ComponentRegistry components;
    Scene::registerSceneComponents(components);
    registerRenderComponents(components);
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    components.registerAll(scene);
    const AssetId texture = ids.next<IdKind::Asset>();
    const entt::entity entity = scene.create();
    scene.registry().emplace<SpriteRenderer>(entity, SpriteRenderer{.texture = texture,
                                                                    .color = Math::Color{1.0F, 0.5F, 0.25F, 0.75F},
                                                                    .regionX = 8,
                                                                    .regionWidth = 32,
                                                                    .pixelsPerUnit = 16.0F,
                                                                    .pivotY = 0.0F,
                                                                    .flipX = true,
                                                                    .sortingLayer = 2,
                                                                    .order = -1,
                                                                    .filter = SpriteFilter::Nearest,
                                                                    .drawMode = SpriteDrawMode::Sliced,
                                                                    .width = 3.0F,
                                                                    .borderLeft = 4});
    scene.registry().emplace<SpriteAnimation>(
        entity, SpriteAnimation{.columns = 6, .frameCount = 6, .framesPerSecond = 8.0F, .loop = false});
    const Result<std::string> text = Assets::writeScene(scene, components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.SpriteRenderer]"), std::string::npos) << *text;
    EXPECT_NE(text->find("\"nearest\""), std::string::npos) << *text;
    EXPECT_NE(text->find("\"sliced\""), std::string::npos) << *text;

    Scene::Scene copy{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy transforms{copy, jobs};
    components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, transforms, components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(scene.idOf(entity));
    ASSERT_TRUE(found);
    const SpriteRenderer& sprite = copy.registry().get<SpriteRenderer>(*found);
    EXPECT_EQ(sprite.texture, texture);
    EXPECT_FLOAT_EQ(sprite.color.g, 0.5F);
    EXPECT_EQ(sprite.regionX, 8);
    EXPECT_EQ(sprite.regionWidth, 32);
    EXPECT_FLOAT_EQ(sprite.pixelsPerUnit, 16.0F);
    EXPECT_FLOAT_EQ(sprite.pivotY, 0.0F);
    EXPECT_TRUE(sprite.flipX);
    EXPECT_EQ(sprite.sortingLayer, 2);
    EXPECT_EQ(sprite.order, -1);
    EXPECT_EQ(sprite.filter, SpriteFilter::Nearest);
    EXPECT_EQ(sprite.drawMode, SpriteDrawMode::Sliced);
    EXPECT_FLOAT_EQ(sprite.width, 3.0F);
    EXPECT_EQ(sprite.borderLeft, 4);
    const SpriteAnimation& animation = copy.registry().get<SpriteAnimation>(*found);
    EXPECT_EQ(animation.columns, 6);
    EXPECT_EQ(animation.frameCount, 6);
    EXPECT_FLOAT_EQ(animation.framesPerSecond, 8.0F);
    EXPECT_FALSE(animation.loop);
}

// #258 T1: a tilemap is one quad per non-empty cell, its top-left corner at the entity, rows going down; tiles are
// numbered across the tileset (with its spacing); empty, unknown and missing cells draw nothing.
TEST(Sprites, TilemapQuads)
{
    // A 3 × 2 map on a 34 × 16 tileset of 16-pixel tiles with 2 pixels between them: two tiles, 0 and 1.
    const Tilemap map{.tileWidth = 16,
                      .tileHeight = 16,
                      .spacing = 2,
                      .width = 3,
                      .height = 2,
                      .cellSize = 0.5F,
                      .tiles = {0, -1, 1, 1, 7}, // the last cell missing; 7 isn't in the tileset
                      .sortingLayer = 4};
    EXPECT_EQ(tileAt(map, 0, 0), 0);
    EXPECT_EQ(tileAt(map, 1, 0), -1);
    EXPECT_EQ(tileAt(map, 2, 1), -1) << "past the end of the list: empty";
    EXPECT_EQ(tileAt(map, 3, 0), -1) << "outside the map";
    std::vector<SpriteQuad> quads;
    buildTilemapQuads(map, SpriteTexture{.heapIndex = 3, .width = 34, .height = 16}, identity(), 5, quads);
    ASSERT_EQ(quads.size(), 3U) << "tiles 0, 1 and 1";
    // Cell (0, 0): x 0 to 0.5, y −0.5 to 0; tile 0's pixels 0–16.
    expectVec3(quads[0].origin, 0.0F, -0.5F, 0.0F, "cell (0, 0)");
    expectVec3(quads[0].axisX, 0.5F, 0.0F, 0.0F, "cell width");
    expectVec2(quads[0].uv0, 0.0F, 1.0F, "tile 0 uv0");
    expectVec2(quads[0].uv1, 16.0F / 34.0F, 0.0F, "tile 0 uv1");
    // Cell (2, 0): tile 1, 18 pixels in (16 + the spacing).
    expectVec3(quads[1].origin, 1.0F, -0.5F, 0.0F, "cell (2, 0)");
    expectVec2(quads[1].uv0, 18.0F / 34.0F, 1.0F, "tile 1 uv0");
    // Cell (0, 1): one row down.
    expectVec3(quads[2].origin, 0.0F, -1.0F, 0.0F, "cell (0, 1)");
    EXPECT_EQ(quads[2].sortingLayer, 4);
    EXPECT_EQ(quads[2].entity, 5U);
    EXPECT_EQ(quads[2].filter, SpriteFilter::Nearest) << "pixel art by default";

    // A size typed far too large costs only the listed cells, not a loop over a trillion empty ones.
    Tilemap huge = map;
    huge.width = 1'000'000;
    huge.height = 1'000'000;
    huge.tiles = {1};
    quads.clear();
    buildTilemapQuads(huge, SpriteTexture{.heapIndex = 3, .width = 34, .height = 16}, identity(), 5, quads);
    ASSERT_EQ(quads.size(), 1U);
}

// #258 T2: a Tilemap round-trips through a scene file, its tiles written as whole numbers, a fixed count per line.
TEST(Sprites, TilemapRoundTrip)
{
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logSystem.createLogger("Engine");
    Jobs::JobSystem jobs{{.threadCount = 1}, log};
    UuidGenerator ids;
    Scene::ComponentRegistry components;
    Scene::registerSceneComponents(components);
    registerRenderComponents(components);
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    components.registerAll(scene);
    Tilemap map{.tileset = ids.next<IdKind::Asset>(), .width = 40, .height = 2, .tiles = {}};
    for (int i = 0; i < 80; ++i)
    {
        map.tiles.push_back(i % 5 - 1);
    }
    const entt::entity entity = scene.create();
    scene.registry().emplace<Tilemap>(entity, map);
    const Result<std::string> text = Assets::writeScene(scene, components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("tiles = [\n    -1, 0, 1, 2, 3, -1,"), std::string::npos) << *text;
    EXPECT_EQ(text->find("-1.0"), std::string::npos) << "whole numbers, not floats";

    Scene::Scene copy{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy transforms{copy, jobs};
    components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, transforms, components);
    ASSERT_TRUE(read) << read.error().message;
    const Tilemap& loaded = copy.registry().get<Tilemap>(*copy.find(scene.idOf(entity)));
    EXPECT_EQ(loaded.tiles, map.tiles);
    EXPECT_EQ(loaded.width, 40);
    EXPECT_EQ(loaded.tileset, map.tileset);
}

namespace
{
/// @brief The frustum of a camera at z = −10 looking along +Z with an orthographic view of x in [left, right] and y in
///        [bottom, top].
Math::Frustum orthographicFrustum(float left, float right, float bottom, float top)
{
    using namespace DirectX;
    return Math::frustumFromMatrix(
        XMMatrixMultiply(XMMatrixTranslation(0.0F, 0.0F, 10.0F),
                         XMMatrixOrthographicOffCenterLH(left, right, bottom, top, 0.1F, 100.0F)));
}

/// @brief A quad of `size` × `size` at (x, y) in the XY plane.
SpriteQuad squareAt(float x, float y, float size, std::uint32_t entity)
{
    return SpriteQuad{
        .origin = {x, y, 0.0F}, .axisX = {size, 0.0F, 0.0F}, .axisY = {0.0F, size, 0.0F}, .entity = entity};
}

/// @brief Quads' corners as sortable tuples, to compare two lists whatever their order.
std::vector<std::tuple<float, float, float, std::uint32_t>> cornersOf(const std::vector<SpriteQuad>& quads)
{
    std::vector<std::tuple<float, float, float, std::uint32_t>> corners;
    for (const SpriteQuad& quad : quads)
    {
        corners.emplace_back(quad.origin.x, quad.origin.y, quad.uv0.x, quad.entity);
    }
    std::ranges::sort(corners);
    return corners;
}

} // namespace

// #272 T1: a quad's box holds its four corners, also turned; culling keeps quads inside or partly inside the frustum,
//          in their order, and drops those completely outside.
TEST(Sprites, QuadBoundsAndCulling)
{
    const SpriteQuad turned{.origin = {1.0F, 1.0F, 0.0F}, .axisX = {1.0F, 1.0F, 0.0F}, .axisY = {-1.0F, 1.0F, 2.0F}};
    const Math::MinMax box = spriteQuadBounds(turned);
    expectVec3(box.min, 0.0F, 1.0F, 0.0F, "min");
    expectVec3(box.max, 2.0F, 3.0F, 2.0F, "max");

    const Math::Frustum frustum = orthographicFrustum(-5.0F, 5.0F, -3.0F, 3.0F);
    const std::vector<SpriteQuad> quads{squareAt(0.0F, 0.0F, 1.0F, 1),   // inside
                                        squareAt(4.5F, 0.0F, 1.0F, 2),   // across the right edge
                                        squareAt(6.0F, 0.0F, 1.0F, 3),   // right of it
                                        squareAt(0.0F, -4.5F, 1.0F, 4),  // below
                                        squareAt(-5.5F, 2.5F, 1.0F, 5)}; // across the top-left corner
    std::vector<SpriteQuad> visible{squareAt(9.0F, 9.0F, 1.0F, 9)};      // appended to, not cleared
    cullSprites(quads, frustum, visible);
    std::vector<std::uint32_t> entities;
    for (const SpriteQuad& quad : visible)
    {
        entities.push_back(quad.entity);
    }
    EXPECT_EQ(entities, (std::vector<std::uint32_t>{9, 1, 2, 5}));
}

// #272 T2: a tilemap is gathered in chunks of 32 × 32 cells (empty chunks left out) holding exactly the quads
//          buildTilemapQuads() makes; culling the list per camera gives the same quads as culling every quad, and
//          skips chunks out of view.
TEST(Sprites, TilemapsInChunks)
{
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const AssetId sheet = ids.next<IdKind::Asset>();
    // 70 × 40 cells: chunks 3 across and 2 down, but the bottom-right one (columns 64..69, rows 32..39) is left empty.
    Tilemap map{.tileset = sheet, .width = 70, .height = 40, .tiles = {}};
    for (int row = 0; row < 40; ++row)
    {
        for (int column = 0; column < 70; ++column)
        {
            map.tiles.push_back(row >= 32 && column >= 64 ? -1 : (row + column) % 8);
        }
    }
    const entt::entity entity = scene.create();
    scene.registry().emplace<Scene::WorldTransform>(entity, Scene::WorldTransform{identity()});
    scene.registry().emplace<Tilemap>(entity, map);
    const entt::entity hero = scene.create();
    scene.registry().emplace<Scene::WorldTransform>(hero, Scene::WorldTransform{identity()});
    scene.registry().emplace<SpriteRenderer>(hero, SpriteRenderer{.texture = sheet});
    const SpriteTextureLookup lookup = [](AssetId) -> std::optional<SpriteTexture>
    {
        return c_texture;
    };

    SpriteGatherer gatherer;
    SpriteList list;
    gatherer.gather(scene, lookup, 0.0, list);
    ASSERT_EQ(list.sprites.size(), 1U);
    ASSERT_EQ(list.tilemaps.size(), 1U);
    const SpriteTilemap& tiles = *list.tilemaps[0];
    EXPECT_EQ(tiles.entity, static_cast<std::uint32_t>(entity));
    EXPECT_EQ(tiles.chunks.size(), 5U) << "six chunks, one empty";
    std::vector<SpriteQuad> expected;
    buildTilemapQuads(map, c_texture, identity(), static_cast<std::uint32_t>(entity), expected);
    EXPECT_EQ(tiles.quadCount, expected.size());
    EXPECT_EQ(spriteQuadCount(list), expected.size() + 1);
    // The map's top-left corner is at the origin, rows going down: x 0..70, y −40..0.
    expectVec3(tiles.bounds.min, 0.0F, -40.0F, 0.0F, "map min");
    expectVec3(tiles.bounds.max, 70.0F, 0.0F, 0.0F, "map max");
    for (const SpriteChunk& chunk : tiles.chunks)
    {
        EXPECT_LE(chunk.quads.size(), 32U * 32U);
        EXPECT_FALSE(chunk.quads.empty());
    }

    std::vector<SpriteQuad> all;
    flattenSprites(list, all);
    std::vector<SpriteQuad> everything;
    gatherSprites(scene, lookup, 0.0, everything);
    EXPECT_EQ(cornersOf(all), cornersOf(everything)) << "the same quads as gathering them all";

    // A view of x 10..20, y −50..−35 (partly below the map): two chunks touched, one of them partly.
    const Math::Frustum frustum = orthographicFrustum(10.0F, 20.0F, -50.0F, -35.0F);
    std::vector<SpriteQuad> culled;
    cullSprites(list, frustum, culled);
    std::vector<SpriteQuad> reference;
    cullSprites(all, frustum, reference);
    EXPECT_EQ(cornersOf(culled), cornersOf(reference));
    EXPECT_LT(culled.size(), all.size() / 10) << "most of the map is out of view";
    EXPECT_FALSE(culled.empty());

    std::vector<SpriteQuad> none{squareAt(0.0F, 0.0F, 1.0F, 1)};
    cullSprites(list, orthographicFrustum(200.0F, 210.0F, 0.0F, 10.0F), none);
    EXPECT_TRUE(none.empty()) << "cleared first; nothing there";
}

// #272 T3: a tilemap is built once and reused while nothing about it changes; a changed cell, a move, another texture
//          or a removed map builds it again, and a map without its texture or transform is left out.
TEST(Sprites, TilemapsBuiltOnlyWhenChanged)
{
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const AssetId sheet = ids.next<IdKind::Asset>();
    const entt::entity entity = scene.create();
    scene.registry().emplace<Scene::WorldTransform>(entity, Scene::WorldTransform{identity()});
    scene.registry().emplace<Tilemap>(entity, Tilemap{.tileset = sheet, .width = 3, .height = 1, .tiles = {0, 1, 2}});
    SpriteTexture texture = c_texture;
    bool found = true;
    const SpriteTextureLookup lookup = [&](AssetId) -> std::optional<SpriteTexture>
    {
        return found ? std::optional{texture} : std::nullopt;
    };

    SpriteGatherer gatherer;
    SpriteList list;
    gatherer.gather(scene, lookup, 0.0, list);
    ASSERT_EQ(list.tilemaps.size(), 1U);
    const std::shared_ptr<const SpriteTilemap> first = list.tilemaps[0];
    gatherer.gather(scene, lookup, 1.0, list);
    EXPECT_EQ(gatherer.tilemapBuilds(), 1U);
    ASSERT_EQ(list.tilemaps.size(), 1U);
    EXPECT_EQ(list.tilemaps[0], first) << "the same build, shared";

    scene.registry().get<Tilemap>(entity).tiles[1] = -1;
    gatherer.gather(scene, lookup, 2.0, list);
    EXPECT_EQ(gatherer.tilemapBuilds(), 2U) << "a cell changed";
    EXPECT_EQ(list.tilemaps[0]->quadCount, 2U);
    EXPECT_EQ(first->quadCount, 3U) << "the old build isn't changed (a renderer may still hold it)";

    scene.registry().get<Scene::WorldTransform>(entity).matrix._41 = 4.0F;
    gatherer.gather(scene, lookup, 3.0, list);
    EXPECT_EQ(gatherer.tilemapBuilds(), 3U) << "moved";
    EXPECT_FLOAT_EQ(list.tilemaps[0]->bounds.min.x, 4.0F);

    texture.heapIndex = 12; // a backend switch or a reloaded texture
    gatherer.gather(scene, lookup, 4.0, list);
    EXPECT_EQ(gatherer.tilemapBuilds(), 4U) << "another texture";
    EXPECT_EQ(list.tilemaps[0]->chunks[0].quads[0].texture, 12U);

    found = false;
    gatherer.gather(scene, lookup, 5.0, list);
    EXPECT_TRUE(list.tilemaps.empty()) << "no texture: not drawn";
    found = true;
    gatherer.gather(scene, lookup, 6.0, list);
    EXPECT_EQ(gatherer.tilemapBuilds(), 5U) << "dropped while it couldn't be drawn, so built again";

    scene.registry().get<Tilemap>(entity).tiles = {-1, -1, -1};
    gatherer.gather(scene, lookup, 7.0, list);
    EXPECT_TRUE(list.tilemaps.empty()) << "an empty map isn't listed";
    scene.destroy(entity);
    gatherer.gather(scene, lookup, 8.0, list);
    EXPECT_TRUE(list.tilemaps.empty());
}

// #274 T1: a parallax layer moves by (camera − its camera) × (1 − factor) on each axis: 0 follows the camera, 1 stays
//          with the world, between them slower, above 1 the other way; Z never moves.
TEST(Sprites, ParallaxOffset)
{
    const Math::Vec3 camera{12.0F, -4.0F, -10.0F};
    expectVec3(parallaxOffset(Parallax2D{.factorX = 0.0F, .factorY = 0.0F}, camera), 12.0F, -4.0F, 0.0F, "sky");
    expectVec3(parallaxOffset(Parallax2D{.factorX = 1.0F, .factorY = 1.0F}, camera), 0.0F, 0.0F, 0.0F, "world");
    expectVec3(parallaxOffset(Parallax2D{.factorX = 0.5F, .factorY = 0.25F}, camera), 6.0F, -3.0F, 0.0F, "hills");
    expectVec3(parallaxOffset(Parallax2D{.factorX = 2.0F, .factorY = 1.0F}, camera), -12.0F, 0.0F, 0.0F, "foreground");
    expectVec3(parallaxOffset(Parallax2D{.factorX = 0.0F, .factorY = 0.0F, .cameraX = 12.0F, .cameraY = -4.0F}, camera),
               0.0F, 0.0F, 0.0F, "at the camera it was laid out for");
}

// #274 T2: sprites and tilemaps under a Parallax2D (on themselves or any parent) are gathered into that entity's
//          layer, the nearest one winning, and not into the plain lists; the layer's box holds them all.
TEST(Sprites, ParallaxLayersFromAncestors)
{
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    auto& registry = scene.registry();
    const AssetId sheet = ids.next<IdKind::Asset>();
    const SpriteTextureLookup lookup = [](AssetId) -> std::optional<SpriteTexture>
    {
        return c_texture;
    };
    const auto placed = [&](float x, entt::entity parent)
    {
        const entt::entity entity = scene.create();
        Math::Mat4 world = identity();
        world._41 = x;
        registry.emplace<Scene::WorldTransform>(entity, Scene::WorldTransform{world});
        if (parent != entt::null)
        {
            registry.emplace<Scene::Parent>(entity, Scene::Parent{parent});
        }
        return entity;
    };
    const entt::entity far = scene.create();
    registry.emplace<Parallax2D>(far, Parallax2D{.factorX = 0.25F});
    const entt::entity hill = placed(0.0F, far);
    registry.emplace<SpriteRenderer>(hill, SpriteRenderer{.texture = sheet});
    const entt::entity ground = placed(10.0F, hill); // a grandchild: still the far layer
    registry.emplace<Tilemap>(ground, Tilemap{.tileset = sheet, .width = 2, .height = 1, .tiles = {0, 1}});
    const entt::entity near = placed(0.0F, far); // its own Parallax2D is nearer than the parent's
    registry.emplace<Parallax2D>(near, Parallax2D{.factorX = 2.0F});
    registry.emplace<SpriteRenderer>(near, SpriteRenderer{.texture = sheet});
    const entt::entity plain = placed(-5.0F, entt::null);
    registry.emplace<SpriteRenderer>(plain, SpriteRenderer{.texture = sheet});
    const entt::entity empty = scene.create(); // a layer with nothing to draw isn't listed
    registry.emplace<Parallax2D>(empty);

    SpriteGatherer gatherer;
    SpriteList list;
    gatherer.gather(scene, lookup, 0.0, list);
    ASSERT_EQ(list.sprites.size(), 1U);
    EXPECT_EQ(list.sprites[0].entity, static_cast<std::uint32_t>(plain));
    EXPECT_TRUE(list.tilemaps.empty());
    ASSERT_EQ(list.layers.size(), 2U);
    const auto layerOf = [&](entt::entity entity) -> const SpriteLayer*
    {
        for (const SpriteLayer& layer : list.layers)
        {
            if (layer.entity == static_cast<std::uint32_t>(entity))
            {
                return &layer;
            }
        }
        return nullptr;
    };
    const SpriteLayer* farLayer = layerOf(far);
    ASSERT_NE(farLayer, nullptr);
    EXPECT_FLOAT_EQ(farLayer->parallax.factorX, 0.25F);
    ASSERT_EQ(farLayer->sprites.size(), 1U);
    EXPECT_EQ(farLayer->sprites[0].entity, static_cast<std::uint32_t>(hill));
    ASSERT_EQ(farLayer->tilemaps.size(), 1U);
    EXPECT_EQ(farLayer->tilemaps[0]->entity, static_cast<std::uint32_t>(ground));
    // The 2.56-unit sprite centred on 0 and the two-cell map from x = 10.
    EXPECT_NEAR(farLayer->bounds.min.x, -1.28F, 1e-5F);
    EXPECT_NEAR(farLayer->bounds.max.x, 12.0F, 1e-5F);
    const SpriteLayer* nearLayer = layerOf(near);
    ASSERT_NE(nearLayer, nullptr);
    EXPECT_FLOAT_EQ(nearLayer->parallax.factorX, 2.0F);
    EXPECT_EQ(nearLayer->sprites.size(), 1U);
    EXPECT_EQ(spriteQuadCount(list), 5U);
    std::vector<SpriteQuad> all;
    flattenSprites(list, all);
    EXPECT_EQ(all.size(), 5U);
}

namespace
{
/// @brief A list with one layer holding one unit square at the origin.
SpriteList oneLayer(const Parallax2D& parallax)
{
    SpriteList list;
    SpriteLayer layer;
    layer.entity = 3;
    layer.parallax = parallax;
    layer.sprites = {squareAt(0.0F, 0.0F, 1.0F, 4)};
    layer.bounds = spriteQuadBounds(layer.sprites[0]);
    list.layers.push_back(std::move(layer));
    return list;
}
} // namespace

// #274 T3: a layer is culled where the camera will draw it: one that follows the camera (factor 0) stays in view
//          however far the camera goes, moved with it; without a camera (the editor's view) it's where it was placed.
TEST(Sprites, ParallaxCulledAtOffset)
{
    const SpriteList sky = oneLayer(Parallax2D{.factorX = 0.0F, .factorY = 0.0F});
    const Math::Frustum away = orthographicFrustum(15.0F, 25.0F, 7.0F, 13.0F);
    const Math::Vec3 camera{20.0F, 10.0F, -10.0F};
    std::vector<SpriteQuad> visible;
    cullSprites(sky, away, visible, camera);
    ASSERT_EQ(visible.size(), 1U);
    expectVec3(visible[0].origin, 20.0F, 10.0F, 0.0F, "moved with the camera");
    expectVec3(visible[0].axisX, 1.0F, 0.0F, 0.0F, "same size");
    cullSprites(sky, away, visible);
    EXPECT_TRUE(visible.empty()) << "without a camera it's at the origin, out of this view";
    cullSprites(sky, orthographicFrustum(-5.0F, 5.0F, -3.0F, 3.0F), visible);
    ASSERT_EQ(visible.size(), 1U);
    expectVec3(visible[0].origin, 0.0F, 0.0F, 0.0F, "as placed");

    const SpriteList world = oneLayer(Parallax2D{.factorX = 1.0F, .factorY = 1.0F});
    cullSprites(world, away, visible, camera);
    EXPECT_TRUE(visible.empty()) << "factor 1 stays with the world, out of view";
    const SpriteList half = oneLayer(Parallax2D{.factorX = 0.5F, .factorY = 0.5F, .cameraX = -20.0F});
    cullSprites(half, orthographicFrustum(15.0F, 25.0F, 2.0F, 8.0F), visible, camera);
    ASSERT_EQ(visible.size(), 1U);
    expectVec3(visible[0].origin, 20.0F, 5.0F, 0.0F, "half of (40, 10)");
}

// #274 T4: a repeating layer is drawn again every repeatWidth (and repeatHeight) units, as many copies as the view
//          needs wherever the camera is, and no copy outside it.
TEST(Sprites, ParallaxRepeatCoversView)
{
    const SpriteList strip = oneLayer(Parallax2D{.factorX = 1.0F, .factorY = 1.0F, .repeatWidth = 2.0F});
    std::vector<SpriteQuad> visible;
    cullSprites(strip, orthographicFrustum(995.5F, 1004.5F, -3.0F, 3.0F), visible, Math::Vec3{1000.0F, 0.0F, -10.0F});
    std::vector<float> xs;
    for (const SpriteQuad& quad : visible)
    {
        xs.push_back(quad.origin.x);
        EXPECT_FLOAT_EQ(quad.origin.y, 0.0F) << "repeated across only";
    }
    std::ranges::sort(xs);
    EXPECT_EQ(xs, (std::vector<float>{996.0F, 998.0F, 1000.0F, 1002.0F, 1004.0F}));

    const SpriteList tiles =
        oneLayer(Parallax2D{.factorX = 1.0F, .factorY = 1.0F, .repeatWidth = 2.0F, .repeatHeight = 3.0F});
    cullSprites(tiles, orthographicFrustum(-5.5F, 5.5F, -3.5F, 3.5F), visible, Math::Vec3{0.0F, 0.0F, -10.0F});
    EXPECT_EQ(visible.size(), 18U) << "x copies -6 to 4 (six), y copies -3 to 3 (three)";
}

// #274 T5: Parallax2D is saved in scene files and read back unchanged.
TEST(Sprites, ParallaxComponentRoundTrip)
{
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logSystem.createLogger("Engine");
    Jobs::JobSystem jobs{{.threadCount = 1}, log};
    UuidGenerator ids;
    Scene::ComponentRegistry components;
    Scene::registerSceneComponents(components);
    registerRenderComponents(components);
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    components.registerAll(scene);
    const entt::entity entity = scene.create();
    scene.registry().emplace<Parallax2D>(entity, Parallax2D{.factorX = 0.2F,
                                                            .factorY = 1.5F,
                                                            .cameraX = 3.0F,
                                                            .cameraY = -2.0F,
                                                            .repeatWidth = 40.0F,
                                                            .repeatHeight = 0.0F});
    const Result<std::string> text = Assets::writeScene(scene, components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.Parallax2D]"), std::string::npos) << *text;

    Scene::Scene copy{ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy transforms{copy, jobs};
    components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, transforms, components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(scene.idOf(entity));
    ASSERT_TRUE(found);
    const Parallax2D& parallax = copy.registry().get<Parallax2D>(*found);
    EXPECT_FLOAT_EQ(parallax.factorX, 0.2F);
    EXPECT_FLOAT_EQ(parallax.factorY, 1.5F);
    EXPECT_FLOAT_EQ(parallax.cameraX, 3.0F);
    EXPECT_FLOAT_EQ(parallax.cameraY, -2.0F);
    EXPECT_FLOAT_EQ(parallax.repeatWidth, 40.0F);
    EXPECT_FLOAT_EQ(parallax.repeatHeight, 0.0F);
}
