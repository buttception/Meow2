/// @file
/// @brief Tests for canvases' effects (UiEffects.h): the lens, the area a quad needs, and which quads get effects.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiEffects.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace Meow2::GameUi
{
namespace
{
constexpr Math::Vec2 c_page{400.0F, 200.0F};
} // namespace

// #364 T10: a bulge keeps the middle's size and pulls the corners in, a pinch keeps the corners; no lens, no change.
TEST(UiEffects, LensMovesNothingOutOfThePage)
{
    const Math::Vec2 corner{400.0F, 200.0F};
    EXPECT_EQ(lensSource(0.0F, c_page, {30.0F, 40.0F}).x, 30.0F);
    EXPECT_EQ(lensSource(0.0F, c_page, {30.0F, 40.0F}).y, 40.0F);
    for (const float lens : {-0.3F, 0.5F, 1.0F})
    {
        const Math::Vec2 middle = lensSource(lens, c_page, {200.0F, 100.0F});
        EXPECT_FLOAT_EQ(middle.x, 200.0F) << lens;
        EXPECT_FLOAT_EQ(middle.y, 100.0F) << lens;
    }
    EXPECT_NEAR(lensSource(-0.3F, c_page, corner).x, 400.0F, 1e-3F);
    EXPECT_NEAR(lensSource(1.0F, c_page, corner).x, 600.0F, 1e-3F) << "the corner shows what's past the page";
    EXPECT_NEAR(lensSource(1.0F, c_page, {202.0F, 100.0F}).x, 202.0F, 0.01F);
}

// #364 T10: wherever the shader finds a box's picture, the area drawn for the box covers it.
TEST(UiEffects, BoundsCoverEverythingShown)
{
    for (const float lens : {-0.3F, 0.0F, 0.4F, 1.0F})
    {
        const UiQuadEffect effect =
            makeUiEffect({.colorFringe = 6.0F, .colorSplit = -5.0F, .lens = lens, .waveSize = 4.0F, .glitch = 8.0F},
                         c_page, 2.0F, 1.0F);
        EXPECT_FLOAT_EQ(effect.split, -10.0F) << "canvas units to pixels";
        for (const UiBox box : {UiBox{.x = 10.0F, .y = 5.0F, .width = 60.0F, .height = 20.0F},
                                UiBox{.x = 150.0F, .y = 80.0F, .width = 100.0F, .height = 40.0F},
                                UiBox{.x = 330.0F, .y = 120.0F, .width = 70.0F, .height = 80.0F}})
        {
            const UiBox shown = effectBounds(effect, box);
            int found = 0;
            for (float y = 0.5F; y < c_page.y; y += 2.0F)
            {
                for (float x = 0.5F; x < c_page.x; x += 2.0F)
                {
                    const Math::Vec2 at = lensSource(effect.lens, c_page, {x, y});
                    // The most the rest can add: each at its largest, sideways, and the fringe outwards.
                    const float sideways = 10.0F + 8.0F + 16.0F * 1.25F;
                    for (const float shift : {-sideways, 0.0F, sideways})
                    {
                        const float sourceX = at.x + shift;
                        if (sourceX >= box.x && sourceX < box.x + box.width && at.y >= box.y &&
                            at.y < box.y + box.height)
                        {
                            ++found;
                            EXPECT_TRUE(x >= shown.x && x <= shown.x + shown.width && y >= shown.y &&
                                        y <= shown.y + shown.height)
                                << "lens " << lens << " at " << x << ", " << y;
                        }
                    }
                }
            }
            EXPECT_GT(found, 0) << lens;
        }
    }
}

// #364 T10: values that make no sense are limited, and nothing set means no effect.
TEST(UiEffects, ValuesAreLimited)
{
    EXPECT_FALSE(makeUiEffect({}, c_page, 1.0F, 3.0F).any());
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const UiQuadEffect odd =
        makeUiEffect({.colorFringe = nan, .lens = -5.0F, .waveSize = -2.0F, .waveLength = 0.0F, .glitch = -1.0F},
                     c_page, 1.0F, 0.0F);
    EXPECT_EQ(odd.fringe, 0.0F);
    EXPECT_EQ(odd.lens, -0.3F);
    EXPECT_EQ(odd.wave, 0.0F);
    EXPECT_EQ(odd.glitch, 0.0F);
    EXPECT_TRUE(std::isfinite(odd.waveNumber));
    EXPECT_FALSE(odd.colorsApart());
    EXPECT_TRUE(makeUiEffect({.colorSplit = 1.0F}, c_page, 1.0F, 0.0F).colorsApart());
}

// #364 T10: only the canvas that has the component is distorted.
TEST(UiEffects, OnlyTheCanvasThatHasThem)
{
    Meow2::GameUi::Testing::UiTestScene ui;
    Scene::Scene::Registry& registry = ui.scene.registry();
    std::vector<entt::entity> images;
    for (int i = 0; i < 2; ++i)
    {
        const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize});
        images.push_back(ui.element(canvas, UiRect{.width = 40.0F, .height = 40.0F}));
        registry.emplace<UiImage>(images.back());
        if (i == 1)
        {
            registry.emplace<UiEffects>(canvas, UiEffects{.colorSplit = 3.0F});
        }
    }
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 400.0F, 200.0F, elements);
    std::vector<UiQuad> quads;
    buildUiQuads(
        ui.scene, elements, [](AssetId) { return std::optional<UiTexture>{}; },
        [](AssetId) { return std::optional<UiFont>{}; }, quads);
    ASSERT_EQ(quads.size(), 2U);
    applyUiEffects(ui.scene, elements, 0.0F, quads);
    for (const UiQuad& quad : quads)
    {
        EXPECT_EQ(quad.effect.any(), quad.entity == static_cast<std::uint32_t>(images[1]));
    }
}
} // namespace Meow2::GameUi
