/// @file
/// @brief Tests for GameWorld's canvases in the world: the pointer works on them through the game's camera.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

namespace Meow2::Game
{
namespace
{
/// @brief A world without a GPU: a camera at the origin looking along +Z, on a 1000 × 1000 screen with a 90° view.
class WorldUi : public ::testing::Test
{
protected:
    WorldUi()
    {
        Scene::registerSceneComponents(m_components);
        GameUi::registerUiComponents(m_components);
        m_world.newScene();
        m_world.setViewSize(1000, 1000);
        Scene::Scene::Registry& registry = m_world.scene().registry();
        registry.clear<Scene::Camera>(); // a new scene's own
        const entt::entity camera = m_world.scene().create("Camera");
        m_world.hierarchy().add(camera, {});
        Scene::Camera settings{};
        settings.lens.verticalFov = Math::toRadians(90.0F);
        settings.main = true;
        registry.emplace<Scene::Camera>(camera, settings);
    }

    entt::entity element(entt::entity parent, const GameUi::UiRect& rect)
    {
        const entt::entity entity = m_world.scene().create("Element");
        m_world.hierarchy().add(entity, {}, parent);
        m_world.scene().registry().emplace<GameUi::UiRect>(entity, rect);
        return entity;
    }

    /// @brief A 2 m × 2 m panel of 200 × 200 units, 2 m ahead.
    entt::entity panel(float curve)
    {
        const entt::entity entity = m_world.scene().create("Panel");
        m_world.hierarchy().add(entity, Math::Transform{.position = {0.0F, 0.0F, 2.0F}, .rotation = {}});
        m_world.scene().registry().emplace<GameUi::UiCanvas>(entity);
        m_world.scene().registry().emplace<GameUi::UiWorldCanvas>(
            entity, GameUi::UiWorldCanvas{.width = 2.0F, .height = 2.0F, .unitsPerMeter = 100.0F, .curve = curve});
        return entity;
    }

    void frame()
    {
        m_world.update(nullptr);
        static_cast<void>(m_world.buildUi(1000, 1000));
        m_panels = m_world.buildWorldUi().size();
    }

    /// @brief How often a widget was clicked by a press and release there.
    std::ptrdiff_t clicks(entt::entity widget, float x, float y)
    {
        const std::array<GameUi::UiPointerEdge, 2> edges{
            {{.x = x, .y = y, .down = true}, {.x = x, .y = y, .down = false}}};
        m_world.interactUi({.inside = true, .x = x, .y = y, .pressed = true, .released = true, .edges = edges}, {});
        const std::vector<GameUi::UiEvent> events = m_world.takeUiEvents();
        return std::ranges::count_if(events, [widget](const GameUi::UiEvent& event)
                                     { return event.kind == GameUi::UiEventKind::Click && event.entity == widget; });
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 1}, m_log};
    UuidGenerator m_ids;
    FileSystem::FileSystem m_files{m_log};
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Scene::ComponentRegistry m_components;
    GameWorld m_world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    std::size_t m_panels = 0;
};
} // namespace

// #364 T7: a click on a button on a panel, flat and bent, presses it; beside it, nothing; a button on the screen over
// it comes first, an image there doesn't block it.
TEST_F(WorldUi, ButtonOnAPanelIsClicked)
{
    Scene::Scene::Registry& registry = m_world.scene().registry();
    const entt::entity canvas = panel(0.0F);
    // The right half of the panel: 50 to 100 units right of its middle.
    const entt::entity button = element(canvas, {.x = 75.0F, .width = 50.0F, .height = 100.0F});
    registry.emplace<GameUi::UiButton>(button);
    for (const float curve : {0.0F, 60.0F})
    {
        registry.get<GameUi::UiWorldCanvas>(canvas).curve = curve;
        frame();
        EXPECT_EQ(m_panels, 1U);
        EXPECT_EQ(clicks(button, 690.0F, 500.0F), 1) << curve; // 0.75 m to the right, at 2 m: 187 pixels when flat
        EXPECT_EQ(clicks(button, 500.0F, 500.0F), 0) << curve;
        EXPECT_EQ(clicks(button, 900.0F, 500.0F), 0) << curve;
    }

    const entt::entity screen = m_world.scene().create("Canvas");
    m_world.hierarchy().add(screen, {});
    registry.emplace<GameUi::UiCanvas>(screen, GameUi::UiCanvas{.scaleMode = GameUi::UiScaleMode::ConstantPixelSize});
    const entt::entity over = element(screen, {.x = 190.0F, .width = 40.0F, .height = 40.0F});
    registry.emplace<GameUi::UiImage>(over);
    frame();
    EXPECT_EQ(clicks(button, 690.0F, 500.0F), 1) << "an image lets the pointer through";
    registry.emplace<GameUi::UiButton>(over);
    EXPECT_EQ(clicks(button, 690.0F, 500.0F), 0);
    EXPECT_EQ(clicks(over, 690.0F, 500.0F), 1);
}

// #364 T7: a slider on a panel follows the pointer, and keeps its last value while the pointer is off the panel.
TEST_F(WorldUi, SliderOnAPanelIsDragged)
{
    Scene::Scene::Registry& registry = m_world.scene().registry();
    const entt::entity canvas = panel(0.0F);
    const entt::entity slider = element(canvas, {.width = 160.0F, .height = 40.0F});
    registry.emplace<GameUi::UiSlider>(slider, GameUi::UiSlider{.value = 0.0F});
    frame();
    m_world.interactUi({.inside = true, .x = 500.0F, .y = 500.0F, .down = true, .pressed = true}, {});
    EXPECT_NEAR(registry.get<GameUi::UiSlider>(slider).value, 0.5F, 0.02F);
    m_world.interactUi({.inside = true, .x = 600.0F, .y = 500.0F, .down = true}, {}); // 40 units of 160 further
    EXPECT_NEAR(registry.get<GameUi::UiSlider>(slider).value, 0.75F, 0.02F);
    m_world.interactUi({.inside = true, .x = 990.0F, .y = 20.0F, .down = true}, {});
    EXPECT_NEAR(registry.get<GameUi::UiSlider>(slider).value, 0.75F, 0.02F);
    m_world.interactUi({.inside = true, .x = 990.0F, .y = 20.0F, .released = true}, {});
    m_world.interactUi({.inside = true, .x = 400.0F, .y = 500.0F}, {});
    EXPECT_NEAR(registry.get<GameUi::UiSlider>(slider).value, 0.75F, 0.02F) << "let go";
}

// #364 T12: on a bulging canvas a button is clicked where it shows, not where it's laid out; on a panel too.
TEST_F(WorldUi, BulgingButtonsAreClickedWhereTheyShow)
{
    Scene::Scene::Registry& registry = m_world.scene().registry();
    const entt::entity screen = m_world.scene().create("Canvas");
    m_world.hierarchy().add(screen, {});
    registry.emplace<GameUi::UiCanvas>(screen, GameUi::UiCanvas{.scaleMode = GameUi::UiScaleMode::ConstantPixelSize});
    const entt::entity button = element(screen, {.x = 300.0F, .width = 40.0F, .height = 40.0F});
    registry.emplace<GameUi::UiButton>(button);
    frame();
    EXPECT_EQ(clicks(button, 800.0F, 500.0F), 1);
    registry.emplace<GameUi::UiEffects>(screen, GameUi::UiEffects{.lens = 1.0F});
    frame();
    EXPECT_EQ(clicks(button, 800.0F, 500.0F), 0);
    EXPECT_EQ(clicks(button, 764.0F, 500.0F), 1);

    const entt::entity canvas = panel(0.0F);
    registry.emplace<GameUi::UiEffects>(canvas, GameUi::UiEffects{.lens = 1.0F});
    // 70 to 90 units left of the middle; 80 show at about 64, which is 160 pixels.
    const entt::entity onPanel = element(canvas, {.x = -80.0F, .width = 20.0F, .height = 40.0F});
    registry.emplace<GameUi::UiButton>(onPanel);
    frame();
    EXPECT_EQ(clicks(onPanel, 340.0F, 500.0F), 1);
    EXPECT_EQ(clicks(onPanel, 300.0F, 500.0F), 0);
}
} // namespace Meow2::Game
