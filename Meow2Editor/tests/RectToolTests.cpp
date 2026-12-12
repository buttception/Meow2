/// @file
/// @brief Tests for the UI view's page (framing, zooming) and the Rect tool: hit tests and what dragging each handle
///        does to a UiRect.

#include "Editing/RectTool.h"

#include <gtest/gtest.h>

#include <optional>

namespace
{
using Meow2::Editor::RectDragKeys;
using Meow2::Editor::RectHandle;
using Meow2::Editor::RectTarget;
using Meow2::Editor::RectTool;
using Meow2::Editor::UiPageView;
using Meow2::GameUi::UiRect;

/// @brief A 960 × 540 page at zoom 1, the top-left at the viewport's; a 1920 × 1080-unit canvas on it (0.5 px per
///        unit) holding a centred 200 × 100 element. On the page it spans 430..530 across and 245..295 down, with
///        its pivot and its anchors at (480, 270).
struct RectToolTest : ::testing::Test
{
    UiPageView view{.pageWidth = 960.0F, .pageHeight = 540.0F};
    RectTarget target{
        .rect = UiRect{.width = 200.0F, .height = 100.0F}, .parent = {0.0F, 0.0F, 1920.0F, 1080.0F}, .scale = 0.5F};
    RectTool tool;

    /// @brief Grabs a handle at one point and drags it to another.
    std::optional<UiRect> dragFrom(float fromX, float fromY, float toX, float toY, RectDragKeys keys = {})
    {
        const RectHandle handle = RectTool::hitTest(view, target, fromX, fromY);
        if (!tool.beginDrag(view, target, handle, fromX, fromY))
        {
            return std::nullopt;
        }
        return tool.drag(view, toX, toY, keys);
    }
};
} // namespace

// #288 T5: the page is fitted to the viewport with a margin and centred; zooming keeps the point under the cursor.
TEST(RectToolPage, FrameAndZoom)
{
    const UiPageView framed = Meow2::Editor::framePage({.pageWidth = 960.0F, .pageHeight = 540.0F}, 1000.0F, 1000.0F);
    EXPECT_FLOAT_EQ(framed.zoom, 0.9375F) << "90 % of the narrower fit";
    EXPECT_NEAR(framed.offsetX, 50.0F, 1e-3);
    EXPECT_NEAR(framed.offsetY, 246.875F, 1e-3);

    const auto before = Meow2::Editor::viewportToPage(framed, 300.0F, 400.0F);
    const UiPageView zoomed = Meow2::Editor::zoomPageAt(framed, 2.0F, 300.0F, 400.0F);
    EXPECT_FLOAT_EQ(zoomed.zoom, 1.875F);
    const auto after = Meow2::Editor::viewportToPage(zoomed, 300.0F, 400.0F);
    EXPECT_NEAR(after.first, before.first, 1e-3);
    EXPECT_NEAR(after.second, before.second, 1e-3);
    EXPECT_FLOAT_EQ(Meow2::Editor::zoomPageAt(framed, 1e6F, 0.0F, 0.0F).zoom, Meow2::Editor::c_maxPageZoom);
}

// #288 T6: each handle is found where it's drawn; an element a layout group places has none.
TEST_F(RectToolTest, HitTests)
{
    EXPECT_EQ(RectTool::hitTest(view, target, 480.0F, 270.0F), RectHandle::Pivot);
    EXPECT_EQ(RectTool::hitTest(view, target, 469.5F, 280.5F), RectHandle::AnchorsBL) << "beside the pivot";
    EXPECT_EQ(RectTool::hitTest(view, target, 490.5F, 259.5F), RectHandle::AnchorsTR);
    EXPECT_EQ(RectTool::hitTest(view, target, 530.0F, 270.0F), RectHandle::Right);
    EXPECT_EQ(RectTool::hitTest(view, target, 529.0F, 250.0F), RectHandle::TopRight);
    EXPECT_EQ(RectTool::hitTest(view, target, 450.0F, 296.0F), RectHandle::Bottom) << "anywhere along the edge";
    EXPECT_EQ(RectTool::hitTest(view, target, 430.0F, 245.0F), RectHandle::TopLeft);
    EXPECT_EQ(RectTool::hitTest(view, target, 510.0F, 262.0F), RectHandle::Move);
    EXPECT_EQ(RectTool::hitTest(view, target, 700.0F, 100.0F), RectHandle::None);
    target.placedByGroup = true;
    EXPECT_EQ(RectTool::hitTest(view, target, 510.0F, 262.0F), RectHandle::None);
    EXPECT_FALSE(tool.beginDrag(view, target, RectHandle::Move, 510.0F, 262.0F));
}

// #288 T7: moving and resizing change x, y, width and height so the rectangle lands under the cursor; Alt resizes
//          about the centre, Shift keeps the proportions, Ctrl snaps to whole steps.
TEST_F(RectToolTest, MoveAndResize)
{
    std::optional<UiRect> moved = dragFrom(510.0F, 262.0F, 520.0F, 272.0F);
    ASSERT_TRUE(moved);
    EXPECT_FLOAT_EQ(moved->x, 20.0F) << "10 px right is 20 units";
    EXPECT_FLOAT_EQ(moved->y, -20.0F) << "10 px down is 20 units down (y up)";
    EXPECT_FLOAT_EQ(moved->width, 200.0F);

    std::optional<UiRect> wider = dragFrom(530.0F, 270.0F, 540.0F, 280.0F);
    ASSERT_TRUE(wider);
    EXPECT_FLOAT_EQ(wider->width, 220.0F);
    EXPECT_FLOAT_EQ(wider->x, 10.0F) << "the left edge stays: the centre moved half";
    EXPECT_FLOAT_EQ(wider->height, 100.0F) << "an edge resizes one way";

    std::optional<UiRect> both = dragFrom(530.0F, 270.0F, 540.0F, 270.0F, {.symmetric = true});
    ASSERT_TRUE(both);
    EXPECT_FLOAT_EQ(both->width, 240.0F);
    EXPECT_FLOAT_EQ(both->x, 0.0F);

    std::optional<UiRect> kept = dragFrom(530.0F, 295.0F, 580.0F, 295.0F, {.keepAspect = true});
    ASSERT_TRUE(kept);
    EXPECT_FLOAT_EQ(kept->width, 300.0F);
    EXPECT_FLOAT_EQ(kept->height, 150.0F);
    EXPECT_FLOAT_EQ(kept->x, 50.0F) << "the top-left corner stays";
    EXPECT_FLOAT_EQ(kept->y, -25.0F);

    std::optional<UiRect> snapped = dragFrom(510.0F, 262.0F, 517.0F, 262.0F, {.snap = true});
    ASSERT_TRUE(snapped);
    EXPECT_FLOAT_EQ(snapped->x, 10.0F) << "14 units snaps to 10";

    std::optional<UiRect> flat = dragFrom(530.0F, 270.0F, 300.0F, 270.0F);
    ASSERT_TRUE(flat);
    EXPECT_FLOAT_EQ(flat->width, 0.0F) << "an edge stops at the opposite one";
}

// #288 T8: moving the pivot or the anchors keeps the rectangle where it is; anchors snap to the parent's edges and
//          middle, and anchors at one point move together.
TEST_F(RectToolTest, PivotAndAnchors)
{
    std::optional<UiRect> pivot = dragFrom(480.0F, 270.0F, 530.0F, 245.0F);
    ASSERT_TRUE(pivot);
    EXPECT_FLOAT_EQ(pivot->pivotX, 1.0F);
    EXPECT_FLOAT_EQ(pivot->pivotY, 1.0F);
    EXPECT_FLOAT_EQ(pivot->x, 100.0F) << "the pivot at the right edge, the rectangle unmoved";
    EXPECT_FLOAT_EQ(pivot->y, 50.0F);

    std::optional<UiRect> anchors = dragFrom(469.5F, 280.5F, 2.0F, 538.0F);
    ASSERT_TRUE(anchors);
    EXPECT_FLOAT_EQ(anchors->anchorMinX, 0.0F) << "pulled to the parent's corner";
    EXPECT_FLOAT_EQ(anchors->anchorMaxX, 0.0F) << "together";
    EXPECT_FLOAT_EQ(anchors->anchorMinY, 0.0F);
    EXPECT_FLOAT_EQ(anchors->anchorMaxY, 0.0F);
    EXPECT_FLOAT_EQ(anchors->x, 960.0F) << "still centred on the canvas";
    EXPECT_FLOAT_EQ(anchors->y, 540.0F);

    // Apart: one anchor moves alone and never passes the other.
    target.rect.anchorMinX = 0.25F;
    target.rect.anchorMaxX = 0.75F;
    target.rect.width = -760.0F; // 200 units wide again, inside a 960-unit stretch
    std::optional<UiRect> right = dragFrom(730.5F, 259.5F, 100.0F, 259.5F);
    ASSERT_TRUE(right);
    EXPECT_FLOAT_EQ(right->anchorMaxX, 0.25F) << "stopped at the min anchor";
    EXPECT_FLOAT_EQ(right->anchorMinX, 0.25F);
    EXPECT_NEAR(right->width, 200.0F, 1e-3) << "the rectangle unmoved, now from width alone";
}
