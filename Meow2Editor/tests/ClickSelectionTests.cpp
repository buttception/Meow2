/// @file
/// @brief Tests for ClickSelection: what a click in the editor viewport selects from the surfaces under it.

#include "Editing/ClickSelection.h"
#include "Viewports/EditorRenderer.h"
#include "Viewports/EditorWorld.h"

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <initializer_list>
#include <memory>
#include <memory_resource>
#include <span>
#include <vector>

namespace
{
using Meow2::EntityId;
using Meow2::Editor::ClickSelection;
} // namespace

TEST(ViewportPickingTest, ClicksSelect)
{
    Meow2::UuidGenerator ids;
    Meow2::Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const entt::entity near = scene.create("Near");
    const entt::entity middle = scene.create("Middle");
    const entt::entity far = scene.create("Far");
    const entt::entity gone = scene.create("Gone");
    const auto idOf = [&scene](entt::entity entity)
    {
        return scene.registry().get<Meow2::Scene::IdComponent>(entity).id;
    };
    const EntityId nearId = idOf(near);
    const EntityId middleId = idOf(middle);
    const EntityId farId = idOf(far);
    scene.destroy(gone);

    // The pick's entities, nearest first: an entity in two parts is listed once, gone and null ones are skipped.
    const std::vector<entt::entity> picked{near, gone, near, middle, entt::null, far};
    const std::vector<EntityId> hits = ClickSelection::resolve(scene, picked);
    ASSERT_EQ(hits, (std::vector<EntityId>{nearId, middleId, farId}));

    ClickSelection clicks;
    // A click selects the nearest; the same spot again steps behind it, and wraps round.
    std::vector<EntityId> selection = clicks.click({}, hits, 100, 50, false);
    EXPECT_EQ(selection, std::vector<EntityId>{nearId});
    selection = clicks.click(selection, hits, 101, 49, false);
    EXPECT_EQ(selection, std::vector<EntityId>{middleId}) << "within two pixels: the next one";
    selection = clicks.click(selection, hits, 100, 50, false);
    EXPECT_EQ(selection, std::vector<EntityId>{farId});
    selection = clicks.click(selection, hits, 100, 50, false);
    EXPECT_EQ(selection, std::vector<EntityId>{nearId}) << "wraps round";

    // Elsewhere, or with other hits under it, starts again from the nearest.
    selection = clicks.click(selection, hits, 100, 50, false); // middle
    selection = clicks.click(selection, hits, 140, 50, false);
    EXPECT_EQ(selection, std::vector<EntityId>{nearId}) << "another spot";
    const std::vector<EntityId> others{middleId, farId};
    selection = clicks.click(selection, others, 140, 50, false);
    EXPECT_EQ(selection, std::vector<EntityId>{middleId}) << "something else under the cursor";

    // Ctrl adds and removes; on nothing it keeps the selection.
    selection = clicks.click(std::vector<EntityId>{farId}, std::vector<EntityId>{nearId}, 10, 10, true);
    EXPECT_EQ(selection, (std::vector<EntityId>{farId, nearId}));
    selection = clicks.click(selection, std::vector<EntityId>{farId}, 300, 300, true);
    EXPECT_EQ(selection, std::vector<EntityId>{nearId}) << "already selected: removed";
    selection = clicks.click(selection, {}, 300, 300, true);
    EXPECT_EQ(selection, std::vector<EntityId>{nearId}) << "Ctrl on nothing changes nothing";

    // A plain click on nothing clears it.
    selection = clicks.click(selection, {}, 300, 300, false);
    EXPECT_TRUE(selection.empty());
}

// #260: a pick's records become hits: each mesh and sprite once; what covers the cursor first; then meshes by depth
// and sprites by draw order, interleaved by depth, so a mesh in front of sprites comes before them and one behind
// after, while sprites on one plane keep the order they're drawn in.
TEST(ViewportPickingTest, OrdersMeshesAndSprites)
{
    using Meow2::Editor::PickHit;
    const std::vector<PickHit> records{
        {.instance = 1, .depth = 0.5F, .distance = 0, .sprite = 0},  // mesh 1, in front of the plane
        {.instance = 20, .depth = 0.3F, .distance = 0, .sprite = 1}, // sprite entity 20, drawn first
        {.instance = 21, .depth = 0.3F, .distance = 1, .sprite = 2}, // sprite 21, drawn second: beside the cursor...
        {.instance = 21, .depth = 0.3F, .distance = 0, .sprite = 3}, // ...and over it (another tile of its map)
        {.instance = 2, .depth = 0.1F, .distance = 0, .sprite = 0},  // mesh 2, behind the plane
        {.instance = 22, .depth = 0.9F, .distance = 4, .sprite = 4}, // sprite 22, nearest but only near the cursor
        {.instance = 1, .depth = 0.4F, .distance = 0, .sprite = 0},  // mesh 1's back face
    };
    const std::vector<PickHit> hits = Meow2::Editor::orderPickHits(records);
    std::vector<std::uint32_t> order;
    for (const PickHit& hit : hits)
    {
        order.push_back(hit.instance);
    }
    EXPECT_EQ(order, (std::vector<std::uint32_t>{1, 21, 20, 2, 22}));
    ASSERT_EQ(hits.size(), 5U);
    EXPECT_FLOAT_EQ(hits[0].depth, 0.5F) << "a mesh at its nearest";
    EXPECT_EQ(hits[1].distance, 0U) << "a sprite at its record over the cursor";
    EXPECT_EQ(hits[1].sprite, 3U);
    EXPECT_TRUE(Meow2::Editor::orderPickHits({}).empty());
}

// #266 T2: the sprites outlined are those selected or under a selected entity, each entity once (a Tilemap's tiles
// all name the map); others, and IDs no longer in the scene, aren't.
TEST(SelectionOutlineTest, SelectedSpritesFollowTheSelection)
{
    Meow2::UuidGenerator ids;
    Meow2::Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const entt::entity level = scene.create("Level");
    const entt::entity crate = scene.create("Crate");
    scene.registry().emplace<Meow2::Scene::Parent>(crate, Meow2::Scene::Parent{.entity = level});
    const entt::entity hero = scene.create("Hero");
    const entt::entity map = scene.create("Map");
    const auto idOf = [&scene](entt::entity entity)
    {
        return scene.registry().get<Meow2::Scene::IdComponent>(entity).id;
    };
    const auto quad = [](entt::entity entity)
    {
        return Meow2::Renderer::SpriteQuad{.entity = static_cast<std::uint32_t>(entity)};
    };
    const std::vector<Meow2::Renderer::SpriteQuad> quads{quad(crate), quad(hero), quad(map), quad(map), quad(map)};
    const auto values = [](std::initializer_list<entt::entity> entities)
    {
        std::vector<std::uint32_t> list;
        for (const entt::entity entity : entities)
        {
            list.push_back(static_cast<std::uint32_t>(entity));
        }
        return list;
    };
    using Meow2::Editor::selectedSpriteEntities;
    EXPECT_TRUE(selectedSpriteEntities(scene, quads, {}).empty());
    EXPECT_EQ(selectedSpriteEntities(scene, quads, std::vector{idOf(level)}), values({crate}))
        << "a child of the selected parent; the parent has no sprite of its own";
    EXPECT_EQ(selectedSpriteEntities(scene, quads, std::vector{idOf(map)}), values({map})) << "the map once";
    EXPECT_EQ(selectedSpriteEntities(scene, quads, std::vector{idOf(hero), idOf(map)}), values({hero, map}));
    const Meow2::EntityId gone = idOf(hero);
    scene.destroy(hero);
    // The same from a gathered list: the map is one tilemap, asked once by its entity.
    Meow2::Renderer::SpriteList list{.sprites = {quad(crate)}, .tilemaps = {}};
    auto tiles = std::make_shared<Meow2::Renderer::SpriteTilemap>();
    tiles->entity = static_cast<std::uint32_t>(map);
    tiles->quadCount = 3;
    list.tilemaps.push_back(tiles);
    EXPECT_TRUE(selectedSpriteEntities(scene, list, {}).empty());
    EXPECT_EQ(selectedSpriteEntities(scene, list, std::vector{idOf(map)}), values({map})) << "list: the map";
    EXPECT_EQ(selectedSpriteEntities(scene, list, std::vector{idOf(level), idOf(map)}), values({crate, map}))
        << "list: sprites first, then maps";
    EXPECT_TRUE(selectedSpriteEntities(scene, quads, std::vector{gone}).empty()) << "gone from the scene";
}

// #268 T1: sprite bounds: every quad's corners, or only those of an entity and what's under it (F frames a parent with
// its sprite children, a Tilemap with all its tiles); nothing when no quad counts.
TEST(SpriteBoundsTest, CoverTheQuadsOfAnEntityAndUnderIt)
{
    Meow2::UuidGenerator ids;
    Meow2::Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    const entt::entity level = scene.create("Level");
    const entt::entity crate = scene.create("Crate");
    scene.registry().emplace<Meow2::Scene::Parent>(crate, Meow2::Scene::Parent{.entity = level});
    const entt::entity hero = scene.create("Hero");
    const entt::entity map = scene.create("Map");
    const entt::entity camera = scene.create("Camera");
    const auto quad = [](entt::entity entity, float x, float y, float size)
    {
        return Meow2::Renderer::SpriteQuad{.origin = {x, y, 0.0F},
                                           .axisX = {size, 0.0F, 0.0F},
                                           .axisY = {0.0F, size, 0.0F},
                                           .entity = static_cast<std::uint32_t>(entity)};
    };
    const std::vector<Meow2::Renderer::SpriteQuad> quads{quad(crate, 1.0F, 1.0F, 1.0F), quad(hero, 5.0F, 0.0F, 2.0F),
                                                         quad(map, -3.0F, -3.0F, 1.0F), quad(map, -1.0F, -3.0F, 1.0F)};
    const auto expectBox =
        [](const std::optional<Meow2::Math::MinMax>& box, float x0, float y0, float x1, float y1, const char* what)
    {
        ASSERT_TRUE(box) << what;
        EXPECT_FLOAT_EQ(box->min.x, x0) << what;
        EXPECT_FLOAT_EQ(box->min.y, y0) << what;
        EXPECT_FLOAT_EQ(box->max.x, x1) << what;
        EXPECT_FLOAT_EQ(box->max.y, y1) << what;
    };
    using Meow2::Editor::spriteBounds;
    expectBox(spriteBounds(scene, quads), -3.0F, -3.0F, 7.0F, 2.0F, "every quad");
    expectBox(spriteBounds(scene, quads, level), 1.0F, 1.0F, 2.0F, 2.0F, "the parent: its child's sprite");
    expectBox(spriteBounds(scene, quads, map), -3.0F, -3.0F, 0.0F, -2.0F, "the map: all its tiles");
    expectBox(spriteBounds(scene, quads, hero), 5.0F, 0.0F, 7.0F, 2.0F, "the hero");
    EXPECT_FALSE(spriteBounds(scene, quads, camera)) << "no sprite there";
    EXPECT_FALSE(spriteBounds(scene, std::span<const Meow2::Renderer::SpriteQuad>{})) << "no quads";

    // The same from a gathered list, where the map is one tilemap with its box rather than tiles.
    Meow2::Renderer::SpriteList list{.sprites = {quads[0], quads[1]}, .tilemaps = {}};
    auto tiles = std::make_shared<Meow2::Renderer::SpriteTilemap>();
    tiles->entity = static_cast<std::uint32_t>(map);
    tiles->bounds = {.min = {-3.0F, -3.0F, 0.0F}, .max = {0.0F, -2.0F, 0.0F}};
    tiles->quadCount = 2;
    list.tilemaps.push_back(tiles);
    expectBox(spriteBounds(scene, list), -3.0F, -3.0F, 7.0F, 2.0F, "list: everything");
    expectBox(spriteBounds(scene, list, map), -3.0F, -3.0F, 0.0F, -2.0F, "list: the map's box");
    expectBox(spriteBounds(scene, list, level), 1.0F, 1.0F, 2.0F, 2.0F, "list: the parent");
    EXPECT_FALSE(spriteBounds(scene, list, camera)) << "list: no sprite there";
    EXPECT_FALSE(spriteBounds(scene, Meow2::Renderer::SpriteList{})) << "list: empty";
}
