/// @file
/// @brief The game UI's input (GameInput.h).

#include "Meow2/Game/GameInput.h"

#include <format>
#include <string>
#include <utility>

namespace Meow2::Game
{
GameUi::UiPointerInput uiPointerInput(const Input::InputSystem& input, float pixelRatio, std::uint32_t width,
                                      std::uint32_t height, std::vector<GameUi::UiPointerEdge>& edges)
{
    using Input::MouseButton;
    edges.clear();
    if (input.mouseLockWanted())
    {
        return {}; // the mouse is aiming, not pointing: nothing on the screen is under it
    }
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

/// @brief What an action the player hasn't changed says in the settings, where it was changed before.
constexpr std::string_view c_defaultControls = "default";

std::string controlsKey(std::string_view action)
{
    return std::format("controls.{}", action);
}

/// @brief The names in a list with commas, without spaces around them; none for an empty text.
std::vector<std::string> splitNames(std::string_view text)
{
    std::vector<std::string> names;
    while (!text.empty())
    {
        const std::size_t comma = text.find(',');
        const std::string_view part = text.substr(0, comma);
        const std::size_t first = part.find_first_not_of(' ');
        if (first != std::string_view::npos)
        {
            names.emplace_back(part.substr(first, part.find_last_not_of(' ') + 1 - first));
        }
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
    }
    return names;
}
} // namespace

void loadPlayerControls(const Config::Config& config, Input::InputActions& actions, Log::Logger& log)
{
    for (const Input::InputAction& action : actions.actions())
    {
        const std::string key = controlsKey(action.name);
        const std::string text = config.getString(key, c_defaultControls);
        if (text == c_defaultControls)
        {
            continue;
        }
        Result<std::vector<Input::InputControl>> controls = Input::parseControls(splitNames(text));
        const Result<void> set = controls ? actions.setControls(action.name, std::move(*controls))
                                          : Result<void>{Unexpected<Error>{controls.error()}};
        if (!set)
        {
            MEOW2_LOG_WARN(log, "The setting {} is ignored: {}", key, set.error().message);
        }
    }
}

void savePlayerControls(const Input::InputActions& actions, Config::Config& config)
{
    for (const Input::InputAction& action : actions.actions())
    {
        const std::string key = controlsKey(action.name);
        if (actions.isChanged(action.name))
        {
            std::string text;
            for (const std::string& name : Input::controlNames(action.controls))
            {
                text += std::format("{}{}", text.empty() ? "" : ", ", name);
            }
            config.setString(key, text);
        }
        else if (config.contains(key))
        {
            config.setString(key, c_defaultControls);
        }
    }
}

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
