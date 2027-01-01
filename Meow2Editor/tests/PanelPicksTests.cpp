/// @file
/// @brief Tests for clicking canvases in the world in the editor viewport.

#include "Viewports/PanelPicks.h"

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <memory_resource>
#include <vector>

namespace Meow2::Editor
{
// #364 T9: a panel comes before the meshes behind it and after those in front of it, its element right after it; one
// drawn on top comes first; a mesh that's only near the cursor comes after it; beside the panel nothing changes.
TEST(PanelPicks, PanelsSortedAmongMeshes)
{
    UuidGenerator ids;
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()};
    Scene::ComponentRegistry components;
    Scene::registerSceneComponents(components);
    GameUi::registerUiComponents(components);
    components.registerAll(scene);
    Scene::Scene::Registry& registry = scene.registry();
    const entt::entity panel = scene.create("Panel");
    registry.emplace<GameUi::UiCanvas>(panel);
    registry.emplace<GameUi::UiWorldCanvas>(
        panel, GameUi::UiWorldCanvas{.width = 2.0F, .height = 2.0F, .unitsPerMeter = 100.0F});
    Scene::WorldTransform world{};
    DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(0.0F, 0.0F, 4.0F));
    registry.emplace<Scene::WorldTransform>(panel, world);
    const entt::entity image = scene.create("Image");
    registry.emplace<GameUi::UiRect>(image, GameUi::UiRect{.width = 50.0F, .height = 50.0F});
    registry.emplace<Scene::Parent>(image, Scene::Parent{panel});
    const entt::entity ahead = scene.create("In front");
    const entt::entity behind = scene.create("Behind");

    const PickView view{.camera = {}, .lens = {.nearZ = 0.1F}, .width = 100.0F, .height = 100.0F};
    const std::vector<entt::entity> entities{ahead, behind};
    PickResult result{.x = 50, .y = 50, .hits = {{.depth = 0.1F / 2.0F}, {.depth = 0.1F / 6.0F}}};
    EXPECT_EQ(withPanels(scene, view, result, entities), (std::vector{ahead, panel, image, behind}));

    registry.get<GameUi::UiWorldCanvas>(panel).onTop = true;
    EXPECT_EQ(withPanels(scene, view, result, entities), (std::vector{panel, image, ahead, behind}));
    registry.get<GameUi::UiWorldCanvas>(panel).onTop = false;
    result.hits[0].distance = 4;
    EXPECT_EQ(withPanels(scene, view, result, entities), (std::vector{panel, image, ahead, behind}));
    result.x = 2;
    EXPECT_EQ(withPanels(scene, view, result, entities), entities);
}
} // namespace Meow2::Editor
