/// @file
/// @brief Tests for EditorMainWindow's menus, toolbar and panels.

#include "EditorTestRig.h"
#include "Panels/AssetsDock.h"
#include "Panels/AudioDock.h"
#include "Panels/ConsoleDock.h"
#include "Panels/RenderGraphDock.h"
#include "Panels/SettingsDialog.h"
#include "Panels/StatsDock.h"
#include "Viewports/GameViewportDock.h"

#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Scene/Environment.h>

#include <filesystem>
#include <fstream>
#include <QAction>
#include <QColorDialog>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPersistentModelIndex>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

namespace
{
using namespace Qt::StringLiterals;
using MainWindowTest = Meow2::Tests::EditorTest;

/// @brief A dock of the window by its object name.
QDockWidget* dockOf(const Meow2::Editor::EditorMainWindow& window, const QString& name)
{
    return window.findChild<QDockWidget*>(name);
}

/// @brief What `view.panels` answers: each window's name, true while it's open.
QJsonObject openPanels(Meow2::Editor::EditorCommandRegistry& commands)
{
    const auto result = commands.execute(u"view.panels"_s, {});
    EXPECT_TRUE(result);
    return result ? result->toObject() : QJsonObject{};
}

/// @brief The tab of a dock: its tab bar and index there; null and -1 without one.
std::pair<QTabBar*, int> tabOf(const Meow2::Editor::EditorMainWindow& window, const QDockWidget& dock)
{
    for (QTabBar* bar : window.findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))
    {
        for (int i = 0; i < bar->count(); ++i)
        {
            if (!bar->isHidden() && bar->tabText(i) == dock.windowTitle())
            {
                return {bar, i};
            }
        }
    }
    return {nullptr, -1};
}
} // namespace

TEST_F(MainWindowTest, ActionsIssueCommands)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    QAction* undo = window.actionFor(u"edit.undo"_s);
    QAction* redo = window.actionFor(u"edit.redo"_s);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    EXPECT_FALSE(undo->isEnabled()) << "nothing to undo";
    EXPECT_EQ(undo->shortcut(), QKeySequence{QKeySequence::Undo});

    pushValueStep(0, 9);
    window.tick();
    EXPECT_TRUE(undo->isEnabled());
    EXPECT_EQ(undo->text(), u"Undo Set value to 9"_s) << "the label names the step";

    undo->trigger(); // what a click or Ctrl+Z does
    EXPECT_EQ(m_value, 0);
    EXPECT_FALSE(undo->isEnabled()) << "refreshed right after the command ran";
    EXPECT_TRUE(redo->isEnabled());
    redo->trigger();
    EXPECT_EQ(m_value, 9);
}

TEST_F(MainWindowTest, PanelsShowThroughCommands)
{
    {
        Meow2::Editor::EditorMainWindow window{windowDeps()};
        window.show();
        EXPECT_TRUE(window.console().isVisible()) << "the console is docked and shown by default";

        ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"console"_s}, {u"visible"_s, false}}));
        EXPECT_FALSE(window.console().isVisible());
        ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"settings"_s}, {u"visible"_s, true}}));
        EXPECT_TRUE(window.settingsDialog().isVisible());
        EXPECT_FALSE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"timeline"_s}, {u"visible"_s, true}}))
            << "not a panel";

        m_console.add(Meow2::Log::LogLevel::Info, "10:00:00.000", "Editor", "Hello");
        window.tick();
        EXPECT_EQ(window.console().view().toPlainText(), u"[10:00:00.000]<info> Editor: Hello"_s)
            << "the window's tick feeds the console";
    }
    EXPECT_EQ(m_commands.find(u"view.showPanel"), nullptr) << "removed with the window";
}

TEST_F(MainWindowTest, LayoutRoundTrips)
{
    {
        Meow2::Editor::EditorMainWindow window{windowDeps()};
        window.show();
        EXPECT_TRUE(window.gameDock().isVisible()) << "the game view is docked and shown by default";
        ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"game"_s}, {u"visible"_s, false}}));
        window.saveLayout();
    }
    EXPECT_FALSE(m_config.getString("editor.layout", "").empty());

    Meow2::Editor::EditorMainWindow again{windowDeps()};
    again.show();
    EXPECT_FALSE(again.gameDock().isVisible()) << "hidden as it was left";
    EXPECT_TRUE(again.console().isVisible());
}

/// @brief Lets a window lay itself out.
void settle(Meow2::Editor::EditorMainWindow& window)
{
    for (int i = 0; i < 2; ++i)
    {
        window.tick();
        QCoreApplication::processEvents();
    }
}

/// @brief Drags the line above the bottom docks, which is just over their tabs, as Qt sees a mouse do it.
/// @param window The window, shown.
/// @param by     Pixels down.
/// @return How much taller the Assets dock became.
int dragBottomLine(Meow2::Editor::EditorMainWindow& window, int by)
{
    const auto send = [&window](QEvent::Type type, const QPoint& at, Qt::MouseButton button, Qt::MouseButtons held)
    {
        QMouseEvent event{type, QPointF{at}, QPointF{window.mapToGlobal(at)}, button, held, Qt::NoModifier};
        QCoreApplication::sendEvent(&window, &event);
    };
    const QDockWidget* const assets = dockOf(window, u"AssetsDock"_s);
    const int before = assets->height();
    for (int up = 0; up < 60 && assets->height() == before; ++up)
    {
        const QPoint at{60, assets->y() - up};
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, at + QPoint{0, by}, Qt::NoButton, Qt::LeftButton);
        QThread::msleep(5); // Qt moves it from a timer
        QCoreApplication::processEvents();
        send(QEvent::MouseButtonRelease, at + QPoint{0, by}, Qt::LeftButton, Qt::NoButton);
        settle(window);
    }
    return assets->height() - before;
}

/// @brief A layout saved while the window had no central widget (0.14), with a tall Assets dock.
constexpr const char* c_oldLayout =
    "AAAA/wAAAAH9AAAAAwAAAAAAAAVwAAACC/wCAAAAAfwAAABFAAACCwAAAOkA/////AEAAAAC+wAAABoASABpAGUAcgBhAHIAYwBo"
    "AHkARABvAGMAawEAAAAAAAABGwAAALQA/////AAAARwAAARUAAABTgD////6AAAAAAEAAAAC+wAAABIAUwBjAGUAbgBlAEQAbwBj"
    "AGsBAAAAAP////8AAAFAAP////sAAAAQAEcAYQBtAGUARABvAGMAawEAAAAA/////wAAAU4A////AAAAAQAABU8AAAP0/AIAAAAC"
    "/AAAAEUAAAP0AAAAwgEAACD6AAAAAQIAAAAE+wAAABoASQBuAHMAcABlAGMAdABvAHIARABvAGMAawEAAAAA/////wAAAKAA///+"
    "+wAAACIAUwBjAGUAbgBlAFMAZQB0AHQAaQBuAGcAcwBEAG8AYwBrAQAAAAD/////AAAAoAD///77AAAAEgBEAGUAYgB1AGcARABv"
    "AGMAawEAAAAA/////wAAAKAA///++wAAAB4AVABpAGwAZQBQAGEAbABlAHQAdABlAEQAbwBjAGsAAAAAAP////8AAACgAP////sA"
    "AABGAEIAZQBoAGEAdgBpAG8AcgBUAHIAZQBlADoAQQBzAHMAZQB0AHMALwBBAEkALwBHAHUAYQByAGQALgBtADIAdAByAGUAZQIA"
    "AAUZAAAATwAABLAAAAL4AAAAAwAABXAAAAHo/AEAAAAB/AAAAAAAAAVwAAABhQD////8AgAAAAL8AAACAAAAAasAAAAAAP////r/"
    "////AQAAAAT7AAAAEgBTAHQAYQB0AHMARABvAGMAawAAAAAA/////wAAAPAA////+wAAAB4AUgBlAG4AZABlAHIARwByAGEAcABo"
    "AEQAbwBjAGsAAAAAAP////8AAAIAAP////sAAAASAEEAdQBkAGkAbwBEAG8AYwBrAAAAAAD/////AAABGAD////7AAAAGgBBAG4A"
    "aQBtAGEAdABpAG8AbgBEAG8AYwBrAAAAAAD/////AAABGAD////8AAACUQAAAegAAACuAQAAIPoAAAAAAQAAAAL7AAAAFgBDAG8A"
    "bgBzAG8AbABlAEQAbwBjAGsBAAAAAP////8AAAGFAP////sAAAAUAEEAcwBzAGUAdABzAEQAbwBjAGsBAAAAAAAAB5IAAAC0AP//"
    "/wAAAAAAAAILAAAABAAAAAQAAAAIAAAAAvwAAAABAAAAAgAAAAEAAAAWAE0AYQBpAG4AVABvAG8AbABiAGEAcgEAAAAA/////wAA"
    "AAAAAAAA";

// The line above the bottom windows moves both ways. Without a central widget Qt lets it go up only, so a tall Assets
// window stayed tall (owner report).
TEST_F(MainWindowTest, BottomWindowsShrink)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(2560, 1010);
    window.show();
    settle(window);
    QDockWidget* const assets = dockOf(window, u"AssetsDock"_s);
    QDockWidget* const scene = dockOf(window, u"SceneDock"_s);
    QDockWidget* const hierarchy = dockOf(window, u"HierarchyDock"_s);
    QDockWidget* const inspector = dockOf(window, u"InspectorDock"_s);
    ASSERT_TRUE(assets != nullptr && scene != nullptr && hierarchy != nullptr && inspector != nullptr);
    EXPECT_LE(inspector->x() - (scene->x() + scene->width()), 12) << "the empty middle takes no room";

    EXPECT_EQ(dragBottomLine(window, -300), 300);
    const int sceneHeight = scene->height();
    EXPECT_EQ(dragBottomLine(window, 250), -250);
    EXPECT_EQ(scene->height(), sceneHeight + 250) << "the windows above get the room";

    // A taller, wider window: no gap where the empty middle is.
    window.resize(3000, 1300);
    settle(window);
    EXPECT_LE(scene->x() - (hierarchy->x() + hierarchy->width()), 12);
    EXPECT_LE(inspector->x() - (scene->x() + scene->width()), 12);
    EXPECT_EQ(inspector->x() + inspector->width(), window.width());
}

// Layouts saved before that was fixed are kept, and can be changed the same way.
TEST_F(MainWindowTest, OldLayoutsShrinkToo)
{
    m_config.setString("editor.layout", c_oldLayout);
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(2560, 1377);
    window.show();
    QDockWidget* const assets = dockOf(window, u"AssetsDock"_s);
    ASSERT_NE(assets, nullptr);
    assets->raise(); // saved behind the Console's tab
    settle(window);
    EXPECT_GT(assets->height(), 400) << "as it was saved";
    EXPECT_EQ(dragBottomLine(window, 250), -250);
    EXPECT_EQ(dragBottomLine(window, -200), 200);
}

TEST_F(MainWindowTest, UnsavedChangesAsk)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    int asked = 0;
    Meow2::Editor::UnsavedAnswer answer = Meow2::Editor::UnsavedAnswer::Cancel;
    window.setUnsavedPrompt(
        [&]
        {
            ++asked;
            return answer;
        });
    window.setSaveAsPrompt([] { return u"Asked.m2scene"_s; });
    window.tick();
    EXPECT_TRUE(window.windowTitle().startsWith(u"Untitled — "_s)) << window.windowTitle().toStdString();
    EXPECT_TRUE(window.newScene()) << "nothing unsaved: no question";
    EXPECT_EQ(asked, 0);

    pushValueStep(0, 1);
    window.tick();
    EXPECT_TRUE(window.windowTitle().startsWith(u"Untitled* — "_s)) << "a * while there are unsaved changes";
    EXPECT_FALSE(window.newScene()) << "Cancel keeps the scene";
    EXPECT_EQ(asked, 1);
    EXPECT_TRUE(m_history.canUndo());

    answer = Meow2::Editor::UnsavedAnswer::Save; // untitled: saving asks for a file first
    EXPECT_TRUE(window.newScene());
    EXPECT_TRUE(std::filesystem::exists(m_project / "Asked.m2scene")) << "saved before the new scene";
    EXPECT_TRUE(m_document->scenePath().isEmpty()) << "and then a new, untitled scene";

    pushValueStep(1, 2);
    answer = Meow2::Editor::UnsavedAnswer::Discard;
    EXPECT_TRUE(window.openScene(u"Asked.m2scene"_s));
    EXPECT_FALSE(m_history.canUndo()) << "discarded";
    window.tick();
    EXPECT_TRUE(window.windowTitle().startsWith(u"Asked.m2scene — "_s));
}

TEST_F(MainWindowTest, AssetsDockOpensScenes)
{
    ASSERT_TRUE(m_commands.execute(u"scene.saveAs", {{u"path"_s, u"Levels/Dock.m2scene"_s}}));
    ASSERT_TRUE(m_commands.execute(u"scene.new"));
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    EXPECT_EQ(window.assetsDock().project().toStdString(), m_document->projectFolder().string());
    window.assetsDock().activate(QString::fromStdString((m_project / "Levels" / "Dock.m2scene").string()));
    EXPECT_EQ(m_document->scenePath(), u"Levels/Dock.m2scene"_s) << "a double-click opens the scene";
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"assets"_s}, {u"visible"_s, false}}));
    EXPECT_FALSE(window.assetsDock().isVisible());
}

// #347 (owner feedback): every file is listed, known (a saved game) or not; the .meta sidecars aren't.
TEST_F(MainWindowTest, AssetsDockListsEveryFile)
{
    std::filesystem::create_directories(m_project / "Saves");
    // Disks list names in an order of their own: "slot 10" before "slot 2" on Windows, any order on Linux.
    for (const char* const name : {"slot 10.m2save", "slot 2.m2save", "Slot 1.m2save", "slot 03.m2save", "slot.m2save"})
    {
        std::ofstream{m_project / "Saves" / name} << "format = 1\n";
    }
    std::filesystem::create_directories(m_project / "Saves" / "zone");
    std::ofstream{m_project / "Saves" / "notes.xyz"} << "unknown\n";
    std::ofstream{m_project / "Saves" / "notes.xyz.meta"} << "not listed\n";
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    auto* const tree = window.assetsDock().findChild<QTreeView*>(u"AssetsTree"_s);
    ASSERT_NE(tree, nullptr);
    QAbstractItemModel& files = *tree->model();
    // The model reads folders on a thread of its own, one level at a time as they're asked for.
    // Rows move as folders load, which only a persistent index survives.
    QPersistentModelIndex saves;
    for (int i = 0; i < 500 && (!saves.isValid() || files.rowCount(saves) == 0); ++i)
    {
        QCoreApplication::processEvents();
        QThread::msleep(10);
        for (int row = 0; !saves.isValid() && row < files.rowCount(tree->rootIndex()); ++row)
        {
            const QModelIndex folder = files.index(row, 0, tree->rootIndex());
            if (folder.data().toString() == u"Saves"_s)
            {
                saves = folder;
            }
        }
        if (saves.isValid() && files.canFetchMore(saves))
        {
            files.fetchMore(saves);
        }
    }
    ASSERT_TRUE(saves.isValid());
    QStringList names;
    for (int row = 0; row < files.rowCount(saves); ++row)
    {
        names.push_back(files.index(row, 0, saves).data().toString());
    }
    // Folders first, then by name, numbers by their value: from the moment they appear.
    EXPECT_EQ(names.join(u'|').toStdString(),
              "zone|notes.xyz|Slot 1.m2save|slot 2.m2save|slot 03.m2save|slot 10.m2save|slot.m2save");
}

// #302 (owner request): the first layout is Unity's, every other window closed; Reset layout goes back to it, and a
// layout saved before the Scene dock existed is dropped for it.
TEST_F(MainWindowTest, DefaultLayoutIsUnitys)
{
    m_config.setString("editor.layout", "AAAA/wAAAAD9AAAAAA=="); // some older version's
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(1600, 900);
    window.show();
    window.tick();
    QCoreApplication::processEvents();
    const auto check = [&window]
    {
        QDockWidget& hierarchy = *dockOf(window, u"HierarchyDock"_s);
        QDockWidget& scene = *dockOf(window, u"SceneDock"_s);
        QDockWidget& inspector = *dockOf(window, u"InspectorDock"_s);
        QDockWidget& assets = window.assetsDock();
        EXPECT_TRUE(window.tabifiedDockWidgets(&scene).contains(&window.gameDock()));
        EXPECT_TRUE(window.tabifiedDockWidgets(&assets).contains(&window.console()));
        EXPECT_LT(hierarchy.geometry().right(), scene.geometry().left()) << "left of the scene";
        EXPECT_LT(scene.geometry().right(), inspector.geometry().left()) << "the Inspector is right of it";
        EXPECT_LT(scene.geometry().bottom(), assets.geometry().top()) << "the Assets are below it";
        EXPECT_LE(assets.geometry().left(), hierarchy.geometry().left()) << "under the Hierarchy too";
        EXPECT_GT(inspector.geometry().bottom(), assets.geometry().top()) << "the Inspector has the full height";
        EXPECT_GT(scene.width(), window.width() / 2) << "the scene has most of the window";
        EXPECT_GT(scene.height(), window.height() / 2);
        EXPECT_FALSE(window.viewport().visibleRegion().isEmpty()) << "in front of the game";
        int tabBars = 0;
        for (const QTabBar* bar : window.findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))
        {
            tabBars += bar->isVisible() && bar->geometry().intersects(window.rect()) ? 1 : 0;
        }
        EXPECT_EQ(tabBars, 2) << "the middle's and the bottom's, none left over";
    };
    check();
    const QJsonObject open = openPanels(m_commands);
    for (const QString& name : {u"scene"_s, u"game"_s, u"hierarchy"_s, u"inspector"_s, u"assets"_s, u"console"_s})
    {
        EXPECT_TRUE(open.value(name).toBool()) << name.toStdString();
    }
    for (const QString& name : {u"stats"_s, u"debug"_s, u"animation"_s, u"audio"_s, u"renderGraph"_s, u"input"_s,
                                u"layers"_s, u"sceneSettings"_s, u"tilePalette"_s, u"settings"_s, u"export"_s})
    {
        EXPECT_FALSE(open.value(name).toBool(true)) << name.toStdString();
    }

    // Rearranged, then back.
    window.addDockWidget(Qt::LeftDockWidgetArea, dockOf(window, u"InspectorDock"_s));
    window.assetsDock().setFloating(true);
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"scene"_s}, {u"visible"_s, false}}));
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"stats"_s}, {u"visible"_s, true}}));
    ASSERT_TRUE(m_commands.execute(u"view.resetLayout"_s, {}));
    window.tick();
    QCoreApplication::processEvents();
    check();
    EXPECT_FALSE(openPanels(m_commands).value(u"stats").toBool(true));
}

// #302 (owner request): every window can be closed, by the cross on its tab or title, and opened again from the
// toolbar's Windows button.
TEST_F(MainWindowTest, WindowsCloseAndOpenAgain)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    window.resize(1600, 900);
    window.show();
    window.tick();
    QCoreApplication::processEvents(); // lays the docks out
    for (const QDockWidget* dock : window.findChildren<QDockWidget*>())
    {
        EXPECT_TRUE(dock->features().testFlag(QDockWidget::DockWidgetClosable)) << dock->objectName().toStdString();
    }
    const auto [bar, index] = tabOf(window, window.gameDock());
    ASSERT_NE(bar, nullptr) << "a tab beside the scene";
    EXPECT_TRUE(bar->tabsClosable());
    emit bar->tabCloseRequested(index); // what a click on the tab's cross does
    EXPECT_TRUE(window.gameDock().isHidden());
    EXPECT_FALSE(dockOf(window, u"SceneDock"_s)->isHidden()) << "only the one clicked";
    EXPECT_FALSE(openPanels(m_commands).value(u"game").toBool(true));

    window.tick();
    const auto* button = window.findChild<QToolButton*>(u"WindowsButton"_s);
    ASSERT_NE(button, nullptr);
    ASSERT_NE(button->menu(), nullptr);
    const auto item = [button](const QString& text) -> QAction*
    {
        for (QAction* action : button->menu()->actions())
        {
            if (action->text() == text)
            {
                return action;
            }
        }
        return nullptr;
    };
    QAction* game = item(u"Game view"_s);
    ASSERT_NE(game, nullptr);
    EXPECT_FALSE(game->isChecked()) << "closed";
    game->trigger();
    EXPECT_FALSE(window.gameDock().isHidden());
    EXPECT_TRUE(window.tabifiedDockWidgets(dockOf(window, u"SceneDock"_s)).contains(&window.gameDock()))
        << "back where it was";
    QAction* scene = item(u"Scene view"_s);
    ASSERT_NE(scene, nullptr);
    EXPECT_TRUE(scene->isChecked());
    scene->trigger();
    EXPECT_TRUE(dockOf(window, u"SceneDock"_s)->isHidden());
    ASSERT_NE(item(u"Reset layout"_s), nullptr);
}

// #302: the scene and the game share a place, so Play shows the game and Stop the scene again, as in Unity.
TEST_F(MainWindowTest, PlayShowsTheGame)
{
    m_world.newScene();
    Meow2::Physics::PhysicsLibrary physics{m_log};
    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::EditorMainWindow window{deps};
    window.resize(1600, 900);
    window.show();
    window.tick();
    QCoreApplication::processEvents(); // lays the docks out
    const auto front = [&window](const QDockWidget& dock)
    {
        const auto [bar, index] = tabOf(window, dock);
        return bar != nullptr && bar->currentIndex() == index;
    };
    const QDockWidget& scene = *dockOf(window, u"SceneDock"_s);
    EXPECT_TRUE(front(scene));
    const auto started = m_commands.execute(u"play.start"_s, {});
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    window.tick();
    EXPECT_TRUE(front(window.gameDock()));
    ASSERT_TRUE(m_commands.execute(u"play.stop"_s, {}));
    window.tick();
    EXPECT_TRUE(front(scene));

    // The game shown before Play stays in front after Stop.
    window.gameDock().raise();
    ASSERT_TRUE(m_commands.execute(u"play.start"_s, {}));
    window.tick();
    ASSERT_TRUE(m_commands.execute(u"play.stop"_s, {}));
    window.tick();
    EXPECT_TRUE(front(window.gameDock()));
}

// #228 (owner request): docks stacked as tabs show their tabs on top.
TEST_F(MainWindowTest, DockTabsOnTop)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    for (const Qt::DockWidgetArea area :
         {Qt::LeftDockWidgetArea, Qt::RightDockWidgetArea, Qt::TopDockWidgetArea, Qt::BottomDockWidgetArea})
    {
        EXPECT_EQ(window.tabPosition(area), QTabWidget::North) << "area " << static_cast<int>(area);
    }
}

// Owner request: a dock stacked with others as tabs shows no title bar of its own (its tab names it); alone again,
// it gets it back.
TEST_F(MainWindowTest, TabbedDocksHideTheirTitle)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    QDockWidget& console = window.console();
    QDockWidget& assets = window.assetsDock();
    window.tick();
    EXPECT_NE(console.titleBarWidget(), nullptr) << "a tab beside the Assets dock at first";
    assets.hide();
    window.tick();
    EXPECT_EQ(console.titleBarWidget(), nullptr) << "alone at the bottom: its title shows";
    assets.show();

    window.tabifyDockWidget(&console, &assets);
    window.tick();
    ASSERT_NE(console.titleBarWidget(), nullptr) << "tabbed: hidden behind an empty title bar";
    ASSERT_NE(assets.titleBarWidget(), nullptr);
    EXPECT_TRUE(console.titleBarWidget()->children().isEmpty()) << "an empty widget";

    // Closing the other tab leaves it alone: the title comes back.
    assets.hide();
    window.tick();
    EXPECT_EQ(console.titleBarWidget(), nullptr);

    // Split off again: titles back on both.
    assets.show();
    window.tick();
    EXPECT_NE(console.titleBarWidget(), nullptr);
    window.addDockWidget(Qt::LeftDockWidgetArea, &assets);
    window.tick();
    EXPECT_EQ(console.titleBarWidget(), nullptr);
    EXPECT_EQ(assets.titleBarWidget(), nullptr);
}

// Owner report (2026-11-28): docks couldn't be moved, because their title bars were swapped in the middle of a drag.
// While a mouse button is down the titles stay as they are; they catch up after the release.
TEST_F(MainWindowTest, DockTitlesWaitForTheMouse)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    Qt::MouseButtons held = Qt::NoButton;
    window.setMouseButtonsSource([&held] { return held; });
    QDockWidget& console = window.console();
    window.tick();
    ASSERT_NE(console.titleBarWidget(), nullptr) << "a tab beside the Assets dock at first";
    held = Qt::LeftButton; // a drag starts

    // As a drag would: the console's tab mate goes, so it stands alone, but its title bar isn't touched yet.
    window.assetsDock().hide();
    window.tick();
    EXPECT_NE(console.titleBarWidget(), nullptr) << "unchanged while the button is down";

    held = Qt::NoButton; // dropped
    window.tick();
    EXPECT_EQ(console.titleBarWidget(), nullptr) << "alone after the release: its title shows";

    // A tab can be dragged out of its tab bar only with grouped dragging; tabbed docks have no title bar to drag.
    EXPECT_TRUE(window.dockOptions().testFlag(QMainWindow::GroupedDragging));
    EXPECT_TRUE(window.dockOptions().testFlag(QMainWindow::AllowTabbedDocks));
    for (const QDockWidget* dock : window.findChildren<QDockWidget*>())
    {
        EXPECT_TRUE(dock->features().testFlag(QDockWidget::DockWidgetMovable)) << dock->objectName().toStdString();
    }
}

// Owner requests (#229): the scene's settings in a dock of their own (File → Scene settings…), edited through
// scene.setSetting; the Assets dock's icons.
TEST_F(MainWindowTest, SceneSettingsDockAndAssetIcons)
{
    m_world.newScene();
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"view.showPanel", {{u"panel"_s, u"sceneSettings"_s}, {u"visible"_s, true}}));
    window.tick();
    auto* dock = window.findChild<QDockWidget*>(u"SceneSettingsDock"_s);
    ASSERT_NE(dock, nullptr);
    auto* elevation = dock->findChild<QDoubleSpinBox*>(u"Environment.sunElevation"_s);
    ASSERT_NE(elevation, nullptr);
    EXPECT_DOUBLE_EQ(elevation->value(), static_cast<double>(Meow2::Editor::c_newSceneEnvironment.sunElevation))
        << "a new scene's sun";
    elevation->setValue(50.0);
    emit elevation->editingFinished();
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 50.0F);
    EXPECT_TRUE(m_history.canUndo()) << "an undoable step";
    ASSERT_NE(dock->findChild<QDoubleSpinBox*>(u"Environment.sunColor.2"_s), nullptr) << "colours as four boxes";

    // A ready-made sky, and back.
    auto* night = dock->findChild<QPushButton*>(u"Sky.night"_s);
    ASSERT_NE(night, nullptr);
    night->click();
    EXPECT_LT(Meow2::Scene::environment(m_world.scene()).sunElevation, 0.0F);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 50.0F);

    // Colours are picked from a dialog, which works in the screen's encoding.
    window.tick();
    auto* pick = dock->findChild<QPushButton*>(u"Environment.nebulaColor.pick"_s);
    ASSERT_NE(pick, nullptr);
    QTimer::singleShot(0, &window,
                       []
                       {
                           auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
                           ASSERT_NE(dialog, nullptr);
                           dialog->setCurrentColor(QColor(255, 128, 0));
                           dialog->accept();
                       });
    pick->click();
    EXPECT_NEAR(Meow2::Scene::environment(m_world.scene()).nebulaColor.r, 1.0F, 1e-3F);
    EXPECT_NEAR(Meow2::Scene::environment(m_world.scene()).nebulaColor.g, 0.2159F, 1e-3F);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    window.tick();
    auto* random = dock->findChild<QPushButton*>(u"Sky.random"_s);
    ASSERT_NE(random, nullptr);
    random->click();
    window.tick();
    auto* seed = dock->findChild<QSpinBox*>(u"Environment.skySeed"_s);
    ASSERT_NE(seed, nullptr);
    EXPECT_EQ(static_cast<std::uint32_t>(seed->value()), Meow2::Scene::environment(m_world.scene()).skySeed);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));

    // Dragging a setting's name changes it, in one step.
    window.tick();
    QLabel* name = nullptr;
    for (QLabel* label : dock->findChildren<QLabel*>())
    {
        name = label->text() == u"Sun elevation"_s ? label : name;
    }
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(name->cursor().shape(), Qt::SizeHorCursor);
    for (const auto& [type, x] : {std::pair{QEvent::MouseButtonPress, 10}, std::pair{QEvent::MouseMove, 110},
                                  std::pair{QEvent::MouseButtonRelease, 110}})
    {
        QMouseEvent event{type,
                          QPointF(x, 5),
                          name->mapToGlobal(QPointF(x, 5)),
                          Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier};
        QCoreApplication::sendEvent(name, &event);
    }
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 52.0F) << "100 pixels × 0.02";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(Meow2::Scene::environment(m_world.scene()).sunElevation, 50.0F);

    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"Level.m2scene"_s}), u"Scene"_s);
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"Sponza.GLTF"_s}), u"Mesh"_s);
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"bricks.png"_s}), u"Texture"_s);
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"Lit.hlsl"_s}), u"Shader"_s);
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"slot 1.m2save"_s}), u"Save"_s);
    EXPECT_TRUE(QFile::exists(u":/icons/Save.svg"_s));
    EXPECT_EQ(Meow2::Editor::assetIconName(QFileInfo{u"notes.txt"_s}), u"Unknown"_s);
    EXPECT_TRUE(QFile::exists(u":/icons/Unknown.svg"_s));
    EXPECT_FALSE(QFile::exists(u":/icons/Nope.svg"_s));
    EXPECT_TRUE(QFile::exists(u":/icons/Scene.svg"_s)) << "the icon set is built into the editor";
}

// #292 T12: a project without a script language asks for one (Cancel leaves it unset and asks again next time); once
//           chosen, it never asks again.
TEST_F(MainWindowTest, AsksForTheScriptLanguageOnce)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    int asked = 0;
    std::optional<Meow2::Scripting::ScriptLanguage> answer;
    window.setScriptLanguagePrompt(
        [&](bool newProject)
        {
            EXPECT_FALSE(newProject) << "an existing project without a language";
            ++asked;
            return answer;
        });
    EXPECT_FALSE(window.ensureScriptLanguage()) << "cancelled";
    EXPECT_EQ(asked, 1);
    EXPECT_FALSE(m_document->projectLanguage().has_value());

    answer = Meow2::Scripting::ScriptLanguage::CSharp;
    EXPECT_TRUE(window.ensureScriptLanguage());
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(m_document->projectLanguage(), Meow2::Scripting::ScriptLanguage::CSharp);

    EXPECT_TRUE(window.ensureScriptLanguage());
    EXPECT_EQ(asked, 2) << "chosen: not asked again";
}
