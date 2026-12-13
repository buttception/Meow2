/// @file
/// @brief Tests for rich text: parsing tags into runs, laying out styled runs, and the quads they draw.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiRichText.h>
#include <Meow2/GameUi/UiTextLayout.h>

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

namespace
{
/// @brief Parses @p text with a white, size-10 base style.
UiRichText parsed(std::string_view text)
{
    UiRichText out;
    parseRichText(text, {.color = {1.0F, 1.0F, 1.0F, 1.0F}, .size = 10.0F}, out);
    return out;
}
} // namespace

// T7: tags become runs (colour in sRGB turned linear, alpha, sizes absolute, relative and in percent, the four
//     styles), nest and undo their own kind; unknown or broken tags, and anything inside <noparse>, stay text.
TEST(UiRichText, Parse)
{
    UiRichText text = parsed("a<color=#ff0000>b<b>c</b></color>d");
    EXPECT_EQ(text.plain, "abcd");
    ASSERT_EQ(text.runs.size(), 4U);
    EXPECT_EQ(text.runs[0].begin, 0U);
    EXPECT_EQ(text.runs[1].begin, 1U);
    EXPECT_FLOAT_EQ(text.runs[1].style.color.r, 1.0F);
    EXPECT_FLOAT_EQ(text.runs[1].style.color.g, 0.0F);
    EXPECT_FALSE(text.runs[1].style.bold);
    EXPECT_EQ(text.runs[2].begin, 2U);
    EXPECT_TRUE(text.runs[2].style.bold) << "bold inside the colour";
    EXPECT_FLOAT_EQ(text.runs[2].style.color.r, 1.0F) << "and still red";
    EXPECT_EQ(text.runs[3].begin, 3U);
    EXPECT_FLOAT_EQ(text.runs[3].style.color.g, 1.0F) << "</color> goes back to the base colour";
    EXPECT_FALSE(text.runs[3].style.bold);

    // sRGB 0x80 is about 0.216 linear; #rgb doubles each digit; names; alpha multiplies the base's opacity.
    text = parsed("<color=#808080>x</color><color=#0f0>y</color><COLOR=Blue>z</color><alpha=#80>w");
    EXPECT_NEAR(text.runs[0].style.color.r, 0.2158F, 1e-3F);
    EXPECT_FLOAT_EQ(text.runs[1].style.color.g, 1.0F);
    EXPECT_FLOAT_EQ(text.runs[1].style.color.r, 0.0F);
    EXPECT_FLOAT_EQ(text.runs[2].style.color.b, 1.0F) << "names in any case";
    EXPECT_NEAR(text.runs[3].style.color.a, 128.0F / 255.0F, 1e-6F);
    text = parsed("<color=#ff000080>r");
    EXPECT_NEAR(styleAt(text, 0).color.a, 128.0F / 255.0F, 1e-6F) << "#rrggbbaa sets the opacity too";

    // Sizes: absolute (units), relative, percent; nested and undone in order.
    text = parsed("<size=20>a<size=+5>b<size=50%>c</size>d</size>e</size>f");
    EXPECT_EQ(text.plain, "abcdef");
    EXPECT_FLOAT_EQ(styleAt(text, 0).size, 20.0F);
    EXPECT_FLOAT_EQ(styleAt(text, 1).size, 25.0F);
    EXPECT_FLOAT_EQ(styleAt(text, 2).size, 12.5F);
    EXPECT_FLOAT_EQ(styleAt(text, 3).size, 25.0F);
    EXPECT_FLOAT_EQ(styleAt(text, 4).size, 20.0F);
    EXPECT_FLOAT_EQ(styleAt(text, 5).size, 10.0F);

    text = parsed("<i>a<u>b</u></i><s>c</s>");
    EXPECT_TRUE(styleAt(text, 0).italic);
    EXPECT_TRUE(styleAt(text, 1).underline);
    EXPECT_TRUE(styleAt(text, 1).italic);
    EXPECT_FALSE(styleAt(text, 2).italic);
    EXPECT_TRUE(styleAt(text, 2).strikethrough);

    // <br> breaks the line; what isn't a tag we know stays text.
    EXPECT_EQ(parsed("a<br>b").plain, "a\nb");
    EXPECT_EQ(parsed("1 < 2 and 3 > 2").plain, "1 < 2 and 3 > 2");
    EXPECT_EQ(parsed("<wave>hi</wave>").plain, "<wave>hi</wave>");
    EXPECT_EQ(parsed("<color=#12>x").plain, "<color=#12>x") << "a bad colour";
    EXPECT_EQ(parsed("<size=0>x").plain, "<size=0>x") << "a size that isn't above 0";
    EXPECT_EQ(parsed("<b").plain, "<b") << "no closing >";
    EXPECT_EQ(parsed("<noparse><b>x</b></noparse>").plain, "<b>x</b>");
    EXPECT_EQ(parsed("</b>x").runs.size(), 1U) << "a stray closing tag changes nothing";

    // Helpers for carets and plain copies.
    EXPECT_EQ(stripRichText("<b>bold</b> <color=red>red</color>"), "bold red");
    EXPECT_EQ(plainOffset("<b>bold</b>", 3), 0U);
    EXPECT_EQ(plainOffset("<b>bold</b>", 5), 2U);
    EXPECT_EQ(plainOffset("<b>bold</b>", 11), 4U);
    EXPECT_EQ(parsed("").runs.size(), 1U) << "always one run";
}

// T8: tags take no room, so styled text wraps and aligns as its plain text does; a larger run makes its line taller
//     and the next line further down; characters and lines record where they sit, for carets.
TEST(UiRichText, Layout)
{
    const Assets::FontData font = Testing::testFont();
    const UiTextOptions options{.size = 10.0F, .boxWidth = 35.0F, .boxHeight = 50.0F, .alignX = UiAlignX::Right};
    UiTextLayout plain;
    layoutText(font, "ab cd", options, plain);
    UiRichText rich = parsed("<color=red>ab</color> <i>cd</i>");
    UiTextLayout styled;
    layoutText(font, rich.plain, options, styled, rich.runs);
    ASSERT_EQ(styled.glyphs.size(), plain.glyphs.size());
    for (std::size_t i = 0; i < plain.glyphs.size(); ++i)
    {
        EXPECT_FLOAT_EQ(styled.glyphs[i].x, plain.glyphs[i].x) << i;
        EXPECT_FLOAT_EQ(styled.glyphs[i].y, plain.glyphs[i].y) << i;
    }
    EXPECT_EQ(styled.lines, 2U);
    EXPECT_EQ(styled.glyphs[0].run, 0U) << "'a' is in the red run, which starts at 0";
    EXPECT_EQ(styled.glyphs[2].run, 2U) << "'c' in the italic one, after the plain space";

    // A size-20 word: twice as wide and tall, and the second line drops by the larger line height.
    rich = parsed("<size=20>ab</size>\ncd");
    layoutText(font, rich.plain, {.size = 10.0F, .boxWidth = 100.0F}, styled, rich.runs);
    ASSERT_EQ(styled.glyphs.size(), 4U);
    EXPECT_FLOAT_EQ(styled.glyphs[0].width, 16.0F) << "the 8-wide glyph at twice the size";
    EXPECT_FLOAT_EQ(styled.glyphs[1].x - styled.glyphs[0].x, 20.0F);
    EXPECT_FLOAT_EQ(styled.glyphs[0].baseline, 16.0F) << "the big line's ascent";
    EXPECT_FLOAT_EQ(styled.glyphs[2].baseline, 36.0F) << "plus the larger line's height, 20";
    EXPECT_FLOAT_EQ(styled.height, 38.0F) << "down to the small line's descent";
    ASSERT_EQ(styled.lineBoxes.size(), 2U);
    EXPECT_FLOAT_EQ(styled.lineBoxes[0].height, 20.0F);
    EXPECT_FLOAT_EQ(styled.lineBoxes[1].top, 28.0F);

    // Characters: every one, the line break included, with its byte offset and pen position.
    layoutText(font, "ab\ncd", {.size = 10.0F, .boxWidth = 100.0F}, styled);
    ASSERT_EQ(styled.characters.size(), 5U);
    EXPECT_EQ(styled.characters[2].offset, 2U);
    EXPECT_FLOAT_EQ(styled.characters[2].x, 20.0F) << "the break sits at the line's end";
    EXPECT_EQ(styled.characters[3].line, 1U);
    EXPECT_FLOAT_EQ(styled.characters[3].x, 0.0F);
    EXPECT_EQ(styled.lineBoxes[0].endOffset, 2U);
    EXPECT_EQ(styled.lineBoxes[1].endOffset, 5U);
}

// T9: each glyph's quad takes its run's colour; bold sets a dilation and more room, italic a slant around the
//     baseline; underline and strikethrough add solid bars in the run's colour; richText off draws the tags.
TEST(UiRichText, Quads)
{
    const Assets::FontData font = Testing::testFont();
    Testing::UiTestScene ui;
    const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F});
    const entt::entity label = ui.element(canvas, {.width = 200.0F, .height = 20.0F});
    ui.scene.registry().emplace<UiText>(
        label,
        UiText{.text = "a<color=#00ff00>b</color><b>c</b><i>d</i><u>e</u><s>f</s>", .size = 10.0F, .wrap = false});
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 400.0F, 100.0F, elements);
    const UiFontLookup fonts = [&](AssetId)
    {
        return std::optional{UiFont{.data = &font, .heapIndex = 3}};
    };
    const UiTextureLookup textures = [](AssetId)
    {
        return std::optional<UiTexture>{};
    };
    std::vector<UiQuad> quads;
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    std::vector<UiQuad> glyphs;
    std::vector<UiQuad> bars;
    for (const UiQuad& quad : quads)
    {
        (quad.kind == UiQuadKind::Text ? glyphs : bars).push_back(quad);
    }
    ASSERT_EQ(glyphs.size(), 6U);
    EXPECT_FLOAT_EQ(glyphs[0].color.g, 1.0F);
    EXPECT_FLOAT_EQ(glyphs[0].color.r, 1.0F) << "'a' in the text's white";
    EXPECT_FLOAT_EQ(glyphs[1].color.r, 0.0F) << "'b' green";
    EXPECT_FLOAT_EQ(glyphs[1].color.g, 1.0F);
    EXPECT_GT(glyphs[2].dilate, 0.0F) << "'c' bold";
    EXPECT_FLOAT_EQ(glyphs[0].dilate, 0.0F);
    EXPECT_GT(glyphs[3].box.x - glyphs[2].box.x, 10.0F) << "bold letters take more room";
    EXPECT_GT(glyphs[3].slant, 0.0F) << "'d' italic";
    EXPECT_FLOAT_EQ(glyphs[2].slant, 0.0F);
    EXPECT_FLOAT_EQ(glyphs[3].baseline, elements[1].box.y + 8.0F) << "slanting around the baseline";
    ASSERT_EQ(bars.size(), 2U) << "one underline, one strikethrough";
    EXPECT_GT(bars[0].box.y, bars[1].box.y) << "the underline sits below the strikethrough";
    EXPECT_NEAR(bars[0].box.x, glyphs[4].box.x, 1.0F);
    EXPECT_FLOAT_EQ(bars[0].box.width, 10.0F) << "as wide as its letter";
    EXPECT_GE(bars[0].box.height, 1.0F);

    ui.scene.registry().get<UiText>(label).richText = false;
    buildUiQuads(ui.scene, elements, textures, fonts, quads);
    EXPECT_GT(quads.size(), glyphs.size() + bars.size()) << "with rich text off the tags are drawn (as '?')";
}
