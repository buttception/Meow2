/// @file
/// @brief InputActions (InputActions.h).

#include "Meow2/Platform/Input/InputActions.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace Meow2::Input
{
namespace
{
constexpr std::size_t c_maxNameLength = 64;

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool sameName(std::string_view a, std::string_view b)
{
    return std::ranges::equal(a, b, {}, lower, lower);
}

/// @brief Checks an action's list of controls.
Result<void> checkControls(std::string_view name, std::span<const InputControl> controls)
{
    if (controls.size() > c_maxActionControls)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} has {} controls; at most {}", name, controls.size(), c_maxActionControls));
    }
    if (std::ranges::any_of(controls, [](InputControl control) { return controlName(control).empty(); }))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} has a control that doesn't exist", name));
    }
    return {};
}
} // namespace

Result<void> checkActionName(std::string_view name)
{
    const auto letter = [](char c)
    {
        return lower(c) >= 'a' && lower(c) <= 'z';
    };
    const bool valid =
        !name.empty() && name.size() <= c_maxNameLength && letter(name.front()) &&
        std::ranges::all_of(name, [letter](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '_'; });
    if (!valid)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' can't be an action's name: a letter, then letters, digits and _ (at most {})",
                                name, c_maxNameLength));
    }
    if (parseControl(name))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' is the name of a key, mouse or gamepad control; an action needs another", name));
    }
    return {};
}

Result<void> checkActions(std::span<const InputAction> actions)
{
    for (std::size_t i = 0; i < actions.size(); ++i)
    {
        const InputAction& action = actions[i];
        if (Result<void> checked = checkActionName(action.name); !checked)
        {
            return checked;
        }
        // Written so that NaN fails too.
        if (!(action.deadZone >= 0.0F && action.deadZone <= c_maxDeadZone))
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{}'s dead zone must be 0 to {}", action.name, c_maxDeadZone));
        }
        if (Result<void> checked = checkControls(action.name, action.controls); !checked)
        {
            return checked;
        }
        if (std::ranges::any_of(actions.first(i),
                                [&action](const InputAction& other) { return sameName(other.name, action.name); }))
        {
            return fail(ErrorCode::InvalidArgument, std::format("there are two actions named {}", action.name));
        }
    }
    return {};
}

std::vector<InputAction> commonActions()
{
    const auto action = [](std::string_view name, std::vector<InputControl> controls)
    {
        return InputAction{.name = std::string{name}, .controls = std::move(controls)};
    };
    return {action("MoveForward", {controlOf(Key::W), controlOf(GamepadAxis::LeftY, false)}),
            action("MoveBack", {controlOf(Key::S), controlOf(GamepadAxis::LeftY, true)}),
            action("MoveLeft", {controlOf(Key::A), controlOf(GamepadAxis::LeftX, false)}),
            action("MoveRight", {controlOf(Key::D), controlOf(GamepadAxis::LeftX, true)}),
            action("LookUp", {controlOf(GamepadAxis::RightY, false)}),
            action("LookDown", {controlOf(GamepadAxis::RightY, true)}),
            action("LookLeft", {controlOf(GamepadAxis::RightX, false)}),
            action("LookRight", {controlOf(GamepadAxis::RightX, true)}),
            action("Jump", {controlOf(Key::Space), controlOf(GamepadButton::South)}),
            action("Fire", {controlOf(MouseButton::Left), controlOf(GamepadAxis::RightTrigger, true)}),
            action("Aim", {controlOf(MouseButton::Right), controlOf(GamepadAxis::LeftTrigger, true)}),
            action("Interact", {controlOf(Key::E), controlOf(GamepadButton::West)}),
            action("Menu", {controlOf(Key::Tab), controlOf(GamepadButton::Start)})};
}

bool actionDown(const InputSystem& input, const InputAction& action, InputStep step)
{
    return std::ranges::any_of(action.controls,
                               [&input, step](InputControl control) { return input.isDown(control, step); });
}

bool actionPressed(const InputSystem& input, const InputAction& action, InputStep step)
{
    bool pressed = false;
    for (const InputControl control : action.controls)
    {
        const bool now = input.wasPressed(control, step);
        if (!now && input.isDown(control, step))
        {
            return false; // held since before: the action was already on
        }
        pressed = pressed || now;
    }
    return pressed;
}

bool actionReleased(const InputSystem& input, const InputAction& action, InputStep step)
{
    bool released = false;
    for (const InputControl control : action.controls)
    {
        const bool now = input.wasReleased(control, step);
        if (!now && input.isDown(control, step))
        {
            return false; // another control still holds it
        }
        released = released || now;
    }
    return released;
}

float actionStrength(const InputSystem& input, const InputAction& action, InputStep step)
{
    float strongest = 0.0F;
    for (const InputControl control : action.controls)
    {
        strongest = std::max(strongest, input.value(control, step));
    }
    // Rescaled past the dead zone, so it rises from 0 instead of jumping to the dead zone's value.
    return std::clamp((strongest - action.deadZone) / (1.0F - action.deadZone), 0.0F, 1.0F);
}

InputActions::InputActions(std::vector<InputAction> actions)
    : m_defaults(std::move(actions))
    , m_current(m_defaults)
{
}

Result<std::size_t> InputActions::indexOf(std::string_view name) const
{
    const auto found =
        std::ranges::find_if(m_current, [name](const InputAction& action) { return sameName(action.name, name); });
    if (found == m_current.end())
    {
        return fail(ErrorCode::NotFound, std::format("there's no action '{}'", name));
    }
    return static_cast<std::size_t>(found - m_current.begin());
}

const InputAction* InputActions::find(std::string_view name) const
{
    const Result<std::size_t> index = indexOf(name);
    return index ? &m_current[*index] : nullptr;
}

Result<void> InputActions::setControls(std::string_view name, std::vector<InputControl> controls)
{
    const Result<std::size_t> index = indexOf(name);
    if (!index)
    {
        return Unexpected<Error>{index.error()};
    }
    if (Result<void> checked = checkControls(name, controls); !checked)
    {
        return checked;
    }
    if (m_current[*index].controls != controls)
    {
        m_current[*index].controls = std::move(controls);
        ++m_revision;
    }
    return {};
}

Result<void> InputActions::resetControls(std::string_view name)
{
    const Result<std::size_t> index = indexOf(name);
    if (!index)
    {
        return Unexpected<Error>{index.error()};
    }
    return setControls(name, m_defaults[*index].controls);
}

void InputActions::resetControls()
{
    if (m_current != m_defaults)
    {
        m_current = m_defaults;
        ++m_revision;
    }
}

bool InputActions::isChanged(std::string_view name) const
{
    const Result<std::size_t> index = indexOf(name);
    return index && m_current[*index].controls != m_defaults[*index].controls;
}
} // namespace Meow2::Input
