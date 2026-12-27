/// @file
/// @brief InputSystem (InputSystem.h). Backend-independent: sources translate SDL/Qt input before submit().

#include "Meow2/Platform/Input/InputSystem.h"

#include "Meow2/Core/Profiling/Profile.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace Meow2::Input
{
namespace
{
template <class... Ts>
struct Overloaded : Ts...
{
    using Ts::operator()...;
};

template <class E>
constexpr std::size_t indexOf(E value)
{
    return static_cast<std::size_t>(static_cast<std::underlying_type_t<E>>(value));
}

/// @brief Where a stick or trigger starts to count as pressed, and where it stops: apart, so a value wavering around
///        one of them doesn't press again and again.
constexpr float c_axisPress = 0.5F;
constexpr float c_axisRelease = 0.4F;
/// @brief How far the mouse moves in a frame, in desktop units, before it counts as used: a bumped desk doesn't.
constexpr float c_mouseUsed = 4.0F;

/// @brief An axis pushed one way: 0..1, 0 for the other way.
float halfAxis(float value, bool positive)
{
    return std::clamp(positive ? value : -value, 0.0F, 1.0F);
}

/// @brief Marks everything that's down as released.
template <class Set>
void releaseInto(const Set& from, Set& into)
{
    into.released |= from.down | from.released;
    into.fixedPressed |= from.fixedPressed;
    into.fixedReleased |= from.down | from.fixedReleased;
}
} // namespace

template <std::size_t N>
void InputSystem::ButtonSet<N>::set(std::size_t index, bool isDown)
{
    if (index >= N || down.test(index) == isDown)
    {
        return; // unknown key, or no change (e.g. a release for a key we never saw go down)
    }
    down.set(index, isDown);
    (isDown ? pressed : released).set(index);
    (isDown ? fixedPressed : fixedReleased).set(index);
}

template <std::size_t N>
void InputSystem::ButtonSet<N>::clearFrameEdges()
{
    pressed.reset();
    released.reset();
}

template <std::size_t N>
void InputSystem::ButtonSet<N>::clearFixedEdges()
{
    fixedPressed.reset();
    fixedReleased.reset();
}

InputSystem::InputSystem(Events::EventBus& events)
    : m_events(events)
{
}

void InputSystem::submit(InputEvent event)
{
    m_queue.push_back(std::move(event));
}

void InputSystem::beginFrame()
{
    MEOW2_PROFILE_ZONE();
    m_keys.clearFrameEdges();
    m_mouseButtons.clearFrameEdges();
    m_wheel.clearFrameEdges();
    for (Gamepad& gamepad : m_gamepads)
    {
        gamepad.buttons.clearFrameEdges();
        gamepad.halfAxes.clearFrameEdges();
    }
    m_unplugged.buttons.clearFrameEdges();
    m_unplugged.halfAxes.clearFrameEdges();
    m_mouseDelta = {};
    m_wheelDelta = {};
    m_mouseButtonEdges.clear();
    m_typedText.clear();

    // Swap first: a handler can't run here (events are only enqueued), but this keeps submit() during apply safe.
    std::vector<InputEvent> queue;
    queue.swap(m_queue);
    for (const InputEvent& event : queue)
    {
        apply(event);
    }

    m_fixedMouseDelta = {m_fixedMouseDelta.x + m_mouseDelta.x, m_fixedMouseDelta.y + m_mouseDelta.y};
    m_fixedWheelDelta = {m_fixedWheelDelta.x + m_wheelDelta.x, m_fixedWheelDelta.y + m_wheelDelta.y};
    if (std::abs(m_mouseDelta.x) + std::abs(m_mouseDelta.y) >= c_mouseUsed)
    {
        m_usingGamepad = false;
    }

    // Motion and scroll are summed over the frame and sent once: per-event messages would flood the bus.
    if (m_mouseDelta != Vec2{})
    {
        m_events.enqueue(
            MouseMoved{.x = m_mousePosition.x, .y = m_mousePosition.y, .dx = m_mouseDelta.x, .dy = m_mouseDelta.y});
    }
    if (m_wheelDelta != Vec2{})
    {
        m_events.enqueue(MouseWheelScrolled{.x = m_wheelDelta.x, .y = m_wheelDelta.y});
    }
}

void InputSystem::apply(const InputEvent& event)
{
    std::visit(
        Overloaded{
            [this](const KeyInput& input)
            {
                if (input.repeat)
                {
                    // Not a new press: no edge. A repeat "release" (some sources send release + press pairs) never lets
                    // go of the key either.
                    if (input.down)
                    {
                        m_events.enqueue(KeyPressed{.key = input.key, .repeat = true});
                    }
                    return;
                }
                const std::size_t index = indexOf(input.key);
                if (index >= c_keyCount || m_keys.down.test(index) == input.down)
                {
                    return; // a key outside the HID page, or no change (e.g. a release we never saw go down)
                }
                m_keys.set(index, input.down);
                m_usingGamepad = m_usingGamepad && !input.down;
                if (input.down)
                {
                    m_events.enqueue(KeyPressed{.key = input.key, .repeat = false});
                }
                else
                {
                    m_events.enqueue(KeyReleased{.key = input.key});
                }
            },
            [this](const MouseButtonInput& input)
            {
                const std::size_t index = indexOf(input.button);
                if (index >= c_mouseButtonCount || m_mouseButtons.down.test(index) == input.down)
                {
                    return;
                }
                m_mouseButtons.set(index, input.down);
                m_usingGamepad = m_usingGamepad && !input.down;
                m_mouseButtonEdges.push_back({.button = input.button, .down = input.down, .position = m_mousePosition});
                m_events.enqueue(MouseButtonChanged{
                    .button = input.button, .down = input.down, .x = m_mousePosition.x, .y = m_mousePosition.y});
            },
            [this](const MouseMotionInput& input)
            {
                m_mousePosition = {input.x, input.y};
                m_mouseDelta.x += input.dx;
                m_mouseDelta.y += input.dy;
            },
            [this](const MouseWheelInput& input)
            {
                m_wheelDelta.x += input.x;
                m_wheelDelta.y += input.y;
                if (input.y != 0.0F)
                {
                    // Down and up at once: a turn has no "held", but both edges, like a key tapped within a frame.
                    const std::size_t index = indexOf(input.y > 0.0F ? WheelDirection::Up : WheelDirection::Down);
                    m_wheel.set(index, true);
                    m_wheel.set(index, false);
                    m_usingGamepad = false;
                }
            },
            [this](const TextInput& input)
            {
                m_typedText += input.text;
                m_events.enqueue(TextEntered{.text = input.text});
            },
            [this](const GamepadConnection& input)
            {
                if (input.connected)
                {
                    if (findGamepad(input.gamepad) == nullptr)
                    {
                        m_gamepads.push_back({.id = input.gamepad});
                        m_gamepadIds.push_back(input.gamepad);
                        m_events.enqueue(GamepadConnected{.gamepad = input.gamepad, .name = input.name});
                    }
                    return;
                }
                if (const Gamepad* gone = findGamepad(input.gamepad); gone != nullptr)
                {
                    // What was held is let go: a script waiting for the release would fire forever.
                    releaseInto(gone->buttons, m_unplugged.buttons);
                    releaseInto(gone->halfAxes, m_unplugged.halfAxes);
                    if (m_lastGamepad == input.gamepad)
                    {
                        m_lastGamepad = 0;
                        m_usingGamepad = false;
                    }
                    std::erase_if(m_gamepads, [&input](const Gamepad& pad) { return pad.id == input.gamepad; });
                    std::erase(m_gamepadIds, input.gamepad);
                    m_events.enqueue(GamepadDisconnected{.gamepad = input.gamepad});
                }
            },
            [this](const GamepadButtonInput& input)
            {
                Gamepad* gamepad = findGamepad(input.gamepad);
                const std::size_t index = indexOf(input.button);
                if (gamepad == nullptr || index >= c_gamepadButtonCount ||
                    gamepad->buttons.down.test(index) == input.down)
                {
                    return; // input for a gamepad that isn't connected (yet), or no change
                }
                gamepad->buttons.set(index, input.down);
                if (input.down)
                {
                    useGamepad(input.gamepad);
                }
                m_events.enqueue(
                    GamepadButtonChanged{.gamepad = input.gamepad, .button = input.button, .down = input.down});
            },
            [this](const GamepadAxisInput& input)
            {
                Gamepad* gamepad = findGamepad(input.gamepad);
                const std::size_t index = indexOf(input.axis);
                if (gamepad != nullptr && index < c_gamepadAxisCount)
                {
                    gamepad->axes[index] = input.value;
                    for (const bool positive : {false, true})
                    {
                        const std::size_t half = index * 2 + (positive ? 1 : 0);
                        const float pushed = halfAxis(input.value, positive);
                        const bool wasDown = gamepad->halfAxes.down.test(half);
                        const bool down = pushed >= (wasDown ? c_axisRelease : c_axisPress);
                        gamepad->halfAxes.set(half, down);
                        if (down && !wasDown)
                        {
                            useGamepad(input.gamepad);
                        }
                    }
                }
            },
        },
        event);
}

void InputSystem::endFixedStep()
{
    m_keys.clearFixedEdges();
    m_mouseButtons.clearFixedEdges();
    m_wheel.clearFixedEdges();
    for (Gamepad& gamepad : m_gamepads)
    {
        gamepad.buttons.clearFixedEdges();
        gamepad.halfAxes.clearFixedEdges();
    }
    m_unplugged.buttons.clearFixedEdges();
    m_unplugged.halfAxes.clearFixedEdges();
    m_fixedMouseDelta = {};
    m_fixedWheelDelta = {};
}

void InputSystem::releaseAll()
{
    for (std::size_t i = 0; i < c_keyCount; ++i)
    {
        if (m_keys.down.test(i))
        {
            submit(KeyInput{.key = static_cast<Key>(i), .down = false});
        }
    }
    for (std::size_t i = 0; i < c_mouseButtonCount; ++i)
    {
        if (m_mouseButtons.down.test(i))
        {
            submit(MouseButtonInput{.button = static_cast<MouseButton>(i), .down = false});
        }
    }
}

bool InputSystem::isDown(Key key) const
{
    return indexOf(key) < c_keyCount && m_keys.down.test(indexOf(key));
}

bool InputSystem::wasPressed(Key key) const
{
    return indexOf(key) < c_keyCount && m_keys.pressed.test(indexOf(key));
}

bool InputSystem::wasReleased(Key key) const
{
    return indexOf(key) < c_keyCount && m_keys.released.test(indexOf(key));
}

bool InputSystem::fixedWasPressed(Key key) const
{
    return indexOf(key) < c_keyCount && m_keys.fixedPressed.test(indexOf(key));
}

bool InputSystem::fixedWasReleased(Key key) const
{
    return indexOf(key) < c_keyCount && m_keys.fixedReleased.test(indexOf(key));
}

bool InputSystem::isDown(MouseButton button) const
{
    return indexOf(button) < c_mouseButtonCount && m_mouseButtons.down.test(indexOf(button));
}

bool InputSystem::wasPressed(MouseButton button) const
{
    return indexOf(button) < c_mouseButtonCount && m_mouseButtons.pressed.test(indexOf(button));
}

bool InputSystem::wasReleased(MouseButton button) const
{
    return indexOf(button) < c_mouseButtonCount && m_mouseButtons.released.test(indexOf(button));
}

bool InputSystem::fixedWasPressed(MouseButton button) const
{
    return indexOf(button) < c_mouseButtonCount && m_mouseButtons.fixedPressed.test(indexOf(button));
}

Vec2 InputSystem::mousePosition() const
{
    return m_mousePosition;
}

Vec2 InputSystem::mouseDelta() const
{
    return m_mouseDelta;
}

Vec2 InputSystem::wheelDelta() const
{
    return m_wheelDelta;
}

std::span<const GamepadId> InputSystem::connectedGamepads() const
{
    return m_gamepadIds;
}

bool InputSystem::isDown(GamepadId gamepad, GamepadButton button) const
{
    const Gamepad* pad = findGamepad(gamepad);
    return pad != nullptr && indexOf(button) < c_gamepadButtonCount && pad->buttons.down.test(indexOf(button));
}

bool InputSystem::wasPressed(GamepadId gamepad, GamepadButton button) const
{
    const Gamepad* pad = findGamepad(gamepad);
    return pad != nullptr && indexOf(button) < c_gamepadButtonCount && pad->buttons.pressed.test(indexOf(button));
}

bool InputSystem::fixedWasPressed(GamepadId gamepad, GamepadButton button) const
{
    const Gamepad* pad = findGamepad(gamepad);
    return pad != nullptr && indexOf(button) < c_gamepadButtonCount && pad->buttons.fixedPressed.test(indexOf(button));
}

float InputSystem::axis(GamepadId gamepad, GamepadAxis axis) const
{
    const Gamepad* pad = findGamepad(gamepad);
    return pad != nullptr && indexOf(axis) < c_gamepadAxisCount ? pad->axes[indexOf(axis)] : 0.0F;
}

template <class Use>
void InputSystem::forEachSet(InputControl control, const Use& use) const
{
    const std::size_t index = control.code;
    switch (control.kind)
    {
        case ControlKind::None:
            break;
        case ControlKind::Key:
            use(m_keys, index);
            break;
        case ControlKind::MouseButton:
            use(m_mouseButtons, index);
            break;
        case ControlKind::Wheel:
            use(m_wheel, index);
            break;
        case ControlKind::GamepadButton:
            for (const Gamepad& gamepad : m_gamepads)
            {
                use(gamepad.buttons, index);
            }
            use(m_unplugged.buttons, index);
            break;
        case ControlKind::GamepadAxis:
            for (const Gamepad& gamepad : m_gamepads)
            {
                use(gamepad.halfAxes, index);
            }
            use(m_unplugged.halfAxes, index);
            break;
    }
}

bool InputSystem::isDown(InputControl control, InputStep step) const
{
    if (control.kind == ControlKind::Wheel)
    {
        return wasPressed(control, step);
    }
    bool found = false;
    forEachSet(control, [&found](const auto& set, std::size_t index)
               { found = found || (index < set.down.size() && set.down.test(index)); });
    return found;
}

bool InputSystem::wasPressed(InputControl control, InputStep step) const
{
    bool found = false;
    forEachSet(control,
               [&found, step](const auto& set, std::size_t index)
               {
                   const auto& edges = step == InputStep::Fixed ? set.fixedPressed : set.pressed;
                   found = found || (index < edges.size() && edges.test(index));
               });
    return found;
}

bool InputSystem::wasReleased(InputControl control, InputStep step) const
{
    bool found = false;
    forEachSet(control,
               [&found, step](const auto& set, std::size_t index)
               {
                   const auto& edges = step == InputStep::Fixed ? set.fixedReleased : set.released;
                   found = found || (index < edges.size() && edges.test(index));
               });
    return found;
}

float InputSystem::value(InputControl control, InputStep step) const
{
    if (control.kind != ControlKind::GamepadAxis)
    {
        return isDown(control, step) ? 1.0F : 0.0F;
    }
    float furthest = 0.0F;
    const std::size_t index = control.code / 2U;
    for (const Gamepad& gamepad : m_gamepads)
    {
        if (index < gamepad.axes.size())
        {
            furthest = std::max(furthest, halfAxis(gamepad.axes[index], control.code % 2U == 1U));
        }
    }
    return furthest;
}

std::optional<InputControl> InputSystem::pressedControl() const
{
    for (const NamedControl& entry : namedControls())
    {
        if (wasPressed(entry.control))
        {
            return entry.control;
        }
    }
    return std::nullopt;
}

Vec2 InputSystem::mouseDelta(InputStep step) const
{
    return step == InputStep::Fixed ? m_fixedMouseDelta : m_mouseDelta;
}

Vec2 InputSystem::wheelDelta(InputStep step) const
{
    return step == InputStep::Fixed ? m_fixedWheelDelta : m_wheelDelta;
}

GamepadId InputSystem::lastGamepad() const
{
    if (m_lastGamepad != 0)
    {
        return m_lastGamepad;
    }
    return m_gamepadIds.empty() ? 0 : m_gamepadIds.front();
}

void InputSystem::useGamepad(GamepadId gamepad)
{
    m_lastGamepad = gamepad;
    m_usingGamepad = true;
}

void InputSystem::rumble(float low, float high, float seconds)
{
    const GamepadId gamepad = lastGamepad();
    if (gamepad == 0)
    {
        return;
    }
    // One per gamepad: a newer one replaces it anyway, and an app that never asks for them doesn't pile them up.
    std::erase_if(m_rumbles, [gamepad](const RumbleRequest& request) { return request.gamepad == gamepad; });
    m_rumbles.push_back({.gamepad = gamepad,
                         .low = std::clamp(low, 0.0F, 1.0F),
                         .high = std::clamp(high, 0.0F, 1.0F),
                         .seconds = std::clamp(seconds, 0.0F, c_maxRumbleSeconds)});
}

void InputSystem::stopRumble()
{
    m_rumbles.clear();
    for (const GamepadId gamepad : m_gamepadIds)
    {
        m_rumbles.push_back({.gamepad = gamepad});
    }
}

std::vector<RumbleRequest> InputSystem::takeRumbles()
{
    return std::exchange(m_rumbles, {});
}

InputSystem::Gamepad* InputSystem::findGamepad(GamepadId id)
{
    const auto found = std::ranges::find(m_gamepads, id, &Gamepad::id);
    return found != m_gamepads.end() ? &*found : nullptr;
}

const InputSystem::Gamepad* InputSystem::findGamepad(GamepadId id) const
{
    const auto found = std::ranges::find(m_gamepads, id, &Gamepad::id);
    return found != m_gamepads.end() ? &*found : nullptr;
}
} // namespace Meow2::Input
