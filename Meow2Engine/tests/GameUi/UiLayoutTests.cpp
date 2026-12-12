/// @file
/// @brief Tests for laying out the game UI: anchors and pivots, canvas scaling, and layout groups.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiLayout.h>

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::GameUi;
using Testing::UiTestScene;

void expectBox(const UiBox& actual, float x, float y, float width, float height, const char* what)
{
    EXPECT_NEAR(actual.x, x, 1e-3F) << what;
    EXPECT_NEAR(actual.y, y, 1e-3F) << what;
    EXPECT_NEAR(actual.width, width, 1e-3F) << what;
    EXPECT_NEAR(actual.height, height, 1e-3F) << what;
}

void expectRect(const UiUnitRect& actual, float x, float y, float width, float height, const char* what)
{
    expectBox({.x = actual.x, .y = actual.y, .width = actual.width, .height = actual.height}, x, y, width, height,
              what);
}

/// @brief The laid-out element of an entity.
const UiElement* find(const std::vector<UiElement>& elements, entt::entity entity)
{
    for (const UiElement& element : elements)
    {
        if (element.entity == entity)
        {
            return &element;
        }
    }
    return nullptr;
}

constexpr UiCanvas c_pixels{.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F};
} // namespace

// T4: stretched anchors follow the parent, point anchors keep their size, and the pivot moves the box. Canvas units
//     are y up; screen boxes y down.
TEST(UiLayout, AnchorsAndPivot)
{
    UiTestScene ui;
    const entt::entity canvas = ui.canvas(c_pixels);
    const entt::entity stretched = ui.element(canvas, {.anchorMinX = 0.0F,
                                                       .anchorMinY = 0.0F,
                                                       .anchorMaxX = 1.0F,
                                                       .anchorMaxY = 1.0F,
                                                       .width = -20.0F,
                                                       .height = -20.0F});
    const entt::entity topLeft = ui.element(canvas, {.anchorMinX = 0.0F,
                                                     .anchorMinY = 1.0F,
                                                     .anchorMaxX = 0.0F,
                                                     .anchorMaxY = 1.0F,
                                                     .pivotX = 0.0F,
                                                     .pivotY = 1.0F,
                                                     .x = 20.0F,
                                                     .y = -30.0F,
                                                     .width = 100.0F,
                                                     .height = 50.0F});
    const entt::entity centred = ui.element(canvas, {.width = 100.0F, .height = 50.0F});
    const entt::entity cornerPivot =
        ui.element(canvas, {.pivotX = 1.0F, .pivotY = 0.0F, .width = 100.0F, .height = 50.0F});
    const entt::entity hidden = ui.element(canvas, {.visible = false});
    const entt::entity underHidden = ui.element(hidden, {});
    const entt::entity child = ui.element(stretched, {.anchorMinX = 0.0F, .anchorMaxX = 0.5F, .width = 0.0F});

    std::vector<UiElement> elements;
    layoutUi(ui.scene, 800.0F, 600.0F, elements);
    ASSERT_EQ(elements.size(), 6U) << "the canvas and five visible elements";
    EXPECT_EQ(elements[0].entity, canvas);
    EXPECT_EQ(elements[0].depth, 0U);
    expectBox(elements[0].box, 0.0F, 0.0F, 800.0F, 600.0F, "the canvas fills the screen");
    expectBox(find(elements, stretched)->box, 10.0F, 10.0F, 780.0F, 580.0F, "stretched, 10 in from each edge");
    expectBox(find(elements, topLeft)->box, 20.0F, 30.0F, 100.0F, 50.0F, "pinned to the top-left corner");
    expectBox(find(elements, centred)->box, 350.0F, 275.0F, 100.0F, 50.0F, "centred on the middle");
    expectBox(find(elements, cornerPivot)->box, 300.0F, 250.0F, 100.0F, 50.0F,
              "the pivot (its bottom-right) on the middle");
    // Anchored across the left half of its parent, 100 tall, in its middle.
    expectBox(find(elements, child)->box, 10.0F, 250.0F, 390.0F, 100.0F, "a child of the stretched element");
    EXPECT_EQ(find(elements, child)->depth, 2U);
    EXPECT_EQ(find(elements, hidden), nullptr) << "hidden";
    EXPECT_EQ(find(elements, underHidden), nullptr) << "under a hidden element";

    layoutUi(ui.scene, 1000.0F, 600.0F, elements);
    expectBox(find(elements, stretched)->box, 10.0F, 10.0F, 980.0F, 580.0F, "a wider screen stretches it");
    expectBox(find(elements, topLeft)->box, 20.0F, 30.0F, 100.0F, 50.0F, "but not the pinned one");

    expectRect(placeRect({.x = 5.0F, .width = 10.0F, .height = 10.0F},
                         {.x = 0.0F, .y = 0.0F, .width = 100.0F, .height = 100.0F}),
               50.0F, 45.0F, 10.0F, 10.0F, "the offset moves the pivot");
}

// T5: a canvas made for 1920 × 1080 shown at 960 × 540 is half size; the match blends the width's and the height's
//     scale in log space; a constant canvas ignores the screen.
TEST(UiLayout, CanvasScaling)
{
    const UiCanvas canvas{};
    EXPECT_FLOAT_EQ(canvasScale(canvas, 960.0F, 540.0F), 0.5F);
    EXPECT_FLOAT_EQ(canvasScale(canvas, 3840.0F, 2160.0F), 2.0F);
    UiCanvas followWidth = canvas;
    followWidth.match = 0.0F;
    EXPECT_FLOAT_EQ(canvasScale(followWidth, 960.0F, 1080.0F), 0.5F);
    UiCanvas followHeight = canvas;
    followHeight.match = 1.0F;
    EXPECT_FLOAT_EQ(canvasScale(followHeight, 960.0F, 1080.0F), 1.0F);
    EXPECT_NEAR(canvasScale(canvas, 960.0F, 1080.0F), std::sqrt(0.5F), 1e-5F) << "halfway in log space";
    EXPECT_FLOAT_EQ(canvasScale({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 2.0F}, 960.0F, 540.0F), 2.0F);
    EXPECT_FLOAT_EQ(canvasScale({.referenceWidth = 0.0F}, 960.0F, 540.0F), 1.0F) << "a broken reference";

    UiTestScene ui;
    const entt::entity root = ui.canvas();
    const entt::entity box = ui.element(root, {.width = 200.0F, .height = 100.0F});
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 960.0F, 540.0F, elements);
    const UiElement* element = find(elements, box);
    ASSERT_NE(element, nullptr);
    EXPECT_FLOAT_EQ(element->scale, 0.5F);
    expectBox(element->box, 430.0F, 245.0F, 100.0F, 50.0F, "half size, still centred");

    // Canvases are drawn by sort order, then by ID; an element's canvas is recorded.
    const entt::entity below = ui.canvas({.sortOrder = -1});
    layoutUi(ui.scene, 960.0F, 540.0F, elements);
    EXPECT_EQ(elements.front().entity, below);
    EXPECT_EQ(find(elements, box)->canvas, root);
}

// T6: rows, columns and grids place their children with padding, spacing, alignment and flexible sizes; a child that
//     ignores the layout is placed by its own rectangle.
TEST(UiLayout, LayoutGroups)
{
    using Child = std::pair<UiUnitRect, const UiLayoutElement*>;
    const UiUnitRect small{.width = 50.0F, .height = 20.0F};
    const UiLayoutElement flexible{.flexibleWidth = 1.0F};

    UiLayoutGroup row{.kind = UiLayoutKind::Horizontal,
                      .paddingLeft = 10.0F,
                      .paddingRight = 10.0F,
                      .paddingTop = 5.0F,
                      .paddingBottom = 5.0F,
                      .spacing = 5.0F};
    const UiUnitRect wide{.x = 0.0F, .y = 0.0F, .width = 300.0F, .height = 100.0F};
    std::vector<UiUnitRect> placed =
        arrangeGroup(row, wide, {Child{small, nullptr}, {small, nullptr}, {small, nullptr}});
    ASSERT_EQ(placed.size(), 3U);
    expectRect(placed[0], 10.0F, 5.0F, 50.0F, 90.0F, "row: first, as tall as the inside");
    expectRect(placed[2], 120.0F, 5.0F, 50.0F, 90.0F, "row: third, after two spacings");
    placed = arrangeGroup(row, wide, {Child{small, nullptr}, {small, &flexible}, {small, nullptr}});
    expectRect(placed[1], 65.0F, 5.0F, 170.0F, 90.0F, "row: the flexible child takes the spare width");
    expectRect(placed[2], 240.0F, 5.0F, 50.0F, 90.0F, "row: the last one at the far side");
    row.childAlignment = UiAlignment::MiddleCenter;
    row.expandHeight = false;
    placed = arrangeGroup(row, wide, {Child{small, nullptr}, {small, nullptr}, {small, nullptr}});
    expectRect(placed[0], 70.0F, 40.0F, 50.0F, 20.0F, "row: centred both ways");

    UiLayoutGroup column{.kind = UiLayoutKind::Vertical, .spacing = 10.0F};
    const UiUnitRect tall{.x = 0.0F, .y = 0.0F, .width = 100.0F, .height = 300.0F};
    const UiLayoutElement preferred{.preferredHeight = 40.0F};
    placed = arrangeGroup(
        column, tall,
        {Child{{.width = 10.0F, .height = 50.0F}, nullptr}, {{.width = 10.0F, .height = 30.0F}, &preferred}});
    expectRect(placed[0], 0.0F, 250.0F, 100.0F, 50.0F, "column: at the top, as wide as the group");
    expectRect(placed[1], 0.0F, 200.0F, 100.0F, 40.0F, "column: its preferred height");
    column.childAlignment = UiAlignment::BottomLeft;
    placed =
        arrangeGroup(column, tall,
                     {Child{{.width = 10.0F, .height = 50.0F}, nullptr}, {{.width = 10.0F, .height = 30.0F}, nullptr}});
    expectRect(placed[1], 0.0F, 0.0F, 100.0F, 30.0F, "column: aligned to the bottom");

    const UiLayoutGroup grid{.kind = UiLayoutKind::Grid, .spacing = 10.0F};
    const UiUnitRect square{.x = 0.0F, .y = 0.0F, .width = 250.0F, .height = 250.0F};
    placed = arrangeGroup(grid, square, {Child{small, nullptr}, {small, nullptr}, {small, nullptr}});
    expectRect(placed[0], 0.0F, 150.0F, 100.0F, 100.0F, "grid: two columns fit");
    expectRect(placed[1], 110.0F, 150.0F, 100.0F, 100.0F, "grid: second cell");
    expectRect(placed[2], 0.0F, 40.0F, 100.0F, 100.0F, "grid: next row");
    EXPECT_TRUE(arrangeGroup(grid, square, {}).empty());

    // In a scene: the group places its children; one ignoring it keeps its own rectangle.
    UiTestScene ui;
    const entt::entity canvas = ui.canvas(c_pixels);
    const entt::entity panel = ui.element(canvas, {.anchorMinX = 0.0F,
                                                   .anchorMinY = 0.0F,
                                                   .anchorMaxX = 1.0F,
                                                   .anchorMaxY = 1.0F,
                                                   .width = 0.0F,
                                                   .height = 0.0F});
    ui.scene.registry().emplace<UiLayoutGroup>(panel, UiLayoutGroup{.kind = UiLayoutKind::Vertical});
    const entt::entity first = ui.element(panel, {.height = 100.0F});
    const entt::entity free = ui.element(panel, {.width = 50.0F, .height = 50.0F});
    ui.scene.registry().emplace<UiLayoutElement>(free, UiLayoutElement{.ignoreLayout = true});
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 400.0F, 400.0F, elements);
    expectBox(find(elements, first)->box, 0.0F, 0.0F, 400.0F, 100.0F, "placed by the group at the top");
    expectBox(find(elements, free)->box, 175.0F, 175.0F, 50.0F, 50.0F, "placed by its own rectangle");
}
