#pragma once

/// @file
/// @brief InputCommands: the project's named input actions, edited over commands (`input.*`).

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Platform/Input/InputActions.h>

#include <QString>
#include <vector>

namespace Meow2::Editor
{
class SceneDocument;

/// @brief What InputCommands works with. Plain data; everything must outlive it.
struct InputCommandsDeps
{
    EditorCommandRegistry& commands; ///< Where `input.*` are registered.
    SceneDocument& document;         ///< The project whose actions they are.
    Log::Logger& log;                ///< Receives an undo that couldn't be written.
};

/// @brief The commands on the open project's input actions, kept in its project file:
///
/// | Command | Kind | What it does |
/// |---|---|---|
/// | `input.actions` | query | The actions with their controls and dead zones |
/// | `input.controls` | query | Every control's name |
/// | `input.setAction` | action | Adds an action, or changes one's controls, dead zone or name |
/// | `input.removeAction` | action | Removes an action |
/// | `input.addDefaultActions` | action | Adds the common ones that aren't there yet (moving, looking, Fire, …) |
///
/// Actions can be undone. They're refused while playing: a game reads its actions when it starts, and a change then
/// couldn't be undone (the history is paused).
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class InputCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit InputCommands(const InputCommandsDeps& deps);

    /// @brief Removes its commands.
    ~InputCommands();

    InputCommands(const InputCommands&) = delete;            ///< Not copyable: registers commands.
    InputCommands& operator=(const InputCommands&) = delete; ///< Not copyable.

private:
    /// @brief Writes a new list to the project, with the step that takes it back.
    /// @param actions The whole list; nothing happens when it's what the project has.
    /// @param label   The undo step's label.
    [[nodiscard]] Result<CommandOutcome> change(std::vector<Input::InputAction> actions, QString label);

    InputCommandsDeps m_deps;
    std::vector<QString> m_commandNames; ///< What it registered.
};
} // namespace Meow2::Editor
