/// @file
/// @brief InputControls (InputControls.h): the table of names.

#include "Meow2/Platform/Input/InputControls.h"

#include <algorithm>
#include <array>
#include <format>

namespace Meow2::Input
{
namespace
{
/// @brief Every control's name: keys as in Key; the mouse; the gamepad with "Pad" in front, so its Left and Back
///        aren't taken for keys.
constexpr std::array c_controls{
    NamedControl{"A", controlOf(Key::A)},
    NamedControl{"B", controlOf(Key::B)},
    NamedControl{"C", controlOf(Key::C)},
    NamedControl{"D", controlOf(Key::D)},
    NamedControl{"E", controlOf(Key::E)},
    NamedControl{"F", controlOf(Key::F)},
    NamedControl{"G", controlOf(Key::G)},
    NamedControl{"H", controlOf(Key::H)},
    NamedControl{"I", controlOf(Key::I)},
    NamedControl{"J", controlOf(Key::J)},
    NamedControl{"K", controlOf(Key::K)},
    NamedControl{"L", controlOf(Key::L)},
    NamedControl{"M", controlOf(Key::M)},
    NamedControl{"N", controlOf(Key::N)},
    NamedControl{"O", controlOf(Key::O)},
    NamedControl{"P", controlOf(Key::P)},
    NamedControl{"Q", controlOf(Key::Q)},
    NamedControl{"R", controlOf(Key::R)},
    NamedControl{"S", controlOf(Key::S)},
    NamedControl{"T", controlOf(Key::T)},
    NamedControl{"U", controlOf(Key::U)},
    NamedControl{"V", controlOf(Key::V)},
    NamedControl{"W", controlOf(Key::W)},
    NamedControl{"X", controlOf(Key::X)},
    NamedControl{"Y", controlOf(Key::Y)},
    NamedControl{"Z", controlOf(Key::Z)},
    NamedControl{"Num1", controlOf(Key::Num1)},
    NamedControl{"Num2", controlOf(Key::Num2)},
    NamedControl{"Num3", controlOf(Key::Num3)},
    NamedControl{"Num4", controlOf(Key::Num4)},
    NamedControl{"Num5", controlOf(Key::Num5)},
    NamedControl{"Num6", controlOf(Key::Num6)},
    NamedControl{"Num7", controlOf(Key::Num7)},
    NamedControl{"Num8", controlOf(Key::Num8)},
    NamedControl{"Num9", controlOf(Key::Num9)},
    NamedControl{"Num0", controlOf(Key::Num0)},
    NamedControl{"Return", controlOf(Key::Return)},
    NamedControl{"Escape", controlOf(Key::Escape)},
    NamedControl{"Backspace", controlOf(Key::Backspace)},
    NamedControl{"Tab", controlOf(Key::Tab)},
    NamedControl{"Space", controlOf(Key::Space)},
    NamedControl{"Minus", controlOf(Key::Minus)},
    NamedControl{"Equals", controlOf(Key::Equals)},
    NamedControl{"LeftBracket", controlOf(Key::LeftBracket)},
    NamedControl{"RightBracket", controlOf(Key::RightBracket)},
    NamedControl{"Backslash", controlOf(Key::Backslash)},
    NamedControl{"Semicolon", controlOf(Key::Semicolon)},
    NamedControl{"Apostrophe", controlOf(Key::Apostrophe)},
    NamedControl{"Grave", controlOf(Key::Grave)},
    NamedControl{"Comma", controlOf(Key::Comma)},
    NamedControl{"Period", controlOf(Key::Period)},
    NamedControl{"Slash", controlOf(Key::Slash)},
    NamedControl{"CapsLock", controlOf(Key::CapsLock)},
    NamedControl{"F1", controlOf(Key::F1)},
    NamedControl{"F2", controlOf(Key::F2)},
    NamedControl{"F3", controlOf(Key::F3)},
    NamedControl{"F4", controlOf(Key::F4)},
    NamedControl{"F5", controlOf(Key::F5)},
    NamedControl{"F6", controlOf(Key::F6)},
    NamedControl{"F7", controlOf(Key::F7)},
    NamedControl{"F8", controlOf(Key::F8)},
    NamedControl{"F9", controlOf(Key::F9)},
    NamedControl{"F10", controlOf(Key::F10)},
    NamedControl{"F11", controlOf(Key::F11)},
    NamedControl{"F12", controlOf(Key::F12)},
    NamedControl{"PrintScreen", controlOf(Key::PrintScreen)},
    NamedControl{"ScrollLock", controlOf(Key::ScrollLock)},
    NamedControl{"Pause", controlOf(Key::Pause)},
    NamedControl{"Insert", controlOf(Key::Insert)},
    NamedControl{"Home", controlOf(Key::Home)},
    NamedControl{"PageUp", controlOf(Key::PageUp)},
    NamedControl{"Delete", controlOf(Key::Delete)},
    NamedControl{"End", controlOf(Key::End)},
    NamedControl{"PageDown", controlOf(Key::PageDown)},
    NamedControl{"Right", controlOf(Key::Right)},
    NamedControl{"Left", controlOf(Key::Left)},
    NamedControl{"Down", controlOf(Key::Down)},
    NamedControl{"Up", controlOf(Key::Up)},
    NamedControl{"NumLock", controlOf(Key::NumLock)},
    NamedControl{"KeypadDivide", controlOf(Key::KeypadDivide)},
    NamedControl{"KeypadMultiply", controlOf(Key::KeypadMultiply)},
    NamedControl{"KeypadMinus", controlOf(Key::KeypadMinus)},
    NamedControl{"KeypadPlus", controlOf(Key::KeypadPlus)},
    NamedControl{"KeypadEnter", controlOf(Key::KeypadEnter)},
    NamedControl{"Keypad1", controlOf(Key::Keypad1)},
    NamedControl{"Keypad2", controlOf(Key::Keypad2)},
    NamedControl{"Keypad3", controlOf(Key::Keypad3)},
    NamedControl{"Keypad4", controlOf(Key::Keypad4)},
    NamedControl{"Keypad5", controlOf(Key::Keypad5)},
    NamedControl{"Keypad6", controlOf(Key::Keypad6)},
    NamedControl{"Keypad7", controlOf(Key::Keypad7)},
    NamedControl{"Keypad8", controlOf(Key::Keypad8)},
    NamedControl{"Keypad9", controlOf(Key::Keypad9)},
    NamedControl{"Keypad0", controlOf(Key::Keypad0)},
    NamedControl{"KeypadPeriod", controlOf(Key::KeypadPeriod)},
    NamedControl{"NonUsBackslash", controlOf(Key::NonUsBackslash)},
    NamedControl{"Application", controlOf(Key::Application)},
    NamedControl{"LeftCtrl", controlOf(Key::LeftCtrl)},
    NamedControl{"LeftShift", controlOf(Key::LeftShift)},
    NamedControl{"LeftAlt", controlOf(Key::LeftAlt)},
    NamedControl{"LeftGui", controlOf(Key::LeftGui)},
    NamedControl{"RightCtrl", controlOf(Key::RightCtrl)},
    NamedControl{"RightShift", controlOf(Key::RightShift)},
    NamedControl{"RightAlt", controlOf(Key::RightAlt)},
    NamedControl{"RightGui", controlOf(Key::RightGui)},
    NamedControl{"MouseLeft", controlOf(MouseButton::Left)},
    NamedControl{"MouseMiddle", controlOf(MouseButton::Middle)},
    NamedControl{"MouseRight", controlOf(MouseButton::Right)},
    NamedControl{"MouseX1", controlOf(MouseButton::X1)},
    NamedControl{"MouseX2", controlOf(MouseButton::X2)},
    NamedControl{"WheelUp", controlOf(WheelDirection::Up)},
    NamedControl{"WheelDown", controlOf(WheelDirection::Down)},
    NamedControl{"PadSouth", controlOf(GamepadButton::South)},
    NamedControl{"PadEast", controlOf(GamepadButton::East)},
    NamedControl{"PadWest", controlOf(GamepadButton::West)},
    NamedControl{"PadNorth", controlOf(GamepadButton::North)},
    NamedControl{"PadBack", controlOf(GamepadButton::Back)},
    NamedControl{"PadGuide", controlOf(GamepadButton::Guide)},
    NamedControl{"PadStart", controlOf(GamepadButton::Start)},
    NamedControl{"PadLeftStickPress", controlOf(GamepadButton::LeftStick)},
    NamedControl{"PadRightStickPress", controlOf(GamepadButton::RightStick)},
    NamedControl{"PadLeftShoulder", controlOf(GamepadButton::LeftShoulder)},
    NamedControl{"PadRightShoulder", controlOf(GamepadButton::RightShoulder)},
    NamedControl{"PadDpadUp", controlOf(GamepadButton::DpadUp)},
    NamedControl{"PadDpadDown", controlOf(GamepadButton::DpadDown)},
    NamedControl{"PadDpadLeft", controlOf(GamepadButton::DpadLeft)},
    NamedControl{"PadDpadRight", controlOf(GamepadButton::DpadRight)},
    NamedControl{"PadLeftStickLeft", controlOf(GamepadAxis::LeftX, false)},
    NamedControl{"PadLeftStickRight", controlOf(GamepadAxis::LeftX, true)},
    NamedControl{"PadLeftStickUp", controlOf(GamepadAxis::LeftY, false)},
    NamedControl{"PadLeftStickDown", controlOf(GamepadAxis::LeftY, true)},
    NamedControl{"PadRightStickLeft", controlOf(GamepadAxis::RightX, false)},
    NamedControl{"PadRightStickRight", controlOf(GamepadAxis::RightX, true)},
    NamedControl{"PadRightStickUp", controlOf(GamepadAxis::RightY, false)},
    NamedControl{"PadRightStickDown", controlOf(GamepadAxis::RightY, true)},
    NamedControl{"PadLeftTrigger", controlOf(GamepadAxis::LeftTrigger, true)},
    NamedControl{"PadRightTrigger", controlOf(GamepadAxis::RightTrigger, true)},
};

/// @brief Whether two names are the same, ignoring case (the table is ASCII).
bool sameName(std::string_view a, std::string_view b)
{
    const auto lower = [](char c)
    {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    return std::ranges::equal(a, b, {}, lower, lower);
}
} // namespace

std::span<const NamedControl> namedControls()
{
    return c_controls;
}

std::optional<InputControl> parseControl(std::string_view name)
{
    const auto found =
        std::ranges::find_if(c_controls, [name](const NamedControl& entry) { return sameName(entry.name, name); });
    return found != c_controls.end() ? std::optional{found->control} : std::nullopt;
}

std::string_view controlName(InputControl control)
{
    const auto found = std::ranges::find(c_controls, control, &NamedControl::control);
    return found != c_controls.end() ? found->name : std::string_view{};
}

Result<std::vector<InputControl>> parseControls(std::span<const std::string> names)
{
    std::vector<InputControl> controls;
    for (const std::string& name : names)
    {
        const std::optional<InputControl> control = parseControl(name);
        if (!control)
        {
            return fail(ErrorCode::NotFound, std::format("there's no key, mouse or gamepad control '{}'", name));
        }
        if (std::ranges::find(controls, *control) == controls.end())
        {
            controls.push_back(*control);
        }
    }
    return controls;
}

std::vector<std::string> controlNames(std::span<const InputControl> controls)
{
    std::vector<std::string> names;
    names.reserve(controls.size());
    for (const InputControl control : controls)
    {
        names.emplace_back(controlName(control));
    }
    return names;
}
} // namespace Meow2::Input
