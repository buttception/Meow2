/// @file
/// @brief The game UI's input (GameInput.h).

#include "Meow2/Game/GameInput.h"

namespace Meow2::Game
{
GameUi::UiPointerInput uiPointerInput(const Input::InputSystem& input, float pixelRatio, std::uint32_t width,
                                      std::uint32_t height, std::vector<GameUi::UiPointerEdge>& edges)
{
    using Input::MouseButton;
    edges.clear();
    for (const Input::MouseButtonEdge& edge : input.mouseButtonEdges())
    {
        if (edge.button == MouseButton::Left)
        {
            edges.push_back({.x = edge.position.x * pixelRatio, .y = edge.position.y * pixelRatio, .down = edge.down});
        }
    }
    const Input::Vec2 at = input.mousePosition();
    const float x = at.x * pixelRatio;
    const float y = at.y * pixelRatio;
    return {.inside = x >= 0.0F && y >= 0.0F && x < static_cast<float>(width) && y < static_cast<float>(height),
            .x = x,
            .y = y,
            .down = input.isDown(MouseButton::Left),
            .pressed = input.wasPressed(MouseButton::Left),
            .released = input.wasReleased(MouseButton::Left),
            .edges = edges,
            .wheelX = input.wheelDelta().x,
            .wheelY = input.wheelDelta().y};
}

namespace
{
/// @brief Whether either Ctrl key is held.
bool ctrlDown(const Input::InputSystem& input)
{
    return input.isDown(Input::Key::LeftCtrl) || input.isDown(Input::Key::RightCtrl);
}
} // namespace

bool uiPasteRequested(const Input::InputSystem& input)
{
    return ctrlDown(input) && input.wasPressed(Input::Key::V);
}

GameUi::UiNavigationInput uiNavigationInput(const Input::InputSystem& input, std::string_view clipboard)
{
    using Input::GamepadButton;
    using Input::Key;
    bool left = input.wasPressed(Key::Left);
    bool right = input.wasPressed(Key::Right);
    bool up = input.wasPressed(Key::Up);
    bool down = input.wasPressed(Key::Down);
    bool submit = input.wasPressed(Key::Return) || input.wasPressed(Key::KeypadEnter);
    bool cancel = input.wasPressed(Key::Escape);
    for (const Input::GamepadId pad : input.connectedGamepads())
    {
        left = left || input.wasPressed(pad, GamepadButton::DpadLeft);
        right = right || input.wasPressed(pad, GamepadButton::DpadRight);
        up = up || input.wasPressed(pad, GamepadButton::DpadUp);
        down = down || input.wasPressed(pad, GamepadButton::DpadDown);
        submit = submit || input.wasPressed(pad, GamepadButton::South);
        cancel = cancel || input.wasPressed(pad, GamepadButton::East);
    }
    const bool ctrl = ctrlDown(input);
    const bool paste = uiPasteRequested(input);
    // Typed characters come from the text input events, so Ctrl+letter shortcuts (which type nothing) don't add text.
    return {.moveX = (right ? 1 : 0) - (left ? 1 : 0),
            .moveY = (up ? 1 : 0) - (down ? 1 : 0),
            .submit = submit,
            .cancel = cancel,
            .text = input.typedText(),
            .backspace = input.wasPressed(Key::Backspace),
            .deleteKey = input.wasPressed(Key::Delete),
            .home = input.wasPressed(Key::Home),
            .end = input.wasPressed(Key::End),
            .shift = input.isDown(Key::LeftShift) || input.isDown(Key::RightShift),
            .word = ctrl,
            .selectAll = ctrl && input.wasPressed(Key::A),
            .copy = ctrl && input.wasPressed(Key::C),
            .cut = ctrl && input.wasPressed(Key::X),
            .paste = paste,
            .clipboard = paste ? clipboard : std::string_view{}};
}
} // namespace Meow2::Game
