#pragma once

/// @file
/// @brief InputDock: the project's input actions and the controls that do them.

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Platform/Input/InputControls.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QString>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;
class QWidget;

namespace Meow2::Editor
{
/// @brief A dock listing the project's input actions ("Fire": left button or right trigger), and editing the selected
///        one: its name, its controls and its dead zone.
///
/// A control is added by picking its name, or by pressing it: "Press a control…" listens for the next key, mouse
/// button, wheel turn, gamepad button, trigger or stick (Escape cancels). It only runs `input.*` commands, so every
/// change can be undone and an agent can do the same. While the game runs the actions can only be looked at.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class InputDock final : public QDockWidget
{
public:
    /// @brief The dock; refresh() fills it.
    /// @param commands Runs the `input.*` commands.
    /// @param input    Tells which gamepad control was pressed while listening (keys and mouse come from Qt).
    /// @param parent   The main window.
    InputDock(EditorCommandRegistry& commands, const Input::InputSystem& input, QWidget* parent = nullptr);

    InputDock(const InputDock&) = delete;            ///< A widget.
    InputDock& operator=(const InputDock&) = delete; ///< A widget.

    /// @brief Shows the project's actions when they changed; looks for them a few times a second, and only while the
    ///        dock can be seen. While listening for a control, checks the gamepads every time.
    /// @param force Look now, whatever the time and visibility (tests).
    void refresh(bool force = false);

    /// @brief Whether it's waiting for the user to press a control.
    /// @return True between the button's click and the control (or Escape).
    [[nodiscard]] bool listening() const
    {
        return m_listening;
    }

protected:
    /// @brief Takes keys, mouse buttons and the wheel on the listening button.
    /// @param watched The button.
    /// @param event   Its event.
    /// @return True when it was taken as the control.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Fills the table from `input.actions`, keeping the selected action.
    void showActions(const QJsonArray& actions);
    /// @brief Shows the selected action in the fields.
    void showSelected();
    /// @brief The selected action's name, or empty.
    [[nodiscard]] QString selected() const;
    /// @brief Runs a command, shows why it failed, and looks at the actions again.
    void run(const QString& command, const QJsonObject& parameters);
    /// @brief Adds a control to the selected action.
    void addControl(const QString& name);
    /// @brief Starts or stops waiting for a control.
    void setListening(bool listening);
    /// @brief The control that was pressed while listening: adds it and stops.
    void take(const Input::InputControl& control);

    EditorCommandRegistry& m_commands;
    const Input::InputSystem& m_input;
    QElapsedTimer m_sinceRefresh;         ///< Time since the last look; invalid before the first.
    QJsonArray m_shown;                   ///< What the table shows.
    QString m_select;                     ///< The action to select at the next show (just added or renamed).
    bool m_listening = false;             ///< Waiting for a control.
    QTableWidget* m_table = nullptr;      ///< Action, controls.
    QPushButton* m_add = nullptr;         ///< Adds an action.
    QPushButton* m_addCommon = nullptr;   ///< Adds the common ones.
    QPushButton* m_remove = nullptr;      ///< Removes the selected one.
    QWidget* m_editor = nullptr;          ///< The selected action's fields.
    QLineEdit* m_name = nullptr;          ///< Its name.
    QListWidget* m_controls = nullptr;    ///< Its controls.
    QComboBox* m_choice = nullptr;        ///< Every control, to add one by name.
    QPushButton* m_listen = nullptr;      ///< Adds one by pressing it.
    QPushButton* m_drop = nullptr;        ///< Removes the selected control.
    QDoubleSpinBox* m_deadZone = nullptr; ///< Its dead zone.
    QLabel* m_message = nullptr;          ///< Why the last change failed.
};
} // namespace Meow2::Editor
