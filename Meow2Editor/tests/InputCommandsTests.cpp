/// @file
/// @brief Tests for the project's input actions in the editor: the `input.*` commands and the Input dock.

#include "Editing/InputCommands.h"
#include "EditorTestRig.h"
#include "Panels/InputDock.h"

#include <Meow2/Packaging/ProjectFile.h>

#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableWidget>
#include <sstream>
#include <string>

namespace
{
using namespace Qt::StringLiterals;

/// @brief The editor's rig with the `input.*` commands.
class InputEditTest : public Meow2::Tests::EditorTest
{
protected:
    /// @brief Runs a command that has to work.
    QJsonObject ok(const QString& command, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> done = m_commands.execute(command, parameters);
        EXPECT_TRUE(done) << command.toStdString() << ": " << (done ? std::string{} : done.error().message);
        return done ? done->toObject() : QJsonObject{};
    }

    /// @brief The project's actions as one line, "Fire=MouseLeft+F Jump=Space".
    [[nodiscard]] std::string actions() const
    {
        std::string text;
        for (const Meow2::Input::InputAction& action : m_document->project().actions)
        {
            text += (text.empty() ? "" : " ") + action.name + "=";
            std::string controls;
            for (const std::string& name : Meow2::Input::controlNames(action.controls))
            {
                controls += (controls.empty() ? "" : "+") + name;
            }
            text += controls;
        }
        return text;
    }

    /// @brief The project file on disk, read back.
    [[nodiscard]] Meow2::Packaging::ProjectFile onDisk() const
    {
        for (const auto& entry : std::filesystem::directory_iterator{m_project})
        {
            if (entry.path().extension() == Meow2::Editor::c_projectExtension)
            {
                std::stringstream text;
                text << std::ifstream{entry.path(), std::ios::binary}.rdbuf();
                return Meow2::Packaging::parseProjectFile(text.str()).value_or(Meow2::Packaging::ProjectFile{});
            }
        }
        return {};
    }

    Meow2::Editor::InputCommands m_inputCommands{{.commands = m_commands, .document = *m_document, .log = m_log}};
};
} // namespace

// #345 T12: actions are added, changed, renamed and removed; every change is in the project file at once, and undone.
TEST_F(InputEditTest, EditUndoSave)
{
    ok(u"input.setAction"_s, {{u"name"_s, u"Fire"_s}, {u"controls"_s, QJsonArray{u"mouseleft"_s, u"F"_s}}});
    ok(u"input.setAction"_s, {{u"name"_s, u"Jump"_s}});
    EXPECT_EQ(actions(), "Fire=MouseLeft+F Jump=");
    EXPECT_EQ(onDisk().actions, m_document->project().actions);
    ok(u"input.setAction"_s, {{u"name"_s, u"fire"_s}, {u"newName"_s, u"Shoot"_s}, {u"deadZone"_s, 0.35}});
    EXPECT_EQ(actions(), "Shoot=MouseLeft+F Jump=");
    const QJsonObject first = ok(u"input.actions"_s).value(u"actions").toArray().at(0).toObject();
    EXPECT_EQ(first.value(u"deadZone").toDouble(), 0.35);
    EXPECT_EQ(first.value(u"controls").toArray(), (QJsonArray{u"MouseLeft"_s, u"F"_s}));
    ok(u"input.removeAction"_s, {{u"name"_s, u"Jump"_s}});
    EXPECT_EQ(actions(), "Shoot=MouseLeft+F");

    m_history.undo();
    m_history.undo();
    EXPECT_EQ(actions(), "Fire=MouseLeft+F Jump=");
    EXPECT_EQ(onDisk().actions, m_document->project().actions);
    m_history.redo();
    EXPECT_EQ(actions(), "Shoot=MouseLeft+F Jump=");

    // The common ones, without touching a Jump that's there.
    ok(u"input.addDefaultActions"_s);
    EXPECT_EQ(m_document->project().actions.size(), Meow2::Input::commonActions().size() + 1);
    EXPECT_TRUE(actions().starts_with("Shoot=MouseLeft+F Jump= ")) << actions();
    EXPECT_GT(ok(u"input.controls"_s).value(u"controls").toArray().size(), 100);

    // Refused, and nothing changed: an unknown control, a control's name, a name that's taken, no such action.
    const std::string before = actions();
    EXPECT_FALSE(
        m_commands.execute(u"input.setAction"_s, {{u"name"_s, u"Jump"_s}, {u"controls"_s, QJsonArray{u"Nope"_s}}}));
    EXPECT_FALSE(m_commands.execute(u"input.setAction"_s, {{u"name"_s, u"Space"_s}}));
    EXPECT_FALSE(m_commands.execute(u"input.setAction"_s, {{u"name"_s, u"Jump"_s}, {u"newName"_s, u"Fire"_s}}));
    EXPECT_FALSE(m_commands.execute(u"input.setAction"_s, {{u"name"_s, u"Run"_s}, {u"newName"_s, u"Dash"_s}}));
    EXPECT_FALSE(m_commands.execute(u"input.removeAction"_s, {{u"name"_s, u"Run"_s}}));
    EXPECT_EQ(actions(), before);
}

// #345 T14: the dock lists the actions and edits the selected one; a control is added by name or by pressing it.
TEST_F(InputEditTest, DockShowsAndEditsActions)
{
    Meow2::Editor::InputDock dock{m_commands, m_input};
    dock.show();
    dock.refresh(true);
    const auto* table = dock.findChild<QTableWidget*>(u"ActionTable"_s);
    auto* name = dock.findChild<QLineEdit*>(u"ActionName"_s);
    auto* controls = dock.findChild<QListWidget*>(u"ActionControls"_s);
    auto* choice = dock.findChild<QComboBox*>(u"ControlChoice"_s);
    auto* listen = dock.findChild<QPushButton*>(u"PressControl"_s);
    ASSERT_TRUE(table != nullptr && name != nullptr && controls != nullptr && choice != nullptr && listen != nullptr);
    EXPECT_EQ(table->rowCount(), 0);
    EXPECT_FALSE(listen->isEnabled()) << "nothing selected";

    dock.findChild<QPushButton*>(u"AddAction"_s)->click();
    ASSERT_EQ(table->rowCount(), 1);
    EXPECT_EQ(name->text(), u"NewAction"_s);
    name->setText(u"Fire"_s);
    Q_EMIT name->editingFinished();
    EXPECT_EQ(actions(), "Fire=");
    ASSERT_GE(choice->findText(u"PadRightTrigger"_s), 0);
    Q_EMIT choice->activated(choice->findText(u"PadRightTrigger"_s));
    EXPECT_EQ(actions(), "Fire=PadRightTrigger");

    const auto press = [listen](int key)
    {
        QKeyEvent event{QEvent::KeyPress, key, Qt::NoModifier};
        QApplication::sendEvent(listen, &event);
    };
    listen->click();
    EXPECT_TRUE(dock.listening());
    press(Qt::Key_Escape);
    EXPECT_FALSE(dock.listening());
    listen->click();
    press(Qt::Key_Space);
    EXPECT_FALSE(dock.listening());
    listen->click();
    QMouseEvent click{QEvent::MouseButtonPress, QPointF{5, 5},   QPointF{5, 5},
                      Qt::RightButton,          Qt::RightButton, Qt::NoModifier};
    QApplication::sendEvent(listen, &click);
    EXPECT_EQ(actions(), "Fire=PadRightTrigger+Space+MouseRight");
    listen->click();
    m_input.submit(Meow2::Input::GamepadConnection{.gamepad = 1, .connected = true, .name = "Pad"});
    m_input.submit(
        Meow2::Input::GamepadButtonInput{.gamepad = 1, .button = Meow2::Input::GamepadButton::South, .down = true});
    m_input.beginFrame();
    dock.refresh(true);
    EXPECT_EQ(actions(), "Fire=PadRightTrigger+Space+MouseRight+PadSouth");

    controls->setCurrentRow(0);
    dock.findChild<QPushButton*>(u"RemoveControl"_s)->click();
    EXPECT_EQ(actions(), "Fire=Space+MouseRight+PadSouth");
    dock.findChild<QDoubleSpinBox*>(u"ActionDeadZone"_s)->setValue(0.5);
    EXPECT_FLOAT_EQ(m_document->project().actions[0].deadZone, 0.5F);

    // A bad name says why and goes back.
    name->setText(u"Space"_s);
    Q_EMIT name->editingFinished();
    EXPECT_EQ(name->text(), u"Fire"_s);
    EXPECT_FALSE(dock.findChild<QLabel*>(u"InputMessage"_s)->text().isEmpty());

    m_history.undo(); // the dead zone; the dock follows
    dock.refresh(true);
    EXPECT_DOUBLE_EQ(dock.findChild<QDoubleSpinBox*>(u"ActionDeadZone"_s)->value(), 0.2);
    dock.findChild<QPushButton*>(u"RemoveAction"_s)->click();
    EXPECT_EQ(table->rowCount(), 0);
}
