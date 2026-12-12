/// @file
/// @brief Tests for building the UI's quads: drawing order across canvases and siblings, solid, simple and 9-sliced
///        images, and finding the element under a point.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>

#include <gtest/gtest.h>

#include <optional>
#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

// T8: quads come canvas by canvas (by sort order), then in hierarchy order (siblings by their order); an image
//     without a texture is a solid quad; a 9-sliced image gives nine quads whose borders keep their size; a point
//     finds the topmost element under it.
TEST(UiDraw, OrderAndSlices)
{
    Testing::UiTestScene ui;
    const UiCanvas pixels{.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F};
    UiCanvas top = pixels;
    top.sortOrder = 1;
    const entt::entity topCanvas = ui.canvas(top);
    const entt::entity bottomCanvas = ui.canvas(pixels);
    const auto image = [&](entt::entity parent, const UiRect& rect, const UiImage& look)
    {
        const entt::entity entity = ui.element(parent, rect);
        ui.scene.registry().emplace<UiImage>(entity, look);
        return entity;
    };
    const AssetId texture = ui.ids.next<IdKind::Asset>();
    const AssetId missing = ui.ids.next<IdKind::Asset>();
    const entt::entity overlay = image(topCanvas, {.width = 400.0F, .height = 400.0F}, {});
    const entt::entity later = image(bottomCanvas, {.x = 50.0F, .width = 100.0F, .height = 100.0F, .order = 1}, {});
    const entt::entity earlier = image(bottomCanvas, {.width = 100.0F, .height = 100.0F}, {});
    const entt::entity child = image(earlier, {.width = 10.0F, .height = 10.0F}, {});
    const entt::entity sliced = image(bottomCanvas, {.x = 100.0F, .width = 200.0F, .height = 100.0F, .order = 2},
                                      {.texture = texture,
                                       .mode = UiImageMode::Sliced,
                                       .borderLeft = 16,
                                       .borderRight = 16,
                                       .borderTop = 16,
                                       .borderBottom = 16});
    image(bottomCanvas, {.x = -150.0F, .width = 50.0F, .height = 50.0F, .order = 3},
          {.texture = missing}); // its texture can't be loaded: nothing drawn

    std::vector<UiElement> elements;
    layoutUi(ui.scene, 400.0F, 400.0F, elements);
    const UiTextureLookup textures = [&](AssetId id) -> std::optional<UiTexture>
    {
        return id == texture ? std::optional{UiTexture{.heapIndex = 5, .width = 64, .height = 64}} : std::nullopt;
    };
    const UiFontLookup fonts = [](AssetId)
    {
        return std::optional<UiFont>{};
    };
    std::vector<UiQuad> quads{UiQuad{}}; // cleared first
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    ASSERT_EQ(quads.size(), 13U) << "three solid, nine slices, one overlay";
    EXPECT_EQ(quads[0].entity, static_cast<std::uint32_t>(earlier)) << "the lower canvas first, order 0 first";
    EXPECT_EQ(quads[1].entity, static_cast<std::uint32_t>(child)) << "then its child";
    EXPECT_EQ(quads[2].entity, static_cast<std::uint32_t>(later));
    EXPECT_EQ(quads[3].entity, static_cast<std::uint32_t>(sliced));
    EXPECT_EQ(quads[12].entity, static_cast<std::uint32_t>(overlay)) << "the higher canvas last, on top";
    EXPECT_EQ(quads[0].kind, UiQuadKind::Solid);

    // The slices: corners 16 × 16 pixels, the middle stretched; UVs at a quarter of the 64-pixel texture.
    const UiQuad& corner = quads[3];
    const UiQuad& middle = quads[7];
    const UiQuad& last = quads[11];
    EXPECT_EQ(corner.kind, UiQuadKind::Image);
    EXPECT_EQ(corner.texture, 5U);
    EXPECT_FLOAT_EQ(corner.box.x, 200.0F);
    EXPECT_FLOAT_EQ(corner.box.y, 150.0F);
    EXPECT_FLOAT_EQ(corner.box.width, 16.0F);
    EXPECT_FLOAT_EQ(corner.uv1.x, 0.25F);
    EXPECT_FLOAT_EQ(middle.box.width, 168.0F);
    EXPECT_FLOAT_EQ(middle.box.height, 68.0F);
    EXPECT_FLOAT_EQ(middle.uv0.x, 0.25F);
    EXPECT_FLOAT_EQ(middle.uv1.y, 0.75F);
    EXPECT_FLOAT_EQ(last.box.x + last.box.width, 400.0F);
    EXPECT_FLOAT_EQ(last.uv1.x, 1.0F);

    // A box narrower than both borders shrinks them in proportion.
    ui.scene.registry().get<UiRect>(sliced).width = 20.0F;
    layoutUi(ui.scene, 400.0F, 400.0F, elements);
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    EXPECT_FLOAT_EQ(quads[3].box.width, 10.0F) << "two 16-pixel borders in 20 pixels";

    // The point under the cursor: the topmost element there; canvases themselves are never hit.
    EXPECT_EQ(elementAt(elements, 200.0F, 200.0F), overlay);
    ui.scene.registry().get<UiRect>(overlay).visible = false;
    layoutUi(ui.scene, 400.0F, 400.0F, elements);
    EXPECT_EQ(elementAt(elements, 197.0F, 200.0F), child) << "the child is drawn over its parent";
    EXPECT_EQ(elementAt(elements, 220.0F, 200.0F), later) << "the later sibling over the earlier";
    EXPECT_EQ(elementAt(elements, 5.0F, 5.0F), entt::entity{entt::null}) << "only canvases there";
}
