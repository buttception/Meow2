/// @file
/// @brief Tests for editing a UiRect by its rectangle: fitRect(), anchor presets, unit conversions and uiParentOf().

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiRectEdit.h>

#include <gtest/gtest.h>

#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

namespace
{
/// @brief Expects two unit rectangles to match within float error.
void expectRect(const UiUnitRect& actual, const UiUnitRect& expected)
{
    EXPECT_NEAR(actual.x, expected.x, 1e-3F);
    EXPECT_NEAR(actual.y, expected.y, 1e-3F);
    EXPECT_NEAR(actual.width, expected.width, 1e-3F);
    EXPECT_NEAR(actual.height, expected.height, 1e-3F);
}
} // namespace

// T1: fitRect() solves offset and size so placeRect() lands on the wanted rectangle, for point anchors, stretched
//     anchors and off-centre pivots; anchors, pivot, order and visibility are kept.
TEST(UiRectEdit, FitRectPlacesExactly)
{
    const UiUnitRect parent{.x = 10.0F, .y = 20.0F, .width = 400.0F, .height = 300.0F};
    const UiUnitRect wanted{.x = 50.0F, .y = 60.0F, .width = 120.0F, .height = 40.0F};
    const std::vector<UiRect> cases{
        UiRect{},
        UiRect{.anchorMinX = 0.0F, .anchorMinY = 0.0F, .anchorMaxX = 1.0F, .anchorMaxY = 1.0F},
        UiRect{.anchorMinX = 0.2F,
               .anchorMinY = 1.0F,
               .anchorMaxX = 0.7F,
               .anchorMaxY = 1.0F,
               .pivotX = 0.0F,
               .pivotY = 1.0F,
               .order = 3,
               .visible = false},
    };
    for (const UiRect& before : cases)
    {
        const UiRect after = fitRect(before, wanted, parent);
        expectRect(placeRect(after, parent), wanted);
        EXPECT_FLOAT_EQ(after.anchorMinX, before.anchorMinX);
        EXPECT_FLOAT_EQ(after.anchorMaxY, before.anchorMaxY);
        EXPECT_FLOAT_EQ(after.pivotX, before.pivotX);
        EXPECT_EQ(after.order, before.order);
        EXPECT_EQ(after.visible, before.visible);
    }
}

// T2: a preset keeps the element in place by default; Shift (setPivot) moves the pivot to the preset's point; Alt
//     (setPosition) moves it to the anchors and fills a stretched axis; anchorPresetOf() reads presets back, and
//     custom anchors match none.
TEST(UiRectEdit, AnchorPresets)
{
    const UiUnitRect parent{.x = 0.0F, .y = 0.0F, .width = 200.0F, .height = 100.0F};
    const UiRect start{.x = 30.0F, .y = -10.0F, .width = 40.0F, .height = 20.0F};
    const UiUnitRect where = placeRect(start, parent);

    const UiRect kept = applyAnchorPreset(start, UiAnchorX::Left, UiAnchorY::Top, parent, false, false);
    EXPECT_FLOAT_EQ(kept.anchorMinX, 0.0F);
    EXPECT_FLOAT_EQ(kept.anchorMaxY, 1.0F);
    EXPECT_FLOAT_EQ(kept.pivotX, 0.5F);
    expectRect(placeRect(kept, parent), where);

    const UiRect pivoted = applyAnchorPreset(start, UiAnchorX::Right, UiAnchorY::Bottom, parent, true, false);
    EXPECT_FLOAT_EQ(pivoted.pivotX, 1.0F);
    EXPECT_FLOAT_EQ(pivoted.pivotY, 0.0F);
    expectRect(placeRect(pivoted, parent), where);

    const UiRect moved = applyAnchorPreset(start, UiAnchorX::Right, UiAnchorY::Top, parent, true, true);
    expectRect(placeRect(moved, parent), {.x = 160.0F, .y = 80.0F, .width = 40.0F, .height = 20.0F});

    const UiRect filled = applyAnchorPreset(start, UiAnchorX::Stretch, UiAnchorY::Stretch, parent, true, true);
    expectRect(placeRect(filled, parent), parent);
    EXPECT_FLOAT_EQ(filled.pivotX, 0.5F);

    const UiRect band = applyAnchorPreset(start, UiAnchorX::Stretch, UiAnchorY::Bottom, parent, false, true);
    expectRect(placeRect(band, parent), {.x = 0.0F, .y = -10.0F, .width = 200.0F, .height = 20.0F});

    ASSERT_TRUE(anchorPresetOf(moved).has_value());
    EXPECT_EQ(anchorPresetOf(moved)->first, UiAnchorX::Right);
    EXPECT_EQ(anchorPresetOf(moved)->second, UiAnchorY::Top);
    EXPECT_EQ(anchorPresetOf(filled)->first, UiAnchorX::Stretch);
    UiRect custom = start;
    custom.anchorMinX = 0.25F;
    EXPECT_FALSE(anchorPresetOf(custom).has_value());

    EXPECT_EQ(anchorXName(UiAnchorX::Stretch), "stretch");
    EXPECT_EQ(anchorYFromName("middle"), UiAnchorY::Middle);
    EXPECT_FALSE(anchorXFromName("sideways").has_value());
}

// T3: boxToUnits() and unitsToBox() are each other's inverse (y flips between screen and canvas), and uiParentOf()
//     finds a laid-out element's parent rectangle and whether a layout group places it.
TEST(UiRectEdit, UnitsAndParents)
{
    const UiBox box{.x = 20.0F, .y = 30.0F, .width = 100.0F, .height = 50.0F};
    const UiUnitRect units = boxToUnits(box, 2.0F, 400.0F);
    expectRect(units, {.x = 10.0F, .y = 160.0F, .width = 50.0F, .height = 25.0F});
    const UiBox back = unitsToBox(units, 2.0F, 400.0F);
    EXPECT_FLOAT_EQ(back.x, box.x);
    EXPECT_FLOAT_EQ(back.y, box.y);
    EXPECT_FLOAT_EQ(back.height, box.height);

    Testing::UiTestScene ui;
    const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 2.0F});
    const entt::entity panel = ui.element(canvas, {.anchorMinX = 0.0F,
                                                   .anchorMinY = 0.0F,
                                                   .anchorMaxX = 0.0F,
                                                   .anchorMaxY = 0.0F,
                                                   .pivotX = 0.0F,
                                                   .pivotY = 0.0F,
                                                   .x = 10.0F,
                                                   .y = 10.0F,
                                                   .width = 100.0F,
                                                   .height = 80.0F});
    const entt::entity free = ui.element(panel, {});
    ui.scene.registry().emplace<UiLayoutGroup>(panel);
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 400.0F, 300.0F, elements);
    const std::optional<UiParentInfo> ofPanel = uiParentOf(ui.scene, elements, panel, 300.0F);
    ASSERT_TRUE(ofPanel.has_value());
    expectRect(ofPanel->rect, {.x = 0.0F, .y = 0.0F, .width = 200.0F, .height = 150.0F});
    EXPECT_FLOAT_EQ(ofPanel->scale, 2.0F);
    EXPECT_FALSE(ofPanel->placedByGroup);
    const std::optional<UiParentInfo> ofChild = uiParentOf(ui.scene, elements, free, 300.0F);
    ASSERT_TRUE(ofChild.has_value());
    expectRect(ofChild->rect, {.x = 10.0F, .y = 10.0F, .width = 100.0F, .height = 80.0F});
    EXPECT_TRUE(ofChild->placedByGroup);
    ui.scene.registry().emplace<UiLayoutElement>(free, UiLayoutElement{.ignoreLayout = true});
    EXPECT_FALSE(uiParentOf(ui.scene, elements, free, 300.0F)->placedByGroup);
    EXPECT_FALSE(uiParentOf(ui.scene, elements, canvas, 300.0F).has_value());
}
