/// @file
/// @brief Tests for the game UI's widgets: clicks, toggles, sliders, navigation, the parts placed from values, and
///        tints by state.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWidgets.h>

#include <gtest/gtest.h>

#include <optional>
#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

namespace
{
/// @brief A 400 × 400 pixel screen with one canvas of one pixel per unit; rect (0, 0) is centred at (200, 200).
struct WidgetScene
{
    Testing::UiTestScene ui;
    entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F});
    std::vector<UiElement> elements;
    UiInteraction interaction;
    std::vector<UiEvent> events;

    /// @brief Lays the UI out again, after the widgets' parts are placed.
    void layout()
    {
        applyUiWidgets(ui.scene);
        layoutUi(ui.scene, 400.0F, 400.0F, elements);
    }

    /// @brief One frame of the pointer at (x, y).
    void pointer(float x, float y, bool down, bool pressed, bool released)
    {
        layout();
        interaction.update(ui.scene, elements,
                           {.inside = true, .x = x, .y = y, .down = down, .pressed = pressed, .released = released}, {},
                           events);
    }

    /// @brief A press and a release at one point, in two frames.
    void click(float x, float y)
    {
        pointer(x, y, true, true, false);
        pointer(x, y, false, false, true);
    }

    /// @brief One frame of navigation.
    void navigate(const UiNavigationInput& navigation)
    {
        layout();
        interaction.update(ui.scene, elements, {}, navigation, events);
    }

    /// @brief A button with an image.
    entt::entity button(const UiRect& rect, std::string_view name = "Button")
    {
        const entt::entity entity = ui.element(canvas, rect, name);
        ui.scene.registry().emplace<UiButton>(entity);
        ui.scene.registry().emplace<UiImage>(entity);
        return entity;
    }
};
} // namespace

// T10: a press and a release on a button click it, even through its label; letting go elsewhere doesn't; a button
//      that isn't interactable ignores the pointer.
TEST(UiInteraction, ButtonClick)
{
    WidgetScene w;
    const entt::entity button = w.button({.width = 100.0F, .height = 50.0F});
    const entt::entity label = w.ui.element(button, {.width = 100.0F, .height = 50.0F}, "Label");
    w.ui.scene.registry().emplace<UiText>(label);

    w.pointer(200.0F, 200.0F, false, false, false);
    EXPECT_EQ(w.interaction.states().hovered, button); // the label's hit reaches its button
    w.pointer(200.0F, 200.0F, true, true, false);
    EXPECT_EQ(w.interaction.states().pressed, button);
    EXPECT_EQ(w.interaction.states().focused, button);
    EXPECT_TRUE(w.events.empty());
    w.pointer(200.0F, 200.0F, false, false, true);
    ASSERT_EQ(w.events.size(), 1U);
    EXPECT_EQ(w.events[0].kind, UiEventKind::Click);
    EXPECT_EQ(w.events[0].entity, button);
    EXPECT_EQ(w.interaction.states().pressed, entt::entity{entt::null});

    w.events.clear();
    w.pointer(200.0F, 200.0F, true, true, false);
    w.pointer(10.0F, 10.0F, false, false, true); // dragged off and let go: no click
    EXPECT_TRUE(w.events.empty());
    w.click(10.0F, 10.0F); // a click on nothing takes the focus away
    EXPECT_EQ(w.interaction.states().focused, entt::entity{entt::null});

    w.ui.scene.registry().get<UiButton>(button).interactable = false;
    w.click(200.0F, 200.0F);
    EXPECT_TRUE(w.events.empty());
    EXPECT_EQ(w.interaction.states().hovered, entt::entity{entt::null});
    EXPECT_FALSE(w.interaction.press(w.ui.scene, button, w.events));
    w.ui.scene.registry().get<UiButton>(button).interactable = true;
    EXPECT_TRUE(w.interaction.press(w.ui.scene, button, w.events)); // as an agent's ui.press does
    ASSERT_EQ(w.events.size(), 1U);

    // A widget that's destroyed lets go of the focus.
    w.ui.scene.destroy(button);
    w.pointer(10.0F, 10.0F, false, false, false);
    EXPECT_EQ(w.interaction.states().focused, entt::entity{entt::null});
}

// T11: a click flips a toggle and shows its checkmark; dragging a slider sets its value along it (whole numbers,
//      clamped past its ends, reversed directions), with one ValueChanged per change, and places its fill and
//      handle.
TEST(UiInteraction, ToggleAndSlider)
{
    WidgetScene w;
    auto& registry = w.ui.scene.registry();
    const entt::entity toggle = w.ui.element(w.canvas, {.y = 100.0F, .width = 40.0F, .height = 40.0F}, "Toggle");
    const entt::entity mark = w.ui.element(toggle, {.width = 20.0F, .height = 20.0F}, "Checkmark");
    registry.emplace<UiToggle>(toggle, UiToggle{.checkmark = mark});
    w.layout();
    EXPECT_FALSE(registry.get<UiRect>(mark).visible);
    w.click(200.0F, 100.0F);
    ASSERT_EQ(w.events.size(), 1U);
    EXPECT_EQ(w.events[0].kind, UiEventKind::ValueChanged);
    EXPECT_EQ(w.events[0].value, 1.0);
    EXPECT_TRUE(registry.get<UiToggle>(toggle).isOn);
    w.layout();
    EXPECT_TRUE(registry.get<UiRect>(mark).visible);
    w.click(200.0F, 100.0F); // the checkmark's hit reaches the toggle
    EXPECT_FALSE(registry.get<UiToggle>(toggle).isOn);
    EXPECT_EQ(w.events.back().value, 0.0);

    // A slider 200 wide, x 100..300 on screen, around y 300.
    w.events.clear();
    const entt::entity slider = w.ui.element(w.canvas, {.y = -100.0F, .width = 200.0F, .height = 20.0F}, "Slider");
    const entt::entity fill =
        w.ui.element(slider, {.anchorMinX = 0.0F, .anchorMinY = 0.0F, .anchorMaxY = 1.0F}, "Fill");
    const entt::entity handle = w.ui.element(slider, {.width = 10.0F, .height = 20.0F}, "Handle");
    registry.emplace<UiSlider>(slider,
                               UiSlider{.maxValue = 10.0F, .wholeNumbers = true, .fill = fill, .handle = handle});
    w.pointer(148.0F, 300.0F, true, true, false); // 0.24 along: 2.4, rounded to 2
    ASSERT_EQ(w.events.size(), 1U);
    EXPECT_EQ(registry.get<UiSlider>(slider).value, 2.0F);
    w.pointer(149.0F, 300.0F, true, false, false); // 2.45 still rounds to 2: no event
    EXPECT_EQ(w.events.size(), 1U);
    w.pointer(400.0F, 50.0F, true, false, false); // dragged off it: it follows, clamped
    EXPECT_EQ(registry.get<UiSlider>(slider).value, 10.0F);
    w.pointer(400.0F, 50.0F, false, false, true);
    EXPECT_EQ(w.events.size(), 2U);
    EXPECT_EQ(w.events.back().value, 10.0);
    w.layout();
    EXPECT_EQ(registry.get<UiRect>(fill).anchorMaxX, 1.0F);
    EXPECT_EQ(registry.get<UiRect>(fill).anchorMinY, 0.0F); // across, its anchors stay
    EXPECT_EQ(registry.get<UiRect>(handle).anchorMinX, 1.0F);
    EXPECT_EQ(registry.get<UiRect>(handle).anchorMaxX, 1.0F);

    registry.get<UiSlider>(slider).direction = UiDirection::RightToLeft;
    w.pointer(150.0F, 300.0F, true, true, false); // a quarter from the left is three quarters from the right
    w.pointer(150.0F, 300.0F, false, false, true);
    EXPECT_NEAR(registry.get<UiSlider>(slider).value, 8.0F, 0.0F); // 7.5 rounds to 8
    w.layout();
    EXPECT_NEAR(registry.get<UiRect>(fill).anchorMinX, 0.2F, 1e-6F);
    EXPECT_EQ(registry.get<UiRect>(fill).anchorMaxX, 1.0F);
}

// T12: a move with nothing focused focuses the first widget; moves go to the nearest widget that way; submit
//      clicks; left and right step a focused slider.
TEST(UiInteraction, Navigation)
{
    WidgetScene w;
    const entt::entity top = w.button({.y = 100.0F, .width = 80.0F, .height = 40.0F}, "Top");
    const entt::entity middle = w.button({.width = 80.0F, .height = 40.0F}, "Middle");
    const entt::entity right = w.button({.x = 120.0F, .width = 80.0F, .height = 40.0F}, "Right");
    const entt::entity farRight = w.button({.x = 150.0F, .y = 100.0F, .width = 80.0F, .height = 40.0F}, "Far");

    w.navigate({.moveY = -1});
    EXPECT_EQ(w.interaction.states().focused, top);
    w.navigate({.moveY = -1});
    EXPECT_EQ(w.interaction.states().focused, middle);
    w.navigate({.moveX = 1}); // straight right beats the nearer-diagonal one up there
    EXPECT_EQ(w.interaction.states().focused, right);
    w.navigate({.moveX = 1}); // nothing further right on this row, but the far one is right of it
    EXPECT_EQ(w.interaction.states().focused, farRight);
    w.navigate({.moveY = 1}); // nothing above: the focus stays
    EXPECT_EQ(w.interaction.states().focused, farRight);
    w.navigate({.submit = true});
    ASSERT_EQ(w.events.size(), 1U);
    EXPECT_EQ(w.events[0].entity, farRight);

    auto& registry = w.ui.scene.registry();
    const entt::entity slider = w.ui.element(w.canvas, {.y = -100.0F, .width = 200.0F, .height = 20.0F}, "Slider");
    registry.emplace<UiSlider>(slider, UiSlider{.value = 0.5F});
    w.events.clear();
    w.click(200.0F, 300.0F); // focuses it (and sets it where clicked: the middle)
    w.events.clear();
    w.navigate({.moveX = 1});
    EXPECT_NEAR(registry.get<UiSlider>(slider).value, 0.6F, 1e-6F);
    ASSERT_EQ(w.events.size(), 1U);
    w.navigate({.moveX = -1});
    w.navigate({.moveX = -1});
    EXPECT_NEAR(registry.get<UiSlider>(slider).value, 0.4F, 1e-6F);
    EXPECT_EQ(w.interaction.states().focused, slider);
    w.navigate({.moveY = 1}); // across the slider: the focus moves on
    EXPECT_NE(w.interaction.states().focused, slider);
}

// T13: a progress bar's fill follows its value; values are set and clamped; tints colour their target's image by
//      the widget's state.
TEST(UiWidgets, FillsAndTints)
{
    WidgetScene w;
    auto& registry = w.ui.scene.registry();
    const entt::entity bar = w.ui.element(w.canvas, {.width = 200.0F, .height = 20.0F}, "Bar");
    const entt::entity fill = w.ui.element(bar, {.anchorMinX = 0.0F, .anchorMinY = 0.0F, .anchorMaxY = 1.0F});
    registry.emplace<UiProgressBar>(bar,
                                    UiProgressBar{.value = 0.25F, .direction = UiDirection::BottomToTop, .fill = fill});
    w.layout();
    EXPECT_EQ(registry.get<UiRect>(fill).anchorMinY, 0.0F);
    EXPECT_EQ(registry.get<UiRect>(fill).anchorMaxY, 0.25F);
    EXPECT_TRUE(setWidgetValue(w.ui.scene, bar, 3.0));
    EXPECT_EQ(widgetValue(w.ui.scene, bar), std::optional{1.0});
    EXPECT_FALSE(setWidgetValue(w.ui.scene, fill, 1.0));
    EXPECT_EQ(widgetValue(w.ui.scene, fill), std::nullopt);
    EXPECT_FALSE(isInteractable(w.ui.scene, bar)); // a progress bar only shows

    const entt::entity button = w.button({.y = 100.0F, .width = 100.0F, .height = 40.0F});
    const entt::entity background = w.ui.element(button, {.width = 100.0F, .height = 40.0F}, "Background");
    registry.emplace<UiImage>(background, UiImage{.color = {0.5F, 1.0F, 1.0F, 1.0F}});
    const UiColorTint tint{.target = background,
                           .normal = {1.0F, 1.0F, 1.0F, 1.0F},
                           .highlighted = {0.5F, 0.5F, 0.5F, 1.0F},
                           .pressed = {0.25F, 0.25F, 0.25F, 1.0F},
                           .selected = {1.0F, 0.0F, 0.0F, 1.0F},
                           .disabled = {1.0F, 1.0F, 1.0F, 0.5F}};
    registry.emplace<UiColorTint>(button, tint);
    w.layout();
    const UiTextureLookup textures = [](AssetId)
    {
        return std::optional<UiTexture>{};
    };
    const UiFontLookup fonts = [](AssetId)
    {
        return std::optional<UiFont>{};
    };
    const auto backgroundColor = [&](const UiStates* states)
    {
        std::vector<UiQuad> quads;
        buildUiQuads(w.ui.scene, w.elements, textures, fonts, quads, states);
        for (const UiQuad& quad : quads)
        {
            if (quad.entity == static_cast<std::uint32_t>(background))
            {
                return quad.color;
            }
        }
        return Math::Color{};
    };
    EXPECT_EQ(backgroundColor(nullptr).r, 0.5F); // normal: the image's own colour
    UiStates states{.hovered = button};
    EXPECT_EQ(backgroundColor(&states).r, 0.25F); // highlighted × the image's red
    EXPECT_EQ(backgroundColor(&states).g, 0.5F);
    states.pressed = button;
    EXPECT_EQ(backgroundColor(&states).g, 0.25F);
    states = {.focused = button};
    EXPECT_EQ(backgroundColor(&states).g, 0.0F);
    registry.get<UiButton>(button).interactable = false;
    EXPECT_EQ(backgroundColor(&states).a, 0.5F);
    EXPECT_EQ(tintColor(tint, w.ui.scene, button, states).a, 0.5F);
}

// T13b: a click whose press and release land in one frame, and a submit, still show the pressed tint for
//       fadeDuration seconds; then the widget goes back to hovered or selected.
TEST(UiWidgets, ClickFlashesPressed)
{
    WidgetScene w;
    auto& registry = w.ui.scene.registry();
    const entt::entity button = w.button({.width = 100.0F, .height = 40.0F});
    const UiColorTint tint{.pressed = {0.25F, 0.25F, 0.25F, 1.0F}, .fadeDuration = 0.1F};
    registry.emplace<UiColorTint>(button, tint);
    w.layout();
    const auto frame = [&](const UiPointerInput& pointer, const UiNavigationInput& navigation, float seconds)
    {
        w.interaction.update(w.ui.scene, w.elements, pointer, navigation, w.events, seconds);
        return tintColor(tint, w.ui.scene, button, w.interaction.states());
    };

    // Press and release within one frame: clicked, and drawn pressed although nothing is held any more.
    Math::Color color =
        frame({.inside = true, .x = 200.0F, .y = 200.0F, .pressed = true, .released = true}, {}, 1.0F / 60.0F);
    ASSERT_EQ(w.events.size(), 1U);
    EXPECT_EQ(color.r, 0.25F);
    color = frame({.inside = true, .x = 200.0F, .y = 200.0F}, {}, 0.05F);
    EXPECT_EQ(color.r, 0.25F) << "still within the 0.1 s";
    color = frame({.inside = true, .x = 200.0F, .y = 200.0F}, {}, 0.06F);
    EXPECT_EQ(color.r, tint.highlighted.r) << "flash over: hovered again";

    // Enter on the focused button flashes it too.
    color = frame({}, {.submit = true}, 1.0F / 60.0F);
    EXPECT_EQ(w.events.size(), 2U);
    EXPECT_EQ(color.r, 0.25F);
    color = frame({}, {}, 0.2F);
    EXPECT_EQ(color.r, tint.selected.r);

    // No flash at all with a fade of 0.
    registry.get<UiColorTint>(button).fadeDuration = 0.0F;
    const UiColorTint instant = registry.get<UiColorTint>(button);
    w.interaction.update(w.ui.scene, w.elements, {}, {.submit = true}, w.events, 1.0F / 60.0F);
    EXPECT_EQ(tintColor(instant, w.ui.scene, button, w.interaction.states()).r, tint.selected.r);
}

// #289 (owner report: spam clicking didn't work well): every click in a slow frame counts. Three clicks within one
// frame click three times; a release and a new press within one frame finish one click and start the next; a press on
// the button released off it, then a click elsewhere, clicks nothing.
TEST(UiInteraction, SpamClicksAllCount)
{
    WidgetScene w;
    const entt::entity button = w.button({.width = 100.0F, .height = 50.0F});
    w.layout();
    const auto frame = [&w](std::initializer_list<UiPointerEdge> edges, bool down)
    {
        const std::vector<UiPointerEdge> list(edges);
        const UiPointerEdge last = list.empty() ? UiPointerEdge{.x = 200.0F, .y = 200.0F} : list.back();
        w.interaction.update(w.ui.scene, w.elements,
                             {.inside = true, .x = last.x, .y = last.y, .down = down, .edges = list}, {}, w.events,
                             1.0F / 60.0F);
    };
    const UiPointerEdge press{.x = 200.0F, .y = 200.0F, .down = true};
    const UiPointerEdge release{.x = 200.0F, .y = 200.0F, .down = false};

    frame({press, release, press, release, press, release}, false);
    ASSERT_EQ(w.events.size(), 3U);
    EXPECT_EQ(w.events[2].entity, button);

    // Pressed at the end of one frame; released and pressed again in the next; released in the third.
    w.events.clear();
    frame({press}, true);
    frame({release, press}, true);
    EXPECT_EQ(w.events.size(), 1U);
    EXPECT_EQ(w.interaction.states().pressed, button) << "the second press is held";
    frame({release}, false);
    EXPECT_EQ(w.events.size(), 2U);

    // Each edge is tested where it happened: dragged off and released, then clicked elsewhere, all in one frame.
    w.events.clear();
    frame({press,
           {.x = 10.0F, .y = 10.0F, .down = false},
           {.x = 10.0F, .y = 10.0F, .down = true},
           {.x = 10.0F, .y = 10.0F, .down = false}},
          false);
    EXPECT_TRUE(w.events.empty());
    EXPECT_EQ(w.interaction.states().focused, entt::entity{entt::null});
}
