/// @file
/// @brief Tests for canvases in the world (UiWorld.h) and the shapes made for them: pages, bends, rays, arcs and
///        brackets.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

namespace Meow2::GameUi
{
namespace
{
using Testing::UiTestScene;

/// @brief A canvas in the world at `at`.
entt::entity worldCanvas(UiTestScene& ui, const UiWorldCanvas& settings, const Math::Vec3& at = {})
{
    const entt::entity entity = ui.canvas();
    ui.scene.registry().emplace<UiWorldCanvas>(entity, settings);
    Scene::WorldTransform world{};
    DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(at.x, at.y, at.z));
    ui.scene.registry().emplace<Scene::WorldTransform>(entity, world);
    return entity;
}

/// @brief The quads of a canvas over a screen of `width` × `height` pixels.
std::vector<UiQuad> quadsOf(UiTestScene& ui, float width, float height)
{
    std::vector<UiElement> elements;
    layoutUi(ui.scene, width, height, elements);
    std::vector<UiQuad> quads;
    buildUiQuads(
        ui.scene, elements, [](AssetId) { return std::optional<UiTexture>{}; },
        [](AssetId) { return std::optional<UiFont>{}; }, quads);
    return quads;
}
} // namespace

// #364 T1: a canvas in the world is laid out on a page of its own, whatever the screen; the screen's layout leaves it
// out; a hidden one, and one inside another canvas, isn't a panel.
TEST(UiWorld, CanvasIsLaidOutInItsOwnPixels)
{
    UiTestScene ui;
    const entt::entity panel = worldCanvas(ui, {.width = 2.0F, .height = 1.0F, .unitsPerMeter = 400.0F});
    const entt::entity corner = ui.element(panel, UiRect{.anchorMinX = 1.0F,
                                                         .anchorMinY = 1.0F,
                                                         .anchorMaxX = 1.0F,
                                                         .anchorMaxY = 1.0F,
                                                         .pivotX = 1.0F,
                                                         .pivotY = 1.0F,
                                                         .x = 0.0F,
                                                         .y = 0.0F,
                                                         .width = 100.0F,
                                                         .height = 50.0F});
    std::vector<UiElement> elements;
    layoutUi(ui.scene, 1920.0F, 1080.0F, elements);
    EXPECT_TRUE(elements.empty());

    const std::vector<UiPanel> panels = worldPanels(ui.scene);
    ASSERT_EQ(panels.size(), 1U);
    const Math::Vec2 page = panelPage(panels[0]);
    EXPECT_FLOAT_EQ(page.x, 800.0F);
    EXPECT_FLOAT_EQ(page.y, 400.0F);
    layoutCanvas(ui.scene, panel, page.x, page.y, 1.0F, elements);
    ASSERT_EQ(elements.size(), 2U);
    EXPECT_EQ(elements[1].entity, corner);
    EXPECT_FLOAT_EQ(elements[1].box.x, 700.0F);
    EXPECT_FLOAT_EQ(elements[1].box.y, 0.0F);
    EXPECT_FLOAT_EQ(elements[1].box.width, 100.0F);

    ui.scene.registry().emplace<UiRect>(panel, UiRect{.visible = false});
    EXPECT_TRUE(worldPanels(ui.scene).empty());
}

// #364 T2: a bend keeps the width along the panel, brings its sides to the reader (−Z), or with a negative curve away
// from them, and leaves the middle where it was.
TEST(UiWorld, BendKeepsWidthAndCurvesSides)
{
    UiTestScene ui;
    const entt::entity entity =
        worldCanvas(ui, {.width = 2.0F, .height = 1.0F, .unitsPerMeter = 100.0F, .curve = 90.0F});
    const UiPanel panel = worldPanel(ui.scene, entity).value();
    const Math::Vec3 middle = panelPoint(panel, 100.0F, 50.0F);
    EXPECT_NEAR(middle.x, 0.0F, 1e-5F);
    EXPECT_NEAR(middle.y, 0.0F, 1e-5F);
    EXPECT_NEAR(middle.z, 0.0F, 1e-5F);
    const Math::Vec3 left = panelPoint(panel, 0.0F, 0.0F);
    const Math::Vec3 right = panelPoint(panel, 200.0F, 0.0F);
    EXPECT_LT(left.z, -0.1F);
    EXPECT_FLOAT_EQ(left.z, right.z);
    EXPECT_FLOAT_EQ(left.x, -right.x);
    EXPECT_FLOAT_EQ(left.y, 0.5F);
    float length = 0.0F;
    Math::Vec3 before = left;
    for (int i = 1; i <= 200; ++i)
    {
        const Math::Vec3 at = panelPoint(panel, static_cast<float>(i), 0.0F);
        length += std::hypot(at.x - before.x, at.z - before.z);
        before = at;
    }
    EXPECT_NEAR(length, 2.0F, 1e-3F);

    ui.scene.registry().get<UiWorldCanvas>(entity).curve = -90.0F;
    EXPECT_GT(panelPoint(worldPanel(ui.scene, entity).value(), 0.0F, 0.0F).z, 0.1F);
}

// #364 T3: a ray finds the same place panelPoint() says, flat and bent, and nothing beside or behind; a panel that
// faces the camera is turned to it.
TEST(UiWorld, RayFindsThePixelOnFlatAndBentPanels)
{
    for (const float curve : {0.0F, 120.0F, -120.0F})
    {
        UiTestScene ui;
        const entt::entity entity = worldCanvas(
            ui, {.width = 2.0F, .height = 1.0F, .unitsPerMeter = 100.0F, .curve = curve}, {1.0F, 2.0F, 5.0F});
        const UiPanel panel = worldPanel(ui.scene, entity).value();
        const Math::Vec3 eye{1.0F, 2.0F, 3.0F};
        const Math::Mat4 world = panelMatrix(panel, {.position = eye, .rotation = {}});
        for (const Math::Vec2 at : {Math::Vec2{100.0F, 50.0F}, Math::Vec2{20.0F, 10.0F}, Math::Vec2{190.0F, 95.0F}})
        {
            const Math::Vec3 local = panelPoint(panel, at.x, at.y);
            const Math::Vec3 to{local.x + 1.0F - eye.x, local.y + 2.0F - eye.y, local.z + 5.0F - eye.z};
            const float length = std::hypot(to.x, to.y, to.z);
            const Math::Ray ray{.origin = eye, .direction = {to.x / length, to.y / length, to.z / length}};
            const std::optional<UiPanelHit> hit = hitPanel(panel, world, ray);
            ASSERT_TRUE(hit) << curve;
            EXPECT_NEAR(hit->x, at.x, 0.05F) << curve;
            EXPECT_NEAR(hit->y, at.y, 0.05F) << curve;
            EXPECT_NEAR(hit->distance, length, 1e-3F) << curve;
        }
        EXPECT_FALSE(hitPanel(panel, world, {.origin = eye, .direction = {0.0F, 1.0F, 0.0F}})) << curve;
        EXPECT_FALSE(hitPanel(panel, world, {.origin = eye, .direction = {0.0F, 0.0F, -1.0F}})) << curve;
    }

    UiTestScene ui;
    const entt::entity entity = worldCanvas(ui, {.facing = UiFacing::Camera}, {0.0F, 0.0F, 0.0F});
    // From the side, a fixed panel is seen edge on.
    const Math::Transform side{.position = {-5.0F, 0.0F, 0.0F},
                               .rotation = Math::fromEuler({0.0F, std::numbers::pi_v<float> / 2.0F, 0.0F})};
    const Math::Ray ray{.origin = side.position, .direction = {1.0F, 0.0F, 0.0F}};
    const UiPanel facing = worldPanel(ui.scene, entity).value();
    EXPECT_TRUE(hitPanel(facing, panelMatrix(facing, side), ray));
    UiPanel fixed = facing;
    fixed.facing = UiFacing::Fixed;
    EXPECT_FALSE(hitPanel(fixed, panelMatrix(fixed, side), ray));
    // Upright: turned around the vertical axis alone.
    UiPanel upright = facing;
    upright.facing = UiFacing::CameraUpright;
    const Math::Transform above{.position = {0.0F, 5.0F, -5.0F}, .rotation = Math::fromEuler({0.7F, 0.3F, 0.0F})};
    const Math::Mat4 standing = panelMatrix(upright, above);
    EXPECT_NEAR(standing._22, 1.0F, 1e-5F);
    EXPECT_NEAR(standing._31, std::sin(0.3F), 1e-5F);
}

// #364 T4: an arc fills its rectangle; `fill` shortens it; anticlockwise ones start where they end; none at 0.
TEST(UiArc, RadiiAndFill)
{
    UiTestScene ui;
    const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize});
    const entt::entity gauge = ui.element(canvas, UiRect{.width = 100.0F, .height = 60.0F});
    UiArc& arc = ui.scene.registry().emplace<UiArc>(
        gauge, UiArc{.startAngle = -90.0F, .sweep = 180.0F, .thickness = 10.0F, .fill = 0.5F});
    std::vector<UiQuad> quads = quadsOf(ui, 400.0F, 200.0F);
    ASSERT_EQ(quads.size(), 1U);
    EXPECT_EQ(quads[0].kind, UiQuadKind::Arc);
    EXPECT_FLOAT_EQ(quads[0].arc.x, 20.0F);
    EXPECT_FLOAT_EQ(quads[0].arc.y, 30.0F);
    EXPECT_NEAR(quads[0].arc.z, Math::toRadians(-90.0F), 1e-5F);
    EXPECT_NEAR(quads[0].arc.w, Math::toRadians(90.0F), 1e-5F);
    EXPECT_FLOAT_EQ(quads[0].box.x + quads[0].box.width * 0.5F, 200.0F);

    arc.sweep = -180.0F;
    quads = quadsOf(ui, 400.0F, 200.0F);
    ASSERT_EQ(quads.size(), 1U);
    EXPECT_NEAR(quads[0].arc.z, Math::toRadians(-180.0F), 1e-5F);
    EXPECT_NEAR(quads[0].arc.w, Math::toRadians(90.0F), 1e-5F);

    arc.fill = 0.0F;
    EXPECT_TRUE(quadsOf(ui, 400.0F, 200.0F).empty());
}

// #364 T5: brackets are eight solid rectangles at the corners, which don't overlap, also when the frame is small.
TEST(UiBrackets, EightSolidQuads)
{
    UiTestScene ui;
    const entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize});
    const entt::entity frame = ui.element(canvas, UiRect{.width = 100.0F, .height = 80.0F});
    ui.scene.registry().emplace<UiBrackets>(frame, UiBrackets{.length = 20.0F, .thickness = 4.0F});
    for (const float width : {100.0F, 30.0F})
    {
        ui.scene.registry().get<UiRect>(frame).width = width;
        const std::vector<UiQuad> quads = quadsOf(ui, 400.0F, 200.0F);
        ASSERT_EQ(quads.size(), 8U);
        for (std::size_t i = 0; i < quads.size(); ++i)
        {
            const UiBox& a = quads[i].box;
            EXPECT_EQ(quads[i].kind, UiQuadKind::Solid);
            EXPECT_GE(a.x, 200.0F - width * 0.5F - 1e-3F);
            EXPECT_LE(a.x + a.width, 200.0F + width * 0.5F + 1e-3F);
            for (std::size_t j = i + 1; j < quads.size(); ++j)
            {
                const UiBox& b = quads[j].box;
                const float across = std::min(a.x + a.width, b.x + b.width) - std::max(a.x, b.x);
                const float down = std::min(a.y + a.height, b.y + b.height) - std::max(a.y, b.y);
                EXPECT_FALSE(across > 1e-3F && down > 1e-3F) << i << " and " << j;
            }
        }
    }
}
} // namespace Meow2::GameUi
