/// @file
/// @brief Tests for ExportCommands and ExportDialog: `project.export`, its state, and the Export game window. The
///        player that's shipped is a small fake file; the Player's own tests run real exported games.

#include "EditorTestRig.h"
#include "Panels/ExportDialog.h"
#include "Project/ExportCommands.h"

#include <Meow2/Core/Version.h>
#include <Meow2/Packaging/PlayerBuild.h>

#include <chrono>
#include <QCheckBox>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <string>
#include <thread>

namespace
{
using namespace Qt::StringLiterals;
namespace fs = std::filesystem;

/// @brief The rig with a Lua project that has a start scene, and a fake player to ship.
class ExportTest : public Meow2::Tests::EditorTest
{
protected:
    void SetUp() override
    {
        m_player = m_project.parent_path() / "player";
        write(m_player / Meow2::Packaging::playerFileName(),
              std::format("[meow2-player|Release|{}]", Meow2::getVersionString()));
        write(m_player / "fonts/font.ttf", "font");
        ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
        ASSERT_TRUE(m_commands.execute(u"scene.saveAs", {{u"path"_s, u"Scenes/Main.m2scene"_s}}));
        ASSERT_TRUE(m_commands.execute(u"project.setStartScene", {{u"path"_s, u"Scenes/Main.m2scene"_s}}));
        m_export.emplace(Meow2::Editor::ExportCommandsDeps{.commands = m_commands,
                                                           .document = *m_document,
                                                           .files = m_files,
                                                           .ids = m_ids,
                                                           .log = m_log,
                                                           .playerFolder = m_player});
    }

    static void write(const fs::path& path, const std::string& text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream{path, std::ios::binary} << text;
    }

    /// @brief Asks `project.exportState` until the export has ended, as an agent does.
    QJsonObject waitForExport()
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
        while (std::chrono::steady_clock::now() < deadline)
        {
            const QJsonObject state = m_commands.execute(u"project.exportState").value().toObject();
            if (const QString now = state.value(u"state").toString(); now == u"finished" || now == u"failed")
            {
                return state;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << "the export didn't end";
        return {};
    }

    fs::path m_player;
    std::optional<Meow2::Editor::ExportCommands> m_export; ///< Goes before what it uses (the rig's members).
};
} // namespace

// #296 T11: project.export writes the game into the project's Builds/ and reports it; only inside the project.
TEST_F(ExportTest, ExportsIntoBuilds)
{
    EXPECT_EQ(m_commands.execute(u"project.exportState").value().toObject().value(u"state").toString(), u"none"_s);
    EXPECT_FALSE(m_commands.isEnabled(u"project.cancelExport"));
    const QJsonObject info = m_commands.execute(u"project.exportInfo").value().toObject();
    EXPECT_EQ(info.value(u"output").toString(), u"Builds/project"_s);
    EXPECT_EQ(info.value(u"player").toString(), u"Release"_s);
    EXPECT_FALSE(info.contains(u"warning"));

    for (const QString& outside : {u"../Game"_s, u"C:/Game"_s, u"/Game"_s, u""_s, u"Assets/Game"_s, u"."_s})
    {
        EXPECT_FALSE(m_commands.execute(u"project.export", {{u"output"_s, outside}})) << outside.toStdString();
    }
    EXPECT_FALSE(m_commands.execute(u"project.export", {{u"name"_s, u"../Cat"_s}}));
    EXPECT_FALSE(m_commands.execute(u"project.exportTo", {{u"folder"_s, u"Builds/Cat"_s}})) << "needs a full path";

    const Meow2::Result<QJsonValue> started =
        m_commands.execute(u"project.export", {{u"name"_s, u"Cat 2.0"_s}, {u"level"_s, 1}});
    ASSERT_TRUE(started.has_value()) << std::format("{}", started.error());
    const QJsonObject done = waitForExport();
    ASSERT_EQ(done.value(u"state").toString(), u"finished"_s) << done.value(u"error").toString().toStdString();
    EXPECT_GT(done.value(u"bytes").toInt(), 0);
    EXPECT_FALSE(done.contains(u"warning"));
    EXPECT_TRUE(fs::exists(m_project / "Builds/Cat 2.0/Cat 2.0.m2pak"));
    EXPECT_TRUE(fs::exists(fs::path{done.value(u"executable").toString().toStdU16String()}));
    EXPECT_TRUE(m_commands.isEnabled(u"project.export")) << "ready for the next one";
}

// #296 T11: what can't be exported is refused when it starts, and a player missing is said.
TEST_F(ExportTest, SaysWhyItCannot)
{
    fs::remove(m_player / Meow2::Packaging::playerFileName());
    const Meow2::Result<QJsonValue> noPlayer = m_commands.execute(u"project.export");
    ASSERT_FALSE(noPlayer.has_value());
    EXPECT_EQ(noPlayer.error().code, Meow2::ErrorCode::NotFound);
    EXPECT_TRUE(m_commands.execute(u"project.exportInfo").value().toObject().contains(u"warning"));
    EXPECT_FALSE(fs::exists(m_project / "Builds"));
}

// The game's version and publisher are kept in the project file, checked; the window shows and saves them, and
// exporting with an installer gives the project an ID that stays.
TEST_F(ExportTest, InstallerDetails)
{
    EXPECT_FALSE(m_commands.execute(u"project.setGameDetails", {{u"version"_s, u"1.2"_s}}));
    EXPECT_FALSE(m_commands.execute(u"project.setGameDetails", {{u"version"_s, u"256.0.0"_s}}));
    EXPECT_FALSE(m_commands.execute(u"project.setGameDetails", {{u"publisher"_s, u"a\nb"_s}}));
    EXPECT_EQ(m_commands.execute(u"project.info").value().toObject().value(u"gameVersion").toString(), u"1.0.0"_s);
    ASSERT_TRUE(m_commands.execute(u"project.setGameDetails", {{u"version"_s, u"1.2.0"_s}, {u"publisher"_s, u"Té"_s}}));
    const QJsonObject info = m_commands.execute(u"project.exportInfo").value().toObject();
    EXPECT_EQ(info.value(u"version").toString(), u"1.2.0"_s);
    EXPECT_EQ(info.value(u"publisher").toString(), u"Té"_s);

    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"export"_s}, {u"visible"_s, true}}));
    Meow2::Editor::ExportDialog& dialog = window.exportDialog();
    auto* installer = dialog.findChild<QCheckBox*>(u"installer"_s);
    auto* version = dialog.findChild<QLineEdit*>(u"version"_s);
    EXPECT_EQ(version->text(), u"1.2.0"_s);
    EXPECT_FALSE(version->isEnabled()) << "only for an installer";
    EXPECT_FALSE(m_document->project().gameId.isValid());
    if (info.contains(u"installerProblem"))
    {
        EXPECT_FALSE(installer->isEnabled());
        EXPECT_FALSE(m_commands.execute(u"project.export", {{u"installer"_s, true}}));
        EXPECT_FALSE(m_document->project().gameId.isValid());
        GTEST_SKIP() << "no WiX on this PC: " << info.value(u"installerProblem").toString().toStdString();
    }
    installer->setChecked(true);
    EXPECT_TRUE(version->isEnabled());
    version->setText(u"2"_s);
    dialog.findChild<QPushButton*>(u"export"_s)->click();
    auto* status = dialog.findChild<QLabel*>(u"status"_s);
    EXPECT_TRUE(status->text().contains(u"version"_s)) << status->text().toStdString();
    version->setText(u"1.3.0"_s);
    dialog.findChild<QPushButton*>(u"export"_s)->click();
    const QJsonObject done = waitForExport();
    ASSERT_EQ(done.value(u"state").toString(), u"finished"_s) << done.value(u"error").toString().toStdString();
    dialog.refresh();
    EXPECT_TRUE(status->text().contains(u"1.3.0.msi"_s)) << status->text().toStdString();
    EXPECT_TRUE(fs::exists(m_project / "Builds/project 1.3.0.msi"));
    const Meow2::GameId id = m_document->project().gameId;
    EXPECT_TRUE(id.isValid());
    EXPECT_EQ(m_document->installerDetails(m_ids)->id, id);
}

// #296 T11: the window exports into the folder typed in it, shows how it ended, and shows errors.
TEST_F(ExportTest, WindowExports)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"export"_s}, {u"visible"_s, true}}));
    Meow2::Editor::ExportDialog& dialog = window.exportDialog();
    EXPECT_FALSE(dialog.isHidden());
    auto* name = dialog.findChild<QLineEdit*>(u"name"_s);
    auto* folder = dialog.findChild<QLineEdit*>(u"folder"_s);
    auto* status = dialog.findChild<QLabel*>(u"status"_s);
    auto* exportButton = dialog.findChild<QPushButton*>(u"export"_s);
    auto* open = dialog.findChild<QPushButton*>(u"open"_s);
    EXPECT_EQ(name->text(), u"project"_s);
    EXPECT_TRUE(folder->text().endsWith(u"project"_s));
    EXPECT_TRUE(open->isHidden());

    // The folder follows the name until the user types one.
    name->setText(u"Cat?"_s);
    emit name->textEdited(name->text());
    EXPECT_TRUE(folder->text().endsWith(u"Cat?"_s)) << folder->text().toStdString();
    exportButton->click();
    EXPECT_TRUE(status->text().contains(u"?"_s)) << status->text().toStdString();
    dialog.refresh();
    EXPECT_FALSE(status->text().isEmpty()) << "the reason stays on screen";

    name->setText(u"Cat"_s);
    emit name->textEdited(name->text());
    const fs::path elsewhere = m_project.parent_path() / "elsewhere" / "Cat"; // outside the project: the user's choice
    folder->setText(QString::fromStdU16String(elsewhere.u16string()));
    emit folder->textEdited(folder->text());
    exportButton->click();
    EXPECT_FALSE(exportButton->isEnabled()) << status->text().toStdString();
    waitForExport();
    dialog.refresh();
    EXPECT_TRUE(exportButton->isEnabled());
    EXPECT_TRUE(status->text().startsWith(u"Exported to"_s)) << status->text().toStdString();
    EXPECT_FALSE(open->isHidden());
    EXPECT_TRUE(fs::exists(elsewhere / "Cat.m2pak"));
}
