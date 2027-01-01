/// @file
/// @brief Tests for elements on the screen that follow entities (UiFollow.h).

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiFollow.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Math/Scalar.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace Meow2::GameUi
{
namespace
{
/// @brief A 1000 × 1000 screen, a camera at the origin looking along +Z with a 90° view (at 10 m, 50 pixels a metre),
///        and a marker with a frame and a pointer that follows a ship.
class UiFollowTest : public ::testing::Test
{
protected:
    UiFollowTest()
    {
        Scene::Scene::Registry& registry = m_ui.scene.registry();
        const entt::entity canvas = m_ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize});
        m_marker = m_ui.element(canvas, UiRect{.width = 80.0F, .height = 40.0F});
        m_frame = m_ui.element(m_marker, UiRect{});
        m_pointer = m_ui.element(m_marker, UiRect{});
        m_ship = m_ui.scene.create("Ship");
        registry.emplace<Scene::WorldTransform>(m_ship);
        registry.emplace<UiFollow>(m_marker, UiFollow{.target = m_ship, .frame = m_frame, .pointer = m_pointer});
        put({0.0F, 0.0F, 10.0F});
    }

    void put(const Math::Vec3& at)
    {
        DirectX::XMStoreFloat4x4(&m_ui.scene.registry().get<Scene::WorldTransform>(m_ship).matrix,
                                 DirectX::XMMatrixTranslation(at.x, at.y, at.z));
    }

    UiFollow& follow()
    {
        return m_ui.scene.registry().get<UiFollow>(m_marker);
    }

    [[nodiscard]] UiPlacements place(bool playing = true) const
    {
        return placeFollowers(m_ui.scene,
                              {.camera = {},
                               .lens = {.verticalFov = Math::toRadians(90.0F)},
                               .width = 1000.0F,
                               .height = 1000.0F,
                               .playing = playing},
                              [this](entt::entity target) -> std::optional<Math::Sphere>
                              {
                                  const Math::Mat4& m = m_ui.scene.registry().get<Scene::WorldTransform>(target).matrix;
                                  return Math::Sphere{.center = {m._41, m._42, m._43}, .radius = 2.0F};
                              });
    }

    Testing::UiTestScene m_ui;
    entt::entity m_marker = entt::null;
    entt::entity m_frame = entt::null;
    entt::entity m_pointer = entt::null;
    entt::entity m_ship = entt::null;
};
} // namespace

// #364 T6: in view the element sits on its target; the layout uses that and the saved rectangle isn't touched.
TEST_F(UiFollowTest, InViewSitsOnItsTarget)
{
    put({2.0F, 4.0F, 10.0F});
    follow().offset = {0.0F, 1.0F, 0.0F};
    const UiPlacements placements = place();
    const UiPlacement& marker = placements.at(m_marker);
    EXPECT_FALSE(marker.hidden);
    EXPECT_NEAR(marker.x, 600.0F, 0.1F);
    EXPECT_NEAR(marker.y, 250.0F, 0.1F);
    EXPECT_FALSE(placements.at(m_frame).hidden);
    EXPECT_TRUE(placements.at(m_pointer).hidden);

    std::vector<UiElement> elements;
    layoutUi(m_ui.scene, 1000.0F, 1000.0F, elements, &placements);
    const auto found = std::ranges::find(elements, m_marker, &UiElement::entity);
    ASSERT_NE(found, elements.end());
    EXPECT_NEAR(found->box.x, 560.0F, 0.1F);
    EXPECT_NEAR(found->box.y, 230.0F, 0.1F);
    EXPECT_FLOAT_EQ(found->box.width, 80.0F);
    EXPECT_EQ(std::ranges::find(elements, m_pointer, &UiElement::entity), elements.end());
    EXPECT_FLOAT_EQ(m_ui.scene.registry().get<UiRect>(m_marker).x, 0.0F);
}

// #364 T6: with fit it grows as its target comes nearer, and is never smaller than minSize.
TEST_F(UiFollowTest, SizedToItsTarget)
{
    follow().fit = true;
    follow().padding = 10.0F;
    follow().minSize = 48.0F;
    EXPECT_NEAR(place().at(m_marker).width, 2.0F * (2.0F * 50.0F + 10.0F), 0.1F);
    put({0.0F, 0.0F, 500.0F});
    EXPECT_FLOAT_EQ(place().at(m_marker).width, 48.0F);
}

// #364 T6: out of view it's hidden, or waits at the edge on the side its target is on, its pointer turned there; also
// for one behind the camera.
TEST_F(UiFollowTest, OutOfViewHidesOrWaitsAtTheEdge)
{
    put({30.0F, 0.0F, 10.0F});
    EXPECT_TRUE(place().at(m_marker).hidden);

    follow().stayOnScreen = true;
    follow().edgeMargin = 50.0F;
    UiPlacements placements = place();
    EXPECT_FALSE(placements.at(m_marker).hidden);
    EXPECT_NEAR(placements.at(m_marker).x, 950.0F, 0.1F);
    EXPECT_NEAR(placements.at(m_marker).y, 500.0F, 0.1F);
    EXPECT_TRUE(placements.at(m_frame).hidden);
    EXPECT_FALSE(placements.at(m_pointer).hidden);
    EXPECT_NEAR(placements.at(m_pointer).turn, 90.0F, 0.1F); // to the right, clockwise from the top

    put({-3.0F, 0.0F, -10.0F}); // behind, to the left: turning left is the short way
    placements = place();
    EXPECT_FALSE(placements.at(m_marker).hidden);
    EXPECT_NEAR(placements.at(m_marker).x, 50.0F, 0.1F);
    EXPECT_FALSE(placements.at(m_pointer).hidden);
}

// #364 T6: too far away it's hidden; without its target it's hidden while the game runs and stays put in the editor.
TEST_F(UiFollowTest, TooFarOrWithoutATarget)
{
    follow().maxDistance = 9.0F;
    EXPECT_TRUE(place().at(m_marker).hidden);
    follow().maxDistance = 11.0F;
    EXPECT_FALSE(place().at(m_marker).hidden);

    m_ui.scene.registry().destroy(m_ship);
    EXPECT_TRUE(place().at(m_marker).hidden);
    EXPECT_FALSE(place(false).contains(m_marker));
}
} // namespace Meow2::GameUi
