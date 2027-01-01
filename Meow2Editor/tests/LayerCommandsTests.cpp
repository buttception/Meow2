/// @file
/// @brief Tests for the project's collision layers in the editor: the `physics.*Layer*` commands and the Layers dock.

#include "Editing/LayerCommands.h"
#include "Editing/PlayMode.h"
#include "EditorTestRig.h"
#include "Panels/LayersDock.h"

#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Physics/PhysicsLibrary.h>

#include <gtest/gtest.h>

#include <QApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <sstream>
#include <string>

namespace
{
using namespace Qt::StringLiterals;

/// @brief The editor's rig with the layer commands.
class LayerCommandsTest : public Meow2::Tests::EditorTest
{
protected:
    /// @brief Runs a command that has to work.
    QJsonObject ok(const QString& command, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> done = m_commands.execute(command, parameters);
        EXPECT_TRUE(done) << command.toStdString() << ": " << (done ? std::string{} : done.error().message);
        return done ? done->toObject() : QJsonObject{};
    }

    /// @brief The layers as the query answers them, in one line: "Default Ships=Shots+Ships".
    std::string layers()
    {
        std::string text;
        for (const QJsonValue& layer : ok(u"physics.layers"_s).value(u"layers").toArray())
        {
            text += (text.empty() ? "" : " ") + layer.toObject().value(u"name").toString().toStdString();
            std::string ignores;
            for (const QJsonValue& other : layer.toObject().value(u"ignores").toArray())
            {
                ignores += (ignores.empty() ? "=" : "+") + other.toString().toStdString();
            }
            text += ignores;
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

    Meow2::Editor::LayerCommands m_layerCommands{{.commands = m_commands, .document = *m_document, .log = m_log}};
};
} // namespace

// #362 T10: layers are added, changed and removed; every change is in the project file at once, and undone.
TEST_F(LayerCommandsTest, EditsAndUndoes)
{
    EXPECT_EQ(layers(), "Default");
    ok(u"physics.setLayer"_s, {{u"name"_s, u"Ships"_s}});
    ok(u"physics.setLayer"_s, {{u"name"_s, u"Shots"_s}, {u"ignores"_s, QJsonArray{u"Shots"_s, u"Ships"_s}}});
    EXPECT_EQ(layers(), "Default Ships=Shots Shots=Ships+Shots");
    EXPECT_EQ(onDisk().collisionLayers, m_document->project().collisionLayers);

    // Changed from the side that didn't name the pair: it collides again.
    ok(u"physics.setLayer"_s, {{u"name"_s, u"Ships"_s}, {u"ignores"_s, QJsonArray{}}});
    EXPECT_EQ(layers(), "Default Ships Shots=Shots");
    m_history.undo();
    EXPECT_EQ(layers(), "Default Ships=Shots Shots=Ships+Shots");

    ok(u"physics.removeLayer"_s, {{u"name"_s, u"Ships"_s}});
    EXPECT_EQ(layers(), "Default Shots=Shots") << "nothing ignores a layer that has gone";
    EXPECT_EQ(onDisk().collisionLayers, m_document->project().collisionLayers);
    m_history.undo();
    EXPECT_EQ(layers(), "Default Ships=Shots Shots=Ships+Shots");
    m_history.redo();
    EXPECT_EQ(layers(), "Default Shots=Shots");

    // Refused, and nothing changed.
    EXPECT_FALSE(m_commands.execute(u"physics.setLayer"_s, {{u"name"_s, u" "_s}}));
    EXPECT_FALSE(m_commands.execute(u"physics.setLayer"_s, {{u"name"_s, u"Default"_s}}));
    EXPECT_FALSE(
        m_commands.execute(u"physics.setLayer"_s, {{u"name"_s, u"Shots"_s}, {u"ignores"_s, QJsonArray{u"Nope"_s}}}));
    EXPECT_FALSE(m_commands.execute(u"physics.removeLayer"_s, {{u"name"_s, u"Default"_s}}));
    EXPECT_EQ(layers(), "Default Shots=Shots");
}

// #362 T10: a playing game keeps the layers it started with, so they can't be changed until Stop; asking is fine.
TEST_F(LayerCommandsTest, RefusedWhilePlaying)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::PlayMode play{{.commands = m_commands,
                                  .history = m_history,
                                  .world = m_world,
                                  .jobs = m_jobs,
                                  .physics = &physics,
                                  .log = m_log}};
    ok(u"physics.setLayer"_s, {{u"name"_s, u"Ships"_s}});
    ok(u"play.start"_s);
    EXPECT_FALSE(m_commands.execute(u"physics.setLayer"_s, {{u"name"_s, u"Shots"_s}}));
    EXPECT_FALSE(m_commands.execute(u"physics.removeLayer"_s, {{u"name"_s, u"Ships"_s}}));
    EXPECT_EQ(layers(), "Default Ships");
    ok(u"play.stop"_s);
    ok(u"physics.setLayer"_s, {{u"name"_s, u"Shots"_s}});
    EXPECT_EQ(layers(), "Default Ships Shots");
}

// #362 T10: the dock adds a layer, shows whom the selected one collides with, and a tick changes it.
TEST_F(LayerCommandsTest, DockShowsAndEditsLayers)
{
    Meow2::Editor::LayersDock dock{m_commands};
    dock.show();
    dock.refresh(true);
    auto* list = dock.findChild<QListWidget*>(u"LayerList"_s);
    auto* collides = dock.findChild<QListWidget*>(u"LayerCollides"_s);
    auto* name = dock.findChild<QLineEdit*>(u"LayerName"_s);
    auto* add = dock.findChild<QPushButton*>(u"AddLayer"_s);
    auto* remove = dock.findChild<QPushButton*>(u"RemoveLayer"_s);
    ASSERT_TRUE(list != nullptr && collides != nullptr && name != nullptr && add != nullptr && remove != nullptr);
    ASSERT_EQ(list->count(), 1);
    EXPECT_FALSE(remove->isEnabled()) << "Default stays";

    name->setText(u"Ships"_s);
    add->click();
    QApplication::processEvents(); // the dock looks again once the click is done
    ASSERT_EQ(list->count(), 2);
    ASSERT_NE(list->currentItem(), nullptr);
    EXPECT_EQ(list->currentItem()->text(), u"Ships"_s) << "the new one is selected";
    EXPECT_TRUE(remove->isEnabled());
    ASSERT_EQ(collides->count(), 2);
    EXPECT_EQ(collides->item(1)->checkState(), Qt::Checked);
    collides->item(1)->setCheckState(Qt::Unchecked);
    QApplication::processEvents();
    EXPECT_EQ(layers(), "Default Ships=Ships");

    // From "Default"'s side the pair is kept by the other layer.
    list->setCurrentRow(0);
    collides->item(1)->setCheckState(Qt::Unchecked);
    QApplication::processEvents();
    EXPECT_EQ(layers(), "Default=Ships Ships=Default+Ships");
    EXPECT_EQ(list->currentRow(), 0) << "the selection stays";
    EXPECT_EQ(collides->item(1)->checkState(), Qt::Unchecked);

    name->setText(u"Ships"_s); // there already: nothing changes, and it's selected
    add->click();
    QApplication::processEvents();
    EXPECT_EQ(layers(), "Default=Ships Ships=Default+Ships");
    name->setText(u"Default"_s);
    add->click();
    QApplication::processEvents();
    EXPECT_FALSE(dock.findChild<QLabel*>(u"LayerMessage"_s)->text().isEmpty()) << "says why not";

    m_history.undo();
    dock.refresh(true);
    EXPECT_EQ(layers(), "Default Ships=Ships");
    list->setCurrentRow(1);
    remove->click();
    QApplication::processEvents();
    EXPECT_EQ(list->count(), 1);
}
