/// @file
/// @brief Tests for named controls and actions: names, several controls per action, dead zones, the player's controls,
///        and what the InputSystem adds for them (sticks as buttons, wheel taps, fixed-step movement, rumble).

#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Platform/Input/InputActions.h>
#include <Meow2/Platform/Input/InputControls.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory_resource>
#include <set>
#include <string>
#include <vector>

namespace
{
using namespace Meow2::Input;

constexpr GamepadId c_pad = 7;
constexpr GamepadId c_otherPad = 9;

/// @brief An InputSystem on its own bus.
class InputActionsTest : public ::testing::Test
{
protected:
    /// @brief Applies what was submitted, like one frame of the game loop.
    void frame()
    {
        m_input.beginFrame();
        m_events.dispatchQueued();
    }

    void connect(GamepadId pad)
    {
        m_input.submit(GamepadConnection{.gamepad = pad, .connected = true, .name = "Pad"});
    }

    void push(GamepadAxis axis, float value, GamepadId pad = c_pad)
    {
        m_input.submit(GamepadAxisInput{.gamepad = pad, .axis = axis, .value = value});
    }

    Meow2::Events::EventBus m_events{*std::pmr::new_delete_resource()};
    InputSystem m_input{m_events};
    const InputAction m_fire{.name = "Fire",
                             .controls = {controlOf(MouseButton::Left), controlOf(GamepadAxis::RightTrigger, true)}};
};
} // namespace

// #345 T1: every control has a name of its own that reads back, whatever the case; unknown names are refused.
TEST(InputControls, NamesRoundTrip)
{
    std::set<std::string_view> names;
    for (const NamedControl& entry : namedControls())
    {
        EXPECT_TRUE(names.insert(entry.name).second) << entry.name << " twice";
        EXPECT_EQ(parseControl(entry.name), entry.control) << entry.name;
        EXPECT_EQ(controlName(entry.control), entry.name) << entry.name << ": two names for one control";
    }
    EXPECT_EQ(parseControl("padrighttrigger"), controlOf(GamepadAxis::RightTrigger, true));
    EXPECT_EQ(parseControl("W"), controlOf(Key::W));
    EXPECT_FALSE(parseControl("Wup"));
    EXPECT_FALSE(parseControl(""));
    EXPECT_TRUE(controlName({}).empty());

    const auto parsed = parseControls(std::vector<std::string>{"W", "PadSouth", "w"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(*parsed, (std::vector{controlOf(Key::W), controlOf(GamepadButton::South)})) << "each once";
    EXPECT_EQ(controlNames(*parsed), (std::vector<std::string>{"W", "PadSouth"}));
    const auto unknown = parseControls(std::vector<std::string>{"W", "Nope"});
    ASSERT_FALSE(unknown);
    EXPECT_NE(unknown.error().message.find("Nope"), std::string::npos);
}

// #345 T2: a trigger counts as pressed from half way and until it's back below 0.4, so one near the middle doesn't
// flicker; sticks do so per direction.
TEST_F(InputActionsTest, TriggerCountsAsPressedPastHalfWay)
{
    constexpr InputControl c_trigger = controlOf(GamepadAxis::RightTrigger, true);
    connect(c_pad);
    push(GamepadAxis::RightTrigger, 0.45F);
    frame();
    EXPECT_FALSE(m_input.isDown(c_trigger));
    EXPECT_FLOAT_EQ(m_input.value(c_trigger), 0.45F);
    push(GamepadAxis::RightTrigger, 0.55F);
    frame();
    EXPECT_TRUE(m_input.isDown(c_trigger));
    EXPECT_TRUE(m_input.wasPressed(c_trigger));
    push(GamepadAxis::RightTrigger, 0.45F);
    frame();
    EXPECT_TRUE(m_input.isDown(c_trigger)) << "still held a little below half way";
    EXPECT_FALSE(m_input.wasPressed(c_trigger));
    push(GamepadAxis::RightTrigger, 0.3F);
    frame();
    EXPECT_FALSE(m_input.isDown(c_trigger));
    EXPECT_TRUE(m_input.wasReleased(c_trigger));

    push(GamepadAxis::LeftY, -0.9F); // up
    frame();
    EXPECT_TRUE(m_input.isDown(*parseControl("PadLeftStickUp")));
    EXPECT_FALSE(m_input.isDown(*parseControl("PadLeftStickDown")));
    EXPECT_FLOAT_EQ(m_input.value(*parseControl("PadLeftStickDown")), 0.0F);

    // Unplugged while held: it's let go, once.
    m_input.submit(GamepadConnection{.gamepad = c_pad, .connected = false});
    frame();
    EXPECT_FALSE(m_input.isDown(*parseControl("PadLeftStickUp")));
    EXPECT_TRUE(m_input.wasReleased(*parseControl("PadLeftStickUp")));
    frame();
    EXPECT_FALSE(m_input.wasReleased(*parseControl("PadLeftStickUp")));
}

// A turn of the wheel is a tap: pressed and released in the same frame, and once per fixed step.
TEST_F(InputActionsTest, WheelIsATap)
{
    const InputAction next{.name = "Next", .controls = {controlOf(WheelDirection::Up)}};
    m_input.submit(MouseWheelInput{.y = 1.0F});
    frame();
    EXPECT_TRUE(actionPressed(m_input, next));
    EXPECT_FLOAT_EQ(actionStrength(m_input, next), 1.0F);
    EXPECT_FALSE(m_input.wasPressed(controlOf(WheelDirection::Down)));
    frame();
    EXPECT_FALSE(actionPressed(m_input, next));
    EXPECT_FALSE(actionDown(m_input, next));
    EXPECT_TRUE(actionPressed(m_input, next, InputStep::Fixed)) << "waits for the fixed step";
    m_input.endFixedStep();
    EXPECT_FALSE(actionPressed(m_input, next, InputStep::Fixed));
}

// #345 T3: movement and wheel turns in frames without a fixed step add up for the next one, which sees them once.
TEST_F(InputActionsTest, MouseMovementReachesFixedSteps)
{
    m_input.submit(MouseMotionInput{.x = 3.0F, .y = 1.0F, .dx = 3.0F, .dy = 1.0F});
    m_input.submit(MouseWheelInput{.y = 1.0F});
    frame();
    m_input.submit(MouseMotionInput{.x = 5.0F, .y = 0.0F, .dx = 2.0F, .dy = -1.0F});
    m_input.submit(MouseWheelInput{.y = 1.0F});
    frame();
    EXPECT_EQ(m_input.mouseDelta(InputStep::Frame), (Vec2{2.0F, -1.0F}));
    EXPECT_EQ(m_input.mouseDelta(InputStep::Fixed), (Vec2{5.0F, 0.0F}));
    EXPECT_EQ(m_input.wheelDelta(InputStep::Fixed), (Vec2{0.0F, 2.0F}));
    m_input.endFixedStep();
    EXPECT_EQ(m_input.mouseDelta(InputStep::Fixed), Vec2{});
    EXPECT_EQ(m_input.wheelDelta(InputStep::Fixed), Vec2{});
}

// #345 T4: a rumble goes to the gamepad used last, clamped; the newest replaces an older one not yet carried out.
TEST_F(InputActionsTest, RumbleGoesToTheLastUsedGamepad)
{
    m_input.rumble(1.0F, 1.0F, 1.0F);
    EXPECT_TRUE(m_input.takeRumbles().empty()) << "no gamepad, no rumble";
    connect(c_pad);
    connect(c_otherPad);
    frame();
    EXPECT_EQ(m_input.lastGamepad(), c_pad) << "the first one until one is used";
    EXPECT_FALSE(m_input.usingGamepad());
    m_input.submit(GamepadButtonInput{.gamepad = c_otherPad, .button = GamepadButton::East, .down = true});
    frame();
    EXPECT_EQ(m_input.lastGamepad(), c_otherPad);
    EXPECT_TRUE(m_input.usingGamepad());
    EXPECT_EQ(m_input.pressedControl(), controlOf(GamepadButton::East));

    m_input.rumble(0.1F, 0.1F, 0.1F);
    m_input.rumble(2.0F, -1.0F, 100.0F);
    const std::vector<RumbleRequest> rumbles = m_input.takeRumbles();
    ASSERT_EQ(rumbles.size(), 1U);
    EXPECT_EQ(rumbles[0].gamepad, c_otherPad);
    EXPECT_FLOAT_EQ(rumbles[0].low, 1.0F);
    EXPECT_FLOAT_EQ(rumbles[0].high, 0.0F);
    EXPECT_FLOAT_EQ(rumbles[0].seconds, c_maxRumbleSeconds);
    EXPECT_TRUE(m_input.takeRumbles().empty());
    m_input.stopRumble();
    EXPECT_EQ(m_input.takeRumbles().size(), 2U) << "every gamepad";

    m_input.submit(MouseMotionInput{.x = 1.0F, .dx = 1.0F});
    frame();
    EXPECT_TRUE(m_input.usingGamepad()) << "a bumped desk isn't using the mouse";
    m_input.submit(KeyInput{.key = Key::W, .down = true});
    frame();
    EXPECT_FALSE(m_input.usingGamepad());
}

// #345 T5: any of an action's controls does it; it starts once while they overlap, and ends with the last.
TEST_F(InputActionsTest, OneActionSeveralControls)
{
    connect(c_pad);
    frame();
    EXPECT_FALSE(actionDown(m_input, m_fire));
    m_input.submit(MouseButtonInput{.button = MouseButton::Left, .down = true});
    frame();
    EXPECT_TRUE(actionDown(m_input, m_fire));
    EXPECT_TRUE(actionPressed(m_input, m_fire));
    push(GamepadAxis::RightTrigger, 1.0F);
    frame();
    EXPECT_FALSE(actionPressed(m_input, m_fire)) << "it's on already";
    m_input.submit(MouseButtonInput{.button = MouseButton::Left, .down = false});
    frame();
    EXPECT_FALSE(actionReleased(m_input, m_fire)) << "the trigger still holds it";
    EXPECT_TRUE(actionDown(m_input, m_fire));
    push(GamepadAxis::RightTrigger, 0.0F);
    frame();
    EXPECT_TRUE(actionReleased(m_input, m_fire));
    EXPECT_FALSE(actionDown(m_input, m_fire));

    // A tap within one frame has both edges.
    m_input.submit(MouseButtonInput{.button = MouseButton::Left, .down = true});
    m_input.submit(MouseButtonInput{.button = MouseButton::Left, .down = false});
    frame();
    EXPECT_TRUE(actionPressed(m_input, m_fire));
    EXPECT_TRUE(actionReleased(m_input, m_fire));
}

// #345 T6: the strength is the strongest control's, starts at the dead zone's edge and reaches 1.
TEST_F(InputActionsTest, DeadZoneAndStrength)
{
    connect(c_pad);
    push(GamepadAxis::RightTrigger, 0.15F);
    frame();
    EXPECT_FLOAT_EQ(actionStrength(m_input, m_fire), 0.0F) << "within the dead zone of 0.2";
    push(GamepadAxis::RightTrigger, 0.6F);
    frame();
    EXPECT_FLOAT_EQ(actionStrength(m_input, m_fire), 0.5F) << "half way between 0.2 and 1";
    m_input.submit(MouseButtonInput{.button = MouseButton::Left, .down = true});
    frame();
    EXPECT_FLOAT_EQ(actionStrength(m_input, m_fire), 1.0F) << "a button is all the way";
}

// #345 T7: the player's controls replace the game's until they're reset; the revision says when to save.
TEST_F(InputActionsTest, RebindAndReset)
{
    InputActions actions{{m_fire, {.name = "Jump", .controls = {controlOf(Key::Space)}}}};
    ASSERT_NE(actions.find("fire"), nullptr) << "names ignore case";
    EXPECT_EQ(actions.find("Run"), nullptr);
    const std::uint64_t before = actions.revision();
    ASSERT_TRUE(actions.setControls("Fire", {controlOf(Key::F)}));
    EXPECT_GT(actions.revision(), before);
    EXPECT_TRUE(actions.isChanged("Fire"));
    EXPECT_FALSE(actions.isChanged("Jump"));
    m_input.submit(KeyInput{.key = Key::F, .down = true});
    frame();
    EXPECT_TRUE(actionDown(m_input, *actions.find("Fire")));

    const std::uint64_t same = actions.revision();
    ASSERT_TRUE(actions.setControls("Fire", {controlOf(Key::F)}));
    EXPECT_EQ(actions.revision(), same) << "nothing changed";
    EXPECT_FALSE(actions.setControls("Run", {}));
    EXPECT_FALSE(actions.setControls("Fire", {InputControl{}})) << "not a control";
    EXPECT_FALSE(actions.setControls("Fire", std::vector(c_maxActionControls + 1, controlOf(Key::F))));

    ASSERT_TRUE(actions.resetControls("Fire"));
    EXPECT_FALSE(actions.isChanged("Fire"));
    EXPECT_EQ(actions.find("Fire")->controls, m_fire.controls);
    ASSERT_TRUE(actions.setControls("Jump", {}));
    actions.resetControls();
    EXPECT_FALSE(actions.isChanged("Jump"));
}

// What a project may call its actions, and the ready-made ones pass their own check.
TEST(InputActions, ChecksNamesAndDeadZones)
{
    EXPECT_TRUE(checkActionName("Fire_2"));
    EXPECT_FALSE(checkActionName(""));
    EXPECT_FALSE(checkActionName("2nd"));
    EXPECT_FALSE(checkActionName("Fire gun"));
    EXPECT_FALSE(checkActionName("space")) << "a key's name";
    EXPECT_TRUE(checkActions(commonActions())) << checkActions(commonActions()).error().message;
    EXPECT_FALSE(checkActions(std::vector<InputAction>{{.name = "Fire"}, {.name = "FIRE"}}));
    EXPECT_FALSE(checkActions(std::vector<InputAction>{{.name = "Fire", .deadZone = 1.0F}}));
    EXPECT_FALSE(
        checkActions(std::vector<InputAction>{{.name = "Fire", .deadZone = std::numeric_limits<float>::quiet_NaN()}}));
}
