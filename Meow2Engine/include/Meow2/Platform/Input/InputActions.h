#pragma once

/// @file
/// @brief InputActions: a game's named actions ("Fire" = left mouse button or right trigger), with the controls the
///        player chose over the game's own.
///
/// @code
/// Meow2::Input::InputActions actions{project.actions};
/// if (const Meow2::Input::InputAction* fire = actions.find("Fire"); fire && actionPressed(input, *fire)) { shoot(); }
/// static_cast<void>(actions.setControls("Fire", {controlOf(Meow2::Input::Key::F)})); // the player's choice
/// @endcode
/// @see docs/wiki/Input.md

#include <Meow2/Core/Result.h>
#include <Meow2/Platform/Input/InputControls.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Input
{
/// @brief An action's dead zone unless it says otherwise: sticks rest a little off centre.
inline constexpr float c_defaultDeadZone = 0.2F;
/// @brief The largest dead zone: past it a stick would hardly do anything.
inline constexpr float c_maxDeadZone = 0.9F;
/// @brief The most controls one action can have.
inline constexpr std::size_t c_maxActionControls = 16;

/// @brief Something the player does, and the controls that do it. Plain data.
struct InputAction
{
    std::string name{};                   ///< What scripts ask for, e.g. `Fire` (checkActionName()).
    float deadZone = c_defaultDeadZone;   ///< How far a stick or trigger moves before it counts, 0..c_maxDeadZone.
    std::vector<InputControl> controls{}; ///< Any of them does it; empty: nothing does, until the player chooses.

    friend bool operator==(const InputAction&, const InputAction&) = default; ///< Field by field.
};

/// @brief Checks an action's name: a letter, then letters, digits and underscores, at most 64, and not the name of a
///        control (scripts ask for both with the same functions).
/// @param name The name.
/// @return Nothing, or InvalidArgument saying what's wrong.
[[nodiscard]] Result<void> checkActionName(std::string_view name);

/// @brief Checks a game's actions: names, dead zones and controls, and that no name is there twice (upper and lower
///        case are the same).
/// @param actions The actions.
/// @return Nothing, or InvalidArgument naming the first wrong action.
[[nodiscard]] Result<void> checkActions(std::span<const InputAction> actions);

/// @brief The usual actions of a game seen from behind or through the eyes of a character: MoveForward, MoveBack,
///        MoveLeft, MoveRight, LookUp, LookDown, LookLeft, LookRight, Jump, Fire, Aim, Interact and Menu, for keyboard
///        and mouse and for a gamepad (the Look actions only for its right stick: the mouse is read as movement).
/// @return The actions.
[[nodiscard]] std::vector<InputAction> commonActions();

/// @brief Whether an action is held: any of its controls is.
/// @param input  The input state.
/// @param action The action.
/// @param step   Frame, or Fixed in a fixed step (only a turn of the wheel differs).
/// @return `true` while held.
[[nodiscard]] bool actionDown(const InputSystem& input, const InputAction& action, InputStep step = InputStep::Frame);

/// @brief Whether an action started: one of its controls was pressed while no other was held.
/// @param input  The input state.
/// @param action The action.
/// @param step   Frame: in this frame. Fixed: since the last fixed step.
/// @return `true` once per press.
[[nodiscard]] bool actionPressed(const InputSystem& input, const InputAction& action,
                                 InputStep step = InputStep::Frame);

/// @brief Whether an action ended: one of its controls was let go while no other is held.
/// @param input  The input state.
/// @param action The action.
/// @param step   Frame: in this frame. Fixed: since the last fixed step.
/// @return `true` once per release.
[[nodiscard]] bool actionReleased(const InputSystem& input, const InputAction& action,
                                  InputStep step = InputStep::Frame);

/// @brief How far an action is pushed: its strongest control, past the dead zone.
/// @param input  The input state.
/// @param action The action.
/// @param step   Frame, or Fixed in a fixed step (only a turn of the wheel differs).
/// @return 0 (not at all, or within the dead zone) to 1 (a key held, a stick pushed all the way).
[[nodiscard]] float actionStrength(const InputSystem& input, const InputAction& action,
                                   InputStep step = InputStep::Frame);

/// @brief A game's actions, and the player's controls over the game's own.
///
/// It knows no input state: the functions above answer from an InputSystem.
/// @par Thread safety
/// Not thread-safe; main thread only, like the InputSystem.
class InputActions
{
public:
    /// @brief No actions.
    InputActions() = default;

    /// @brief A game's actions with the controls it comes with.
    /// @param actions The actions; the caller has checked them (checkActions()).
    explicit InputActions(std::vector<InputAction> actions);

    /// @brief Every action, with the controls that count now.
    /// @return In the game's order; valid until controls change.
    [[nodiscard]] std::span<const InputAction> actions() const
    {
        return m_current;
    }

    /// @brief Finds an action.
    /// @param name Its name; upper and lower case are the same.
    /// @return The action with the controls that count now, valid until controls change; null for an unknown name.
    [[nodiscard]] const InputAction* find(std::string_view name) const;

    /// @brief Gives an action the controls the player chose.
    /// @param name     The action's name.
    /// @param controls The controls; empty: nothing does it any more.
    /// @return Nothing; NotFound for an unknown action, InvalidArgument for too many controls or one that isn't any.
    [[nodiscard]] Result<void> setControls(std::string_view name, std::vector<InputControl> controls);

    /// @brief Gives an action the game's own controls back.
    /// @param name The action's name.
    /// @return Nothing; NotFound for an unknown action.
    [[nodiscard]] Result<void> resetControls(std::string_view name);

    /// @brief Gives every action the game's own controls back.
    void resetControls();

    /// @brief Whether an action has other controls than the game's own, so they need saving.
    /// @param name The action's name.
    /// @return `true` when they differ; `false` for an unknown action too.
    [[nodiscard]] bool isChanged(std::string_view name) const;

    /// @brief Counts the changes of controls, so the app knows when to save them.
    /// @return Goes up whenever a control changed.
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

private:
    /// @brief An action's place in both lists.
    [[nodiscard]] Result<std::size_t> indexOf(std::string_view name) const;

    std::vector<InputAction> m_defaults; ///< The game's own.
    std::vector<InputAction> m_current;  ///< The same actions with the player's controls.
    std::uint64_t m_revision = 0;        ///< See revision().
};
} // namespace Meow2::Input
