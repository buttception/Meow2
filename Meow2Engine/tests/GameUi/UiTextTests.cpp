/// @file
/// @brief Tests for laying out text: wrapping, alignment, line breaks, kerning, missing characters, and clipping.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiTextLayout.h>

#include <gtest/gtest.h>

#include <optional>
#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

// T7: wrapping breaks at spaces (or inside a long word), alignment moves lines, `\n` breaks, kerning closes pairs,
//     a missing character is drawn as '?', and overflow clips the text or lets it out. With the test font at size 10
//     one atlas pixel is one screen pixel, every character is 10 wide and a line 10 high.
TEST(UiText, LayoutLines)
{
    const Assets::FontData font = Testing::testFont();
    UiTextLayout layout;

    layoutText(font, "ab cd", {.size = 10.0F, .boxWidth = 35.0F, .boxHeight = 50.0F}, layout);
    ASSERT_EQ(layout.lines, 2U) << "wrapped at the space";
    ASSERT_EQ(layout.glyphs.size(), 4U) << "the space has no glyph";
    EXPECT_FLOAT_EQ(layout.width, 20.0F);
    EXPECT_FLOAT_EQ(layout.height, 20.0F);
    EXPECT_FLOAT_EQ(layout.glyphs[0].x, 1.0F) << "the glyph's own offset";
    EXPECT_FLOAT_EQ(layout.glyphs[0].y, 0.0F) << "its top at the ascender";
    EXPECT_FLOAT_EQ(layout.glyphs[0].width, 8.0F);
    EXPECT_FLOAT_EQ(layout.glyphs[2].x, 1.0F) << "'c' starts the second line";
    EXPECT_FLOAT_EQ(layout.glyphs[2].y, 10.0F);
    EXPECT_FLOAT_EQ(layout.glyphs[0].u0, 0.1F);
    EXPECT_FLOAT_EQ(layout.glyphs[0].v1, 1.0F);

    layoutText(font, "ab cd", {.size = 10.0F, .boxWidth = 35.0F, .boxHeight = 50.0F, .alignX = UiAlignX::Center},
               layout);
    EXPECT_FLOAT_EQ(layout.glyphs[0].x, 8.5F) << "centred: (35 - 20) / 2 in";
    layoutText(
        font, "ab cd",
        {.size = 10.0F, .boxWidth = 35.0F, .boxHeight = 50.0F, .alignX = UiAlignX::Right, .alignY = UiAlignY::Bottom},
        layout);
    EXPECT_FLOAT_EQ(layout.glyphs[0].x, 16.0F) << "right-aligned";
    EXPECT_FLOAT_EQ(layout.glyphs[0].y, 30.0F) << "the block of two lines at the bottom";

    layoutText(font, "ab cd", {.size = 10.0F, .boxWidth = 35.0F, .wrap = false}, layout);
    EXPECT_EQ(layout.lines, 1U) << "not wrapping";
    EXPECT_FLOAT_EQ(layout.width, 50.0F);

    layoutText(font, "abcdef", {.size = 10.0F, .boxWidth = 35.0F}, layout);
    EXPECT_EQ(layout.lines, 2U) << "a word too long for the box is broken";
    EXPECT_FLOAT_EQ(layout.glyphs[3].y, 10.0F) << "'d' starts the second line";

    layoutText(font, "a\nb", {.size = 10.0F, .boxWidth = 100.0F, .lineSpacing = 2.0F}, layout);
    ASSERT_EQ(layout.lines, 2U);
    EXPECT_FLOAT_EQ(layout.glyphs[1].y, 20.0F) << "a line break, at twice the line height";

    layoutText(font, "av", {.size = 10.0F, .boxWidth = 100.0F}, layout);
    EXPECT_FLOAT_EQ(layout.glyphs[1].x, 9.0F) << "kerned 2 closer";
    EXPECT_FLOAT_EQ(layout.width, 18.0F);

    layoutText(font, "\xC3\xA9", {.size = 20.0F, .boxWidth = 100.0F}, layout);
    ASSERT_EQ(layout.glyphs.size(), 1U);
    EXPECT_FLOAT_EQ(layout.glyphs[0].u0, 0.0F) << "drawn as '?'";
    EXPECT_FLOAT_EQ(layout.glyphs[0].width, 20.0F) << "twice the size";

    layoutText(font, "", {.size = 10.0F}, layout);
    EXPECT_EQ(layout.lines, 0U);
    EXPECT_TRUE(layout.glyphs.empty());

    // Overflow: text longer than its rectangle is cut off at it (Clip) or drawn past it (Overflow); a shadow is drawn
    // first, offset right and down.
    Testing::UiTestScene ui;
    const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F});
    const entt::entity label = ui.element(canvas, {.width = 40.0F, .height = 10.0F});
    ui.scene.registry().emplace<UiText>(label, UiText{.text = "abcdefgh",
                                                      .size = 10.0F,
                                                      .wrap = false,
                                                      .overflow = UiOverflow::Clip,
                                                      .shadowX = 2.0F,
                                                      .shadowY = -1.0F});
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 200.0F, 100.0F, elements);
    const UiFontLookup fonts = [&](AssetId)
    {
        return std::optional{UiFont{.data = &font, .heapIndex = 9}};
    };
    const UiTextureLookup textures = [](AssetId)
    {
        return std::optional<UiTexture>{};
    };
    std::vector<UiQuad> quads;
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    ASSERT_FALSE(quads.empty());
    const UiBox box = elements[1].box;
    for (const UiQuad& quad : quads)
    {
        EXPECT_EQ(quad.kind, UiQuadKind::Text);
        EXPECT_EQ(quad.texture, 9U);
        EXPECT_FLOAT_EQ(quad.clip.x, box.x) << "clipped to the rectangle";
        EXPECT_FLOAT_EQ(quad.clip.width, box.width);
        EXPECT_LT(quad.box.x, box.x + box.width) << "glyphs wholly outside are dropped";
    }
    EXPECT_EQ(quads.size(), 8U) << "four glyphs reach into the rectangle, each with its shadow";
    EXPECT_FLOAT_EQ(quads[4].box.x - quads[0].box.x, -2.0F) << "the shadow first, 2 to the right";
    EXPECT_FLOAT_EQ(quads[4].box.y - quads[0].box.y, -1.0F) << "and 1 down";
    EXPECT_FLOAT_EQ(quads[0].color.a, 0.5F) << "in the shadow's colour";
    EXPECT_FLOAT_EQ(quads[0].distanceScale, textDistanceScale(font, 10.0F));

    ui.scene.registry().get<UiText>(label).overflow = UiOverflow::Overflow;
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    EXPECT_EQ(quads.size(), 16U) << "every glyph, past the rectangle too";
}
