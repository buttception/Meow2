#pragma once

/// @file
/// @brief InputControl: anything a player can press or push (a key, a mouse button, a gamepad trigger, a stick
///        direction) as one value with one name, so controls can be listed, saved and changed by the player.
/// @see docs/wiki/Input.md

#include <Meow2/Core/Result.h>
#include <Meow2/Platform/Input/InputTypes.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Input
{
/// @brief What an InputControl is.
enum class ControlKind : std::uint8_t
{
    None,          ///< Nothing; never pressed.
    Key,           ///< A key; `code` is the Key.
    MouseButton,   ///< A mouse button; `code` is the MouseButton.
    Wheel,         ///< A turn of the mouse wheel; `code` is the WheelDirection.
    GamepadButton, ///< A gamepad button of any connected gamepad; `code` is the GamepadButton.
    GamepadAxis,   ///< A stick pushed one way, or a trigger; `code` is GamepadAxis × 2, + 1 for the positive way.
};

/// @brief The way the mouse wheel turned.
enum class WheelDirection : std::uint8_t
{
    Up,   ///< Away from the user.
    Down, ///< Towards the user.
};

/// @brief Number of WheelDirection values.
inline constexpr std::size_t c_wheelDirectionCount = 2;

/// @brief Number of `code` values for ControlKind::GamepadAxis: every axis, both ways.
inline constexpr std::size_t c_halfAxisCount = c_gamepadAxisCount * 2;

/// @brief One thing a player can press or push. Plain data; made by controlOf() or parseControl().
struct InputControl
{
    ControlKind kind = ControlKind::None; ///< What it is.
    std::uint8_t code = 0;                ///< Which one of that kind; see ControlKind.

    friend bool operator==(const InputControl&, const InputControl&) = default; ///< The same control.
};

/// @brief A control and its name. Plain data.
struct NamedControl
{
    std::string_view name{}; ///< E.g. `W`, `MouseLeft`, `WheelUp`, `PadSouth`, `PadRightTrigger`, `PadLeftStickUp`.
    InputControl control{};  ///< The control.
};

/// @brief A key as a control.
/// @param key The key.
/// @return The control.
[[nodiscard]] constexpr InputControl controlOf(Key key)
{
    return {.kind = ControlKind::Key, .code = static_cast<std::uint8_t>(key)};
}

/// @brief A mouse button as a control.
/// @param button The button.
/// @return The control.
[[nodiscard]] constexpr InputControl controlOf(MouseButton button)
{
    return {.kind = ControlKind::MouseButton, .code = static_cast<std::uint8_t>(button)};
}

/// @brief A turn of the wheel as a control.
/// @param direction Which way.
/// @return The control.
[[nodiscard]] constexpr InputControl controlOf(WheelDirection direction)
{
    return {.kind = ControlKind::Wheel, .code = static_cast<std::uint8_t>(direction)};
}

/// @brief A gamepad button as a control.
/// @param button The button.
/// @return The control.
[[nodiscard]] constexpr InputControl controlOf(GamepadButton button)
{
    return {.kind = ControlKind::GamepadButton, .code = static_cast<std::uint8_t>(button)};
}

/// @brief A gamepad axis pushed one way as a control.
/// @param axis     The axis.
/// @param positive Right or down for a stick (true), left or up (false); a trigger only has the positive way.
/// @return The control.
[[nodiscard]] constexpr InputControl controlOf(GamepadAxis axis, bool positive)
{
    return {.kind = ControlKind::GamepadAxis,
            .code = static_cast<std::uint8_t>(static_cast<std::uint8_t>(axis) * 2 + (positive ? 1 : 0))};
}

/// @brief Every control with a name: the keys, then the mouse, then the gamepad.
/// @return The list; it never changes.
[[nodiscard]] std::span<const NamedControl> namedControls();

/// @brief Finds a control by its name.
/// @param name The name; upper and lower case are the same.
/// @return The control, or nothing for an unknown name.
[[nodiscard]] std::optional<InputControl> parseControl(std::string_view name);

/// @brief A control's name.
/// @param control The control.
/// @return Its name; empty for one without a name.
[[nodiscard]] std::string_view controlName(InputControl control);

/// @brief Finds several controls by their names.
/// @param names The names.
/// @return The controls in the same order, each once; NotFound naming the first unknown one.
[[nodiscard]] Result<std::vector<InputControl>> parseControls(std::span<const std::string> names);

/// @brief The names of several controls.
/// @param controls The controls.
/// @return Their names in the same order.
[[nodiscard]] std::vector<std::string> controlNames(std::span<const InputControl> controls);
} // namespace Meow2::Input
