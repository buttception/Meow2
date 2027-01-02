/// @file
/// @brief EditorMainWindow implementation.

#include "EditorMainWindow.h"

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"
#include "Editing/EffectPresets.h"
#include "Editing/InputCommands.h"
#include "Editing/LayerCommands.h"
#include "Editing/NavigationCommands.h"
#include "Editing/NebulaPresets.h"
#include "Editing/PlayMode.h"
#include "Editing/SceneEditor.h"
#include "Editing/StarPresets.h"
#include "EditorTheme.h"
#include "Panels/AnimationDock.h"
#include "Panels/AssetsDock.h"
#include "Panels/AudioDock.h"
#include "Panels/BehaviorTreeDock.h"
#include "Panels/ConsoleDock.h"
#include "Panels/DebugDock.h"
#include "Panels/ExportDialog.h"
#include "Panels/HierarchyDock.h"
#include "Panels/InputDock.h"
#include "Panels/InspectorDock.h"
#include "Panels/LayersDock.h"
#include "Panels/MaterialEditorDock.h"
#include "Panels/RenderGraphDock.h"
#include "Panels/SceneSettingsDock.h"
#include "Panels/SettingsDialog.h"
#include "Panels/SoundGroupEditorDock.h"
#include "Panels/StatsDock.h"
#include "Panels/TextureViewerDock.h"
#include "Panels/TilePaletteDock.h"
#include "Panels/WheelGuard.h"
#include "Project/SceneDocument.h"
#include "Viewports/GameViewportDock.h"
#include "Viewports/QtInputSource.h"
#include "Viewports/ViewportController.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <format>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QByteArray>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QTabBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <string>
#include <string_view>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The shapes on the Play, Stop and Pause buttons.
enum class TransportShape : std::uint8_t
{
    Play,  ///< A triangle pointing right.
    Stop,  ///< A square.
    Pause, ///< Two bars.
};

/// @brief A transport button's picture, drawn here so it needs no image files and follows the theme: light grey,
///        and red (the theme's accent) for the state that's on (playing shows Stop in red, paused shows Pause in red).
/// @param off The shape when the action is unchecked.
/// @param on  The shape when it's checked.
/// @return The icon, with a pixmap per state at 32 pixels (Qt scales it to the toolbar).
QIcon transportIcon(TransportShape off, TransportShape on)
{
    const auto draw = [](TransportShape shape, QColor colour)
    {
        constexpr int c_size = 32;
        QPixmap pixmap(c_size, c_size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        switch (shape)
        {
            case TransportShape::Play:
                painter.drawPolygon(QPolygonF{{QPointF(10, 7), QPointF(10, 25), QPointF(25, 16)}});
                break;
            case TransportShape::Stop:
                painter.drawRect(QRectF(9, 9, 14, 14));
                break;
            case TransportShape::Pause:
                painter.drawRect(QRectF(9, 8, 5, 16));
                painter.drawRect(QRectF(18, 8, 5, 16));
                break;
        }
        return pixmap;
    };
    const QColor normal(0xE6, 0xE6, 0xE6);
    QIcon icon;
    icon.addPixmap(draw(off, normal), QIcon::Normal, QIcon::Off);
    icon.addPixmap(draw(on, QColor(EditorColors::c_accentBright)), QIcon::Normal, QIcon::On);
    icon.addPixmap(draw(off, QColor(0x55, 0x55, 0x5A)), QIcon::Disabled, QIcon::Off);
    return icon;
}

/// @brief `view.showPanel`'s panel names.
constexpr QLatin1StringView c_consolePanel{"console"};
constexpr QLatin1StringView c_settingsPanel{"settings"};
constexpr QLatin1StringView c_exportPanel{"export"};
constexpr QLatin1StringView c_scenePanel{"scene"};
constexpr QLatin1StringView c_gamePanel{"game"};
constexpr QLatin1StringView c_assetsPanel{"assets"};
constexpr QLatin1StringView c_animationPanel{"animation"};
constexpr QLatin1StringView c_audioPanel{"audio"};
constexpr QLatin1StringView c_inputPanel{"input"};
constexpr QLatin1StringView c_layersPanel{"layers"};
constexpr QLatin1StringView c_hierarchyPanel{"hierarchy"};
constexpr QLatin1StringView c_inspectorPanel{"inspector"};
constexpr QLatin1StringView c_sceneSettingsPanel{"sceneSettings"};
constexpr QLatin1StringView c_debugPanel{"debug"};
constexpr QLatin1StringView c_statsPanel{"stats"};
constexpr QLatin1StringView c_renderGraphPanel{"renderGraph"};
constexpr QLatin1StringView c_tilePalettePanel{"tilePalette"};
/// @brief Where the dock layout is kept (QMainWindow::saveState(), base64).
constexpr std::string_view c_layoutKey = "editor.layout";
/// @brief Goes up when a saved layout no longer fits the docks, so an older one is dropped for the default:
///        1: the editor viewport became a dock and the default layout changed (#302).
constexpr int c_layoutVersion = 1;
} // namespace

EditorMainWindow::EditorMainWindow(const EditorMainWindowDeps& deps, QWidget* parent)
    : QMainWindow(parent)
    , m_commands(deps.commands)
    , m_log(deps.log)
    , m_viewport(new ViewportWidget(this)) // Qt parent–child: the window deletes them
    , m_sceneDock(new QDockWidget(u"Scene"_s, this))
    , m_console(new ConsoleDock(deps.console, deps.settings.value(u"editor.console.followNewest"_s).toBool(), this))
    , m_settingsDialog(new SettingsDialog(deps.commands, deps.settings, this))
    , m_exportDialog(new ExportDialog(deps.commands, this))
    , m_gameDock(new GameViewportDock(this))
    , m_inputSource(new QtInputSource(deps.input, this))
    , m_settings(deps.settings)
    , m_document(deps.document)
    , m_editor(deps.editor)
    , m_hierarchyDock(new HierarchyDock(deps.commands, deps.editor, deps.world, deps.log, this))
    , m_inspectorDock(new InspectorDock(deps.commands, deps.editor, deps.world, deps.log, this))
    , m_sceneSettingsDock(new SceneSettingsDock(deps.commands, deps.world, deps.log, this))
    , m_assetsDock(new AssetsDock(this))
    , m_debugDock(new DebugDock(deps.commands, deps.log, this))
    , m_statsDock(new StatsDock(deps.commands, this))
    , m_animationDock(new AnimationDock(deps.commands, deps.editor, deps.world, deps.log, this))
    , m_audioDock(new AudioDock(deps.commands, this))
    , m_inputDock(new InputDock(deps.commands, deps.input, this))
    , m_layersDock(new LayersDock(deps.commands, this))
    , m_renderGraphDock(new RenderGraphDock(deps.commands, deps.log, this))
{
    m_viewport->setObjectName(u"EditorViewport"_s);
    // The editor viewport is a dock like every other window (owner request): it can be closed, moved, and share its
    // place with the game view as a tab. The docks fill the window, so the central widget is an empty one with no
    // width. It has to be there: without one Qt takes the row above the bottom docks for full already, and the bottom
    // docks could be dragged taller but never shorter (owner report 2026-12-26).
    auto* const middle = new QWidget(this);
    middle->setObjectName(u"EmptyMiddle"_s);
    middle->setMaximumWidth(0);
    setCentralWidget(middle);
    m_sceneDock->setObjectName(u"SceneDock"_s);
    m_sceneDock->setWidget(m_viewport);
    // The bottom docks run under the left and middle ones; the right side has the window's full height, as in Unity.
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    // Tabs of docks stacked in one place go on top (owner request), as in most editors; Qt's default is below.
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    // GroupedDragging: a dock's tab can be dragged out of its tab bar, to another place or to float, and a group's
    // title bar moves the whole group. Without it Qt only reorders tabs, and a tabbed dock, whose own title bar is
    // hidden (updateDockTitles()), couldn't be moved at all (owner report 2026-11-28). Nested docks: a dock can go
    // beside another inside one area, not only along the window's edges.
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks |
                   QMainWindow::GroupedDragging);
    // Scrolling a panel mustn't edit the fields it passes over (owner request): value widgets take the wheel only when
    // focused. On the application, so dialogs and every dock get it; removed when the window (its parent) goes.
    qApp->installEventFilter(new WheelGuard(this));
    if (deps.tilePainter != nullptr)
    {
        // The Tile palette: the selected Tilemap's tiles and the paint tools.
        AssetCommands* const assets = deps.assets;
        m_tilePaletteDock = new TilePaletteDock(
            {.commands = deps.commands,
             .editor = deps.editor,
             .world = deps.world,
             .painter = *deps.tilePainter,
             .picture = assets != nullptr
                            ? std::function<Result<QImage>(const QString&)>{[assets](const QString& texture)
                                                                            {
                                                                                return assets->textureMip(texture, 0);
                                                                            }}
                            : std::function<Result<QImage>(const QString&)>{},
             .log = deps.log},
            this);
    }
    applyDefaultLayout();
    // Minimum sizes (owner request): a panel can't be squeezed until it stops working. The Inspector and Scene
    // settings also keep their width to their fields (their build()).
    m_viewport->setMinimumSize(320, 200); // room for the gizmo and the view-axis corner
    m_gameDock->setMinimumSize(240, 160);
    m_hierarchyDock->setMinimumSize(180, 140);
    m_assetsDock->setMinimumSize(180, 140);
    m_inspectorDock->setMinimumHeight(160);
    m_sceneSettingsDock->setMinimumHeight(160);
    m_console->setMinimumSize(320, 110);
    m_debugDock->setMinimumHeight(160);
    m_statsDock->setMinimumSize(240, 110);
    m_animationDock->setMinimumSize(280, 160);
    m_audioDock->setMinimumSize(280, 160);
    m_inputDock->setMinimumSize(280, 160);
    m_layersDock->setMinimumSize(280, 160);
    m_renderGraphDock->setMinimumSize(320, 200);
    m_assetsDock->setProject(QString::fromStdString(m_document.projectFolder().string()));
    m_assetsDock->onActivate([this](const QString& path) { activateAsset(path); });
    m_assetsDock->onMenu([this](const QString& path, const QPoint& at) { showAssetMenu(path, at); });
    m_hierarchyDock->onMenu([this](const QString& id, bool inPrefab, const QPoint& at)
                            { showEntityMenu(id, inPrefab, at); });
    m_hierarchyDock->onFilesDropped(
        [this](const QStringList& files, const QString& onto)
        {
            for (const QString& file : files)
            {
                if (const QString path = m_document.projectPath(file.toStdWString()); !path.isEmpty())
                {
                    tryRun(u"prefab.place"_s, {{u"prefab"_s, path}, {u"parent"_s, onto}});
                }
                else
                {
                    MEOW2_LOG_WARN(m_log, "{} is outside the project folder", file.toStdString());
                }
            }
        });
    m_assetCommands = deps.assets;
    // How the window asks; tests replace both (setUnsavedPrompt(), setSaveAsPrompt()).
    m_askUnsaved = [this]
    {
        const QMessageBox::StandardButton answer =
            QMessageBox::question(this, u"Unsaved changes"_s, u"Save the changes to the scene first?"_s,
                                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return answer == QMessageBox::Save      ? UnsavedAnswer::Save
               : answer == QMessageBox::Discard ? UnsavedAnswer::Discard
                                                : UnsavedAnswer::Cancel;
    };
    m_askScriptLanguage = [this](bool newProject) -> std::optional<Scripting::ScriptLanguage>
    {
        const QStringList names{u"Lua"_s, u"C#"_s};
        bool chosen = false;
        const QString answer = QInputDialog::getItem(
            this, newProject ? u"New project"_s : u"Script language"_s,
            newProject ? u"Every script of the project is written in one language, and it can't be changed later.\n"
                         u"Scripts in:"_s
                       : u"This project has no script language yet. Every script of a project is written in one "
                         u"language, and it can't be changed later.\nScripts in:"_s,
            names, 0, false, &chosen);
        if (!chosen)
        {
            return std::nullopt;
        }
        return answer == names[1] ? Scripting::ScriptLanguage::CSharp : Scripting::ScriptLanguage::Lua;
    };
    // An older project without a language asks once, when the window is up; never in tests or headless runs, which
    // have no one to answer (agents use project.setScriptLanguage).
    if (QGuiApplication::platformName() != u"offscreen"_s)
    {
        QTimer::singleShot(0, this, [this] { ensureScriptLanguage(); });
    }
    m_pickSaveAs = [this]
    {
        // Scenes go in the project's Scenes/ folder unless chosen otherwise.
        const QString file = QFileDialog::getSaveFileName(
            this, u"Save scene as"_s, QString::fromStdString((m_document.projectFolder() / "Scenes").string()),
            u"Meow2 scene (*.m2scene)"_s);
        return file.isEmpty() ? QString{} : m_document.projectPath(file.toStdWString());
    };
    // A saved layout puts the docks back where the user left them; the defaults above are the first run's.
    if (const std::string layout = deps.settings.config().getString(c_layoutKey, ""); !layout.empty())
    {
        if (restoreState(QByteArray::fromBase64(QByteArray::fromStdString(layout)), c_layoutVersion))
        {
            m_sizeDocks = false; // its sizes are the user's
        }
    }
    m_inputSource->watch(m_viewport);
    m_inputSource->watch(&m_gameDock->viewport());
    m_viewports = std::make_unique<ViewportController>(ViewportControllerDeps{.commands = deps.commands,
                                                                              .settings = deps.settings,
                                                                              .world = deps.world,
                                                                              .sceneEditor = deps.editor,
                                                                              .input = deps.input,
                                                                              .inputSource = *m_inputSource,
                                                                              .renderer = deps.renderer,
                                                                              .editorViewport = *m_viewport,
                                                                              .gameViewport = m_gameDock->viewport(),
                                                                              .log = deps.log,
                                                                              .headlessSize = deps.headlessSize,
                                                                              .tilePainter = deps.tilePainter,
                                                                              .navigation = deps.navigation});
    m_inputCommands = std::make_unique<InputCommands>(
        InputCommandsDeps{.commands = deps.commands, .document = deps.document, .log = deps.log});
    m_layerCommands = std::make_unique<LayerCommands>(
        LayerCommandsDeps{.commands = deps.commands, .document = deps.document, .log = deps.log});
    m_playMode = std::make_unique<PlayMode>(
        PlayModeDeps{.commands = deps.commands,
                     .history = deps.commands.history(),
                     .world = deps.world,
                     .jobs = deps.world.jobs(),
                     .physics = deps.physics,
                     .log = deps.log,
                     .input = &deps.input,
                     .physics2D = deps.physics2D,
                     .dotnet = deps.dotnet,
                     .audio = deps.audio,
                     .sounds = deps.sounds,
                     .projectLanguage = [this] { return m_document.projectLanguage(); },
                     .inputActions = [this] { return m_document.project().actions; },
                     .collisionLayers = [this] { return m_document.project().collisionLayers; },
                     .navigation = deps.navigation,
                     .freshGpu = [this] { return m_document.freshGpu(); },
                     .gpuLoading = deps.renderer != nullptr
                                       ? Game::gpuLoading([renderer = deps.renderer] { return renderer; }, deps.log)
                                       : Game::GpuLoading{},
                     .files = &deps.world.assets().files(),
                     .project =
                         [this]
                     {
                         return PlayedProject{.mount = m_document.mount(),
                                              .folder = m_document.projectFolder(),
                                              .scene = m_document.scenePath().toStdString(),
                                              .loadingScene = m_document.project().loadingScene};
                     }});
    connect(&m_gameDock->aspectRatioBox(), &QComboBox::activated, this,
            [this](int index)
            {
                run(u"viewport.setAspectRatio"_s,
                    {{u"ratio"_s, m_gameDock->aspectRatioBox().itemData(index).toString()}});
            });
    connect(
        &m_gameDock->renderScaleBox(), &QComboBox::activated, this, [this](int index)
        { run(u"viewport.setRenderScale"_s, {{u"percent"_s, m_gameDock->renderScaleBox().itemData(index).toInt()}}); });
    connect(&m_gameDock->antiAliasingBox(), &QComboBox::activated, this,
            [this](int index)
            {
                run(u"viewport.setAntiAliasing"_s,
                    {{u"mode"_s, m_gameDock->antiAliasingBox().itemData(index).toString()}});
            });
    connect(
        &m_gameDock->upscalingBox(), &QComboBox::activated, this, [this](int index)
        { run(u"viewport.setUpscaling"_s, {{u"method"_s, m_gameDock->upscalingBox().itemData(index).toString()}}); });
    connect(&m_gameDock->upscalingQualityBox(), &QComboBox::activated, this,
            [this](int index)
            {
                run(u"viewport.setUpscaling"_s,
                    {{u"quality"_s, m_gameDock->upscalingQualityBox().itemData(index).toString()}});
            });
    registerViewCommands();
    createMenusAndToolbar(deps.navigation);
    refreshActions();
}

EditorMainWindow::~EditorMainWindow()
{
    m_playMode.reset();  // stops playing first: the scene goes back as it was
    m_viewports.reset(); // removes its commands while the widgets it uses still exist
    m_commands.remove(u"view.showPanel");
    m_commands.remove(u"view.panels");
    m_commands.remove(u"view.resetLayout");
    m_commands.remove(u"asset.open");
}

void EditorMainWindow::tick(float deltaSeconds)
{
    if (m_sizeDocks && isVisible())
    {
        m_sizeDocks = false;
        sizeDefaultLayout();
    }
    m_console->tick();
    m_hierarchyDock->refresh();
    m_inspectorDock->refresh();
    m_sceneSettingsDock->refresh();
    m_animationDock->refresh(static_cast<float>(deltaSeconds)); // before the tick: its preview shows in this frame
    m_viewports->tick(deltaSeconds);
    m_debugDock->refresh(); // after the tick: a command run there shows at once
    m_statsDock->refresh();
    m_audioDock->refresh();
    m_inputDock->refresh();
    m_layersDock->refresh();
    if (m_tilePaletteDock != nullptr)
    {
        m_tilePaletteDock->refresh();
    }
    m_renderGraphDock->refresh();
    if (m_exportDialog->isVisible())
    {
        m_exportDialog->refresh();
    }
    // The open texture and material windows show edits made elsewhere (undo, an agent).
    for (const AssetEditor& editor : std::as_const(m_assetEditors))
    {
        if (editor.dock != nullptr && editor.dock->isVisible())
        {
            editor.refresh();
        }
    }
    refreshActions();
}

void EditorMainWindow::saveLayout()
{
    m_settings.config().setString(c_layoutKey, saveState(c_layoutVersion).toBase64().toStdString());
}

GameViewportDock& EditorMainWindow::gameDock()
{
    return *m_gameDock;
}

PlayMode& EditorMainWindow::playMode()
{
    return *m_playMode;
}

ViewportController& EditorMainWindow::viewports()
{
    return *m_viewports;
}

void EditorMainWindow::applyDefaultLayout()
{
    // The docks that share each place, in tab order, the one in front first.
    const std::vector<QDockWidget*> left{m_hierarchyDock};
    const std::vector<QDockWidget*> middle{m_sceneDock, m_gameDock};
    const std::vector<QDockWidget*> right{m_inspectorDock, m_sceneSettingsDock, m_debugDock, m_tilePaletteDock};
    const std::vector<QDockWidget*> bottom{m_assetsDock,      m_console,   m_animationDock, m_statsDock,
                                           m_renderGraphDock, m_audioDock, m_inputDock,     m_layersDock};
    for (const std::vector<QDockWidget*>* group : {&left, &middle, &right, &bottom})
    {
        for (QDockWidget* dock : *group)
        {
            if (dock != nullptr && dockWidgetArea(dock) != Qt::NoDockWidgetArea) // not on the first call
            {
                dock->setFloating(false);
                removeDockWidget(dock); // hides it too
            }
        }
    }
    // The middle is in the left area, beside the Hierarchy: the central widget is empty and has no width.
    addDockWidget(Qt::LeftDockWidgetArea, m_hierarchyDock);
    splitDockWidget(m_hierarchyDock, m_sceneDock, Qt::Horizontal);
    addDockWidget(Qt::RightDockWidgetArea, m_inspectorDock);
    addDockWidget(Qt::BottomDockWidgetArea, m_assetsDock);
    // Qt stacks a dock only with one that isn't hidden, so on a reset each is shown before the next joins it. New docks
    // aren't hidden, only not shown yet. Those that start closed are hidden at the end, so they keep their place:
    // opened, they come up as a tab there.
    const auto unhide = [](QDockWidget& dock)
    {
        if (dock.isHidden() && dock.testAttribute(Qt::WA_WState_ExplicitShowHide))
        {
            dock.show();
        }
    };
    for (QDockWidget* dock : {static_cast<QDockWidget*>(m_hierarchyDock), m_sceneDock,
                              static_cast<QDockWidget*>(m_inspectorDock), static_cast<QDockWidget*>(m_assetsDock)})
    {
        unhide(*dock);
    }
    for (const std::vector<QDockWidget*>* group : {&middle, &right, &bottom})
    {
        QDockWidget* last = group->front();
        for (QDockWidget* dock : *group)
        {
            if (dock != nullptr && dock != last)
            {
                tabifyDockWidget(last, dock);
                unhide(*dock);
                last = dock;
            }
        }
    }
    for (QDockWidget* dock : {static_cast<QDockWidget*>(m_sceneSettingsDock), static_cast<QDockWidget*>(m_debugDock),
                              static_cast<QDockWidget*>(m_tilePaletteDock), static_cast<QDockWidget*>(m_statsDock),
                              static_cast<QDockWidget*>(m_renderGraphDock), static_cast<QDockWidget*>(m_audioDock),
                              static_cast<QDockWidget*>(m_inputDock), static_cast<QDockWidget*>(m_layersDock),
                              static_cast<QDockWidget*>(m_animationDock)})
    {
        if (dock != nullptr)
        {
            dock->hide();
        }
    }
    m_sceneDock->raise();
    m_assetsDock->raise();
    m_inspectorDock->raise();
    if (!isVisible())
    {
        // Stacking onto a dock alone in its area, Qt makes a second tab bar and forgets the first, which would then
        // show up over the docks with the window. Hidden, the forgotten ones stay so; Qt shows those it lays out.
        for (QTabBar* bar : findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))
        {
            bar->hide();
        }
    }
    m_sizeDocks = true;
}

void EditorMainWindow::sizeDefaultLayout()
{
    // About Unity's shares, within what stays usable on a small and a very wide window.
    const int side = std::clamp(width() * 16 / 100, 200, 340);
    const int inspector = std::clamp(width() * 22 / 100, 300, 460);
    resizeDocks({m_hierarchyDock, m_sceneDock, m_inspectorDock}, {side, width() - side - inspector, inspector},
                Qt::Horizontal);
    const int bottom = std::clamp(height() * 28 / 100, 160, 360);
    resizeDocks({m_sceneDock, m_assetsDock}, {height() - bottom, bottom}, Qt::Vertical);
}

void EditorMainWindow::makeDockTabsClosable()
{
    QList<QTabBar*> bars = findChildren<QTabBar*>(Qt::FindDirectChildrenOnly);
    for (QWidget* child : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
    {
        if (child->inherits("QDockWidgetGroupWindow")) // docks floating together have a window and tabs of their own
        {
            bars += child->findChildren<QTabBar*>(Qt::FindDirectChildrenOnly);
        }
    }
    for (QTabBar* bar : std::as_const(bars))
    {
        if (bar->tabsClosable())
        {
            continue;
        }
        bar->setTabsClosable(true);
        connect(bar, &QTabBar::tabCloseRequested, this,
                [this, bar](int index)
                {
                    // Qt keeps the dock's address in its tab. It's only compared with the docks there are, never
                    // followed, so a Qt that changes this closes nothing rather than crash.
                    const auto address = bar->tabData(index).value<quintptr>();
                    for (QDockWidget* dock : findChildren<QDockWidget*>())
                    {
                        if (reinterpret_cast<quintptr>(dock) == address)
                        {
                            dock->close(); // as the cross in a title bar: a panel hides, an asset window goes away
                            return;
                        }
                    }
                });
    }
}

void EditorMainWindow::followPlayMode()
{
    const bool playing = m_playMode->playing();
    if (playing == m_wasPlaying)
    {
        return;
    }
    m_wasPlaying = playing;
    if (playing && !m_gameDock->isHidden() && tabifiedDockWidgets(m_sceneDock).contains(m_gameDock))
    {
        // Only a game that was behind goes back behind on Stop.
        m_raisedGame = m_gameDock->viewport().visibleRegion().isEmpty();
        m_gameDock->raise();
        m_gameDock->viewport().setFocus(); // the keys go to the game at once
    }
    else if (!playing && m_raisedGame)
    {
        m_raisedGame = false;
        if (!m_sceneDock->isHidden())
        {
            m_sceneDock->raise();
            m_viewport->setFocus();
        }
    }
}

void EditorMainWindow::updateDockTitles()
{
    // Never while a mouse button is down: during a drag, Qt floats the dock (or tabs it, to preview a drop), and
    // swapping its title bar then ends the drag, so docks couldn't be moved anywhere (owner report 2026-11-28). The
    // titles catch up on the first frame after the button is released.
    if ((m_mouseButtons ? m_mouseButtons() : QGuiApplication::mouseButtons()) != Qt::NoButton)
    {
        return;
    }
    for (QDockWidget* dock : findChildren<QDockWidget*>(Qt::FindDirectChildrenOnly))
    {
        // Tab mates the user hasn't closed (a dock behind another tab isn't hidden, only not current).
        const QList<QDockWidget*> mates = tabifiedDockWidgets(dock);
        const bool tabbed = !dock->isFloating() &&
                            std::ranges::any_of(mates, [](const QDockWidget* mate) { return !mate->isHidden(); });
        // An empty widget as the title bar hides it; the dock still moves by dragging its tab.
        const bool hidden = dock->titleBarWidget() != nullptr;
        if (tabbed && !hidden)
        {
            dock->setTitleBarWidget(new QWidget(dock));
        }
        else if (!tabbed && hidden)
        {
            QWidget* empty = dock->titleBarWidget();
            dock->setTitleBarWidget(nullptr);
            empty->deleteLater();
        }
    }
}

void EditorMainWindow::refreshActions()
{
    updateDockTitles();
    makeDockTabsClosable();
    followPlayMode();
    for (const CommandAction& bound : m_commandActions)
    {
        bound.action->setEnabled(m_commands.isEnabled(bound.command));
    }
    m_playAction->setChecked(m_playMode->playing());
    m_playAction->setText(m_playMode->playing() ? u"Stop"_s : u"Play"_s);
    m_playAction->setToolTip(m_playMode->playing() ? u"Stop: put the scene back as it was before Play (Ctrl+P)"_s
                                                   : u"Play the scene's physics; Stop puts the scene back (Ctrl+P)"_s);
    m_pauseAction->setEnabled(m_playMode->playing());
    m_pauseAction->setChecked(m_playMode->paused());
    m_consoleAction->setChecked(m_console->isVisible());
    m_sceneAction->setChecked(m_sceneDock->isVisible());
    m_gameAction->setChecked(m_gameDock->isVisible());
    m_assetsAction->setChecked(m_assetsDock->isVisible());
    m_hierarchyAction->setChecked(m_hierarchyDock->isVisible());
    m_inspectorAction->setChecked(m_inspectorDock->isVisible());
    m_sceneSettingsAction->setChecked(m_sceneSettingsDock->isVisible());
    m_debugAction->setChecked(m_debugDock->isVisible());
    m_statsAction->setChecked(m_statsDock->isVisible());
    m_animationAction->setChecked(m_animationDock->isVisible());
    m_audioAction->setChecked(m_audioDock->isVisible());
    m_inputAction->setChecked(m_inputDock->isVisible());
    m_layersAction->setChecked(m_layersDock->isVisible());
    m_tilePaletteAction->setEnabled(m_tilePaletteDock != nullptr);
    m_tilePaletteAction->setChecked(m_tilePaletteDock != nullptr && m_tilePaletteDock->isVisible());
    m_renderGraphAction->setChecked(m_renderGraphDock->isVisible());
    // The title names the scene's file, with a * while it has unsaved changes.
    const QString name = m_document.scenePath().isEmpty() ? u"Untitled"_s : m_document.scenePath();
    const QString title = (m_document.editingPrefab() ? u"Prefab: "_s : QString{}) + name +
                          (m_document.hasUnsavedChanges() ? u"*"_s : QString{}) + u" — Meow2Editor"_s;
    m_closePrefabAction->setVisible(m_document.editingPrefab());
    if (windowTitle() != title)
    {
        setWindowTitle(title);
    }
    m_assetsDock->setProject(QString::fromStdString(m_document.projectFolder().string()));
    refreshRecent();
    m_orbitAction->setChecked(m_viewports->camera().mode() == CameraMode::Orbit);
    m_flyAction->setChecked(m_viewports->camera().mode() == CameraMode::Fly);
    const Gizmo& gizmo = m_viewports->gizmo();
    m_translateAction->setChecked(gizmo.mode() == GizmoMode::Translate);
    m_rotateAction->setChecked(gizmo.mode() == GizmoMode::Rotate);
    m_scaleAction->setChecked(gizmo.mode() == GizmoMode::Scale);
    m_localAction->setChecked(gizmo.space() == GizmoSpace::Local);
    m_snapAction->setChecked(m_viewports->snapping());
    m_view2DAction->setEnabled(m_viewports->scene2D());
    m_view2DAction->setChecked(m_viewports->scene2D() && m_viewports->view2D());
    m_uiViewAction->setChecked(m_viewports->uiView());
    // While the camera flies, W and E move it: the gizmo keys step aside so the viewport gets them.
    const bool flying = m_viewports->camera().flying();
    for (QAction* key : m_gizmoKeys)
    {
        key->setEnabled(!flying);
    }
    m_gameDock->showAspectRatio(m_viewports->aspectRatio());
    m_gameDock->showRenderScale(m_viewports->renderScalePercent());
    const std::string_view smoothing = Renderer::antiAliasingName(m_viewports->antiAliasing(true));
    m_gameDock->showAntiAliasing(QString::fromUtf8(smoothing.data(), static_cast<qsizetype>(smoothing.size())));
    const Renderer::UpscalingSettings upscaling = m_viewports->upscaling();
    const std::string_view method = Renderer::upscalingMethodName(upscaling.method);
    const std::string_view quality = Renderer::upscalingQualityName(upscaling.quality);
    m_gameDock->showUpscaling(QString::fromUtf8(method.data(), static_cast<qsizetype>(method.size())),
                              QString::fromUtf8(quality.data(), static_cast<qsizetype>(quality.size())));

    // The labels name the next step: "Undo Set position". Only rebuilt when the history changed.
    const UndoStack& history = m_commands.history();
    if (history.revision() != m_historyRevision)
    {
        m_historyRevision = history.revision();
        const QStringList undo = history.undoLabels();
        const QStringList redo = history.redoLabels();
        m_undoAction->setText(undo.isEmpty() ? u"Undo"_s : u"Undo "_s + undo.front());
        m_redoAction->setText(redo.isEmpty() ? u"Redo"_s : u"Redo "_s + redo.front());
    }
}

ViewportWidget& EditorMainWindow::viewport()
{
    return *m_viewport;
}

ConsoleDock& EditorMainWindow::console()
{
    return *m_console;
}

ExportDialog& EditorMainWindow::exportDialog()
{
    return *m_exportDialog;
}

SettingsDialog& EditorMainWindow::settingsDialog()
{
    return *m_settingsDialog;
}

QAction* EditorMainWindow::actionFor(const QString& command) const
{
    for (const CommandAction& bound : m_commandActions)
    {
        if (bound.command == command)
        {
            return bound.action;
        }
    }
    return nullptr;
}

QAction* EditorMainWindow::addCommandAction(const QString& text, const QString& command, const QJsonObject& parameters)
{
    auto* action = new QAction(text, this);
    connect(action, &QAction::triggered, this, [this, command, parameters] { run(command, parameters); });
    m_commandActions.push_back({.action = action, .command = command});
    return action;
}

void EditorMainWindow::run(const QString& command, const QJsonObject& parameters)
{
    if (const Result<QJsonValue> ran = m_commands.execute(command, parameters); !ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
    refreshActions(); // show the effect (labels, enabled state) at once, not a frame later
}

void EditorMainWindow::createMenusAndToolbar(NavigationCommands* navigation)
{
    // File actions that may ask first (unsaved changes, a file name) aren't plain command actions: they ask, then run
    // the SceneDocument's command.
    auto* newAction = new QAction(u"New scene"_s, this);
    newAction->setShortcut(QKeySequence::New);
    connect(newAction, &QAction::triggered, this, [this] { newScene(); });
    auto* new2DAction = new QAction(u"New 2D scene"_s, this);
    connect(new2DAction, &QAction::triggered, this, [this] { newScene(true); });
    auto* open = new QAction(u"Open scene…"_s, this);
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this,
            [this]
            {
                const QString file = QFileDialog::getOpenFileName(
                    this, u"Open scene"_s, QString::fromStdString(m_document.projectFolder().string()),
                    u"Meow2 scene (*.m2scene)"_s);
                if (!file.isEmpty())
                {
                    if (const QString path = m_document.projectPath(file.toStdWString()); !path.isEmpty())
                    {
                        openScene(path);
                    }
                    else
                    {
                        MEOW2_LOG_WARN(m_log,
                                       "{} is outside the project folder ({}); scenes are opened from the project",
                                       file.toStdString(), m_document.projectFolder().string());
                    }
                }
            });
    auto* save = new QAction(u"Save"_s, this);
    save->setShortcut(QKeySequence::Save);
    connect(save, &QAction::triggered, this, [this] { saveScene(); });
    auto* saveAs = new QAction(u"Save as…"_s, this);
    saveAs->setShortcut(QKeySequence::SaveAs);
    connect(saveAs, &QAction::triggered, this,
            [this]
            {
                if (const QString path = m_pickSaveAs ? m_pickSaveAs() : QString{}; !path.isEmpty())
                {
                    tryRun(u"scene.saveAs"_s, {{u"path"_s, path}});
                }
            });
    m_closePrefabAction = new QAction(u"← Back to the scene"_s, this);
    m_closePrefabAction->setToolTip(u"Close the prefab and go back to what was open before"_s);
    connect(m_closePrefabAction, &QAction::triggered, this, [this] { closePrefab(); });
    auto* newProject = new QAction(u"New project…"_s, this);
    connect(newProject, &QAction::triggered, this,
            [this]
            {
                // A name in a folder: the project is made there, with Assets/, Scenes/ and its project file.
                const QString folder = QFileDialog::getSaveFileName(
                    this, u"New project: choose a folder and a name"_s,
                    QString::fromStdString(m_document.projectFolder().parent_path().string()), QString{}, nullptr,
                    QFileDialog::ShowDirsOnly);
                if (folder.isEmpty())
                {
                    return;
                }
                const std::optional<Scripting::ScriptLanguage> language =
                    m_askScriptLanguage ? m_askScriptLanguage(true) : std::nullopt;
                if (language && resolveUnsaved())
                {
                    tryRun(u"project.open"_s,
                           {{u"path"_s, folder},
                            {u"discard"_s, true},
                            {u"scriptLanguage"_s, QString::fromUtf8(Scripting::scriptLanguageId(*language))}});
                }
            });
    auto* openProject = new QAction(u"Open project…"_s, this);
    connect(openProject, &QAction::triggered, this,
            [this]
            {
                const QString folder = QFileDialog::getExistingDirectory(
                    this, u"Open project folder"_s, QString::fromStdString(m_document.projectFolder().string()));
                if (!folder.isEmpty() && resolveUnsaved() &&
                    tryRun(u"project.open"_s, {{u"path"_s, folder}, {u"discard"_s, true}}))
                {
                    ensureScriptLanguage();
                }
            });
    auto* importModel = new QAction(u"Import model…"_s, this);
    connect(importModel, &QAction::triggered, this,
            [this]
            {
                const QString file = QFileDialog::getOpenFileName(
                    this, u"Import model"_s, QString::fromStdString(m_document.projectFolder().string()),
                    u"glTF model (*.gltf *.glb)"_s);
                if (file.isEmpty())
                {
                    return;
                }
                // A model outside the project is copied in first (with its folder): scenes only refer to what the
                // project holds, so it opens on another machine too.
                QString path = m_document.projectPath(file.toStdWString());
                if (path.isEmpty())
                {
                    Result<QString> copied = m_document.copyIntoProject(file.toStdWString());
                    if (!copied)
                    {
                        MEOW2_LOG_WARN(m_log, "Import model: {}", copied.error());
                        return;
                    }
                    path = *copied;
                }
                tryRun(u"asset.importModel"_s, {{u"path"_s, path}});
            });
    // Entity actions work on the selection; Delete and Ctrl+D act wherever focus is, unless a text box uses the key.
    auto* createEntity = new QAction(u"Create entity"_s, this);
    connect(createEntity, &QAction::triggered, this,
            [this]
            {
                const std::vector<EntityId> selected = m_editor.selection();
                tryRun(u"entity.create"_s,
                       {{u"name"_s, u"Entity"_s},
                        {u"parent"_s,
                         selected.empty() ? QString{} : QString::fromStdString(selected.front().uuid().toString())}});
            });
    auto* duplicate = new QAction(u"Duplicate"_s, this);
    duplicate->setShortcut(QKeySequence{u"Ctrl+D"_s});
    connect(duplicate, &QAction::triggered, this,
            [this]
            {
                for (const EntityId id : m_editor.selection())
                {
                    tryRun(u"entity.duplicate"_s, {{u"id"_s, QString::fromStdString(id.uuid().toString())}});
                }
            });
    auto* deleteEntity = new QAction(u"Delete"_s, this);
    deleteEntity->setShortcut(QKeySequence::Delete);
    connect(deleteEntity, &QAction::triggered, this,
            [this]
            {
                for (const EntityId id : m_editor.selection())
                {
                    if (m_editor.find(id) == entt::null)
                    {
                        continue; // gone with a selected parent
                    }
                    tryRun(u"entity.delete"_s, {{u"id"_s, QString::fromStdString(id.uuid().toString())}});
                }
            });
    m_hierarchyAction = new QAction(u"Hierarchy"_s, this);
    m_hierarchyAction->setCheckable(true);
    connect(m_hierarchyAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_hierarchyPanel}, {u"visible"_s, shown}}); });
    m_inspectorAction = new QAction(u"Inspector"_s, this);
    m_inspectorAction->setCheckable(true);
    connect(m_inspectorAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_inspectorPanel}, {u"visible"_s, shown}}); });
    m_sceneSettingsAction = new QAction(u"Scene settings"_s, this);
    m_sceneSettingsAction->setCheckable(true);
    connect(m_sceneSettingsAction, &QAction::triggered, this, [this](bool shown)
            { run(u"view.showPanel"_s, {{u"panel"_s, c_sceneSettingsPanel}, {u"visible"_s, shown}}); });
    m_debugAction = new QAction(u"Debug"_s, this);
    m_debugAction->setCheckable(true);
    connect(m_debugAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_debugPanel}, {u"visible"_s, shown}}); });
    m_statsAction = new QAction(u"Stats"_s, this);
    m_statsAction->setCheckable(true);
    connect(m_statsAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_statsPanel}, {u"visible"_s, shown}}); });
    m_animationAction = new QAction(u"Animation"_s, this);
    m_animationAction->setCheckable(true);
    connect(m_animationAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_animationPanel}, {u"visible"_s, shown}}); });
    m_audioAction = new QAction(u"Audio"_s, this);
    m_audioAction->setCheckable(true);
    connect(m_audioAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_audioPanel}, {u"visible"_s, shown}}); });
    m_inputAction = new QAction(u"Input"_s, this);
    m_inputAction->setCheckable(true);
    connect(m_inputAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_inputPanel}, {u"visible"_s, shown}}); });
    m_layersAction = new QAction(u"Layers"_s, this);
    m_layersAction->setCheckable(true);
    connect(m_layersAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_layersPanel}, {u"visible"_s, shown}}); });
    m_tilePaletteAction = new QAction(u"Tile palette"_s, this);
    m_tilePaletteAction->setCheckable(true);
    connect(m_tilePaletteAction, &QAction::triggered, this, [this](bool shown)
            { run(u"view.showPanel"_s, {{u"panel"_s, c_tilePalettePanel}, {u"visible"_s, shown}}); });
    m_renderGraphAction = new QAction(u"Render graph"_s, this);
    m_renderGraphAction->setCheckable(true);
    connect(m_renderGraphAction, &QAction::triggered, this, [this](bool shown)
            { run(u"view.showPanel"_s, {{u"panel"_s, c_renderGraphPanel}, {u"visible"_s, shown}}); });
    // File → Scene settings… opens the dock (the scene's sun and exposure live with the scene, not on an entity).
    QAction* sceneSettings = addCommandAction(u"Scene settings…"_s, u"view.showPanel"_s,
                                              {{u"panel"_s, c_sceneSettingsPanel}, {u"visible"_s, true}});
    m_assetsAction = new QAction(u"Assets"_s, this);
    m_assetsAction->setCheckable(true);
    connect(m_assetsAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_assetsPanel}, {u"visible"_s, shown}}); });
    m_undoAction = addCommandAction(u"Undo"_s, u"edit.undo"_s);
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_redoAction = addCommandAction(u"Redo"_s, u"edit.redo"_s);
    m_redoAction->setShortcut(QKeySequence::Redo);
    QAction* settings =
        addCommandAction(u"Settings…"_s, u"view.showPanel"_s, {{u"panel"_s, c_settingsPanel}, {u"visible"_s, true}});
    settings->setShortcut(QKeySequence{u"Ctrl+,"_s}); // QKeySequence::Preferences has no binding on Windows

    QAction* exportGame =
        addCommandAction(u"Export game…"_s, u"view.showPanel"_s, {{u"panel"_s, c_exportPanel}, {u"visible"_s, true}});

    // The console toggle is checkable, so its parameter depends on the new state: it isn't a fixed command action.
    m_consoleAction = new QAction(u"Console"_s, this);
    m_consoleAction->setCheckable(true);
    connect(m_consoleAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_consolePanel}, {u"visible"_s, shown}}); });
    m_sceneAction = new QAction(u"Scene view"_s, this);
    m_sceneAction->setCheckable(true);
    connect(m_sceneAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_scenePanel}, {u"visible"_s, shown}}); });
    m_gameAction = new QAction(u"Game view"_s, this);
    m_gameAction->setCheckable(true);
    connect(m_gameAction, &QAction::triggered, this,
            [this](bool shown) { run(u"view.showPanel"_s, {{u"panel"_s, c_gamePanel}, {u"visible"_s, shown}}); });

    // F frames the scene, but only while the editor viewport has focus: typed into a dock, F is just a letter.
    QAction* focus = addCommandAction(u"Frame selection"_s, u"viewport.focus"_s); // or the scene, with nothing selected
    focus->setShortcut(QKeySequence{Qt::Key_F});
    focus->setShortcutContext(Qt::WidgetShortcut);
    m_viewport->addAction(focus);
    m_orbitAction = addCommandAction(u"Orbit camera"_s, u"viewport.setCameraMode"_s, {{u"mode"_s, u"orbit"_s}});
    m_flyAction = addCommandAction(u"Fly camera"_s, u"viewport.setCameraMode"_s, {{u"mode"_s, u"fly"_s}});
    auto* modes = new QActionGroup(this);
    for (QAction* mode : {m_orbitAction, m_flyAction})
    {
        mode->setCheckable(true);
        modes->addAction(mode);
    }

    // Gizmo modes, as in Unity: W move, E rotate, R scale. The toolbar and menu items have no shortcut of their own:
    // a Qt shortcut takes its key before the viewport sees it, so W and E would never reach the flying camera (WASD,
    // QE). The keys are separate actions on the viewport instead, switched off while the camera flies
    // (refreshActions()).
    const auto gizmoAction = [this](const QString& text, const QString& mode, Qt::Key key)
    {
        auto* action = new QAction(text, this);
        action->setCheckable(true);
        action->setToolTip(u"%1 (%2)"_s.arg(text, QKeySequence{key}.toString()));
        connect(action, &QAction::triggered, this, [this, mode] { run(u"viewport.setGizmo"_s, {{u"mode"_s, mode}}); });
        auto* shortcut = new QAction(text + u" (key)"_s, this);
        shortcut->setObjectName(u"GizmoKey"_s + QKeySequence{key}.toString());
        shortcut->setShortcut(QKeySequence{key});
        shortcut->setShortcutContext(Qt::WidgetShortcut);
        connect(shortcut, &QAction::triggered, this,
                [this, mode] { run(u"viewport.setGizmo"_s, {{u"mode"_s, mode}}); });
        m_viewport->addAction(shortcut);
        m_gizmoKeys.push_back(shortcut);
        return action;
    };
    m_translateAction = gizmoAction(u"Move"_s, u"translate"_s, Qt::Key_W);
    m_rotateAction = gizmoAction(u"Rotate"_s, u"rotate"_s, Qt::Key_E);
    m_scaleAction = gizmoAction(u"Scale"_s, u"scale"_s, Qt::Key_R);
    m_localAction = new QAction(u"Local axes"_s, this);
    m_localAction->setCheckable(true);
    m_localAction->setToolTip(u"Move and rotate along the entity's own axes instead of the world's"_s);
    connect(m_localAction, &QAction::triggered, this,
            [this](bool local) { run(u"viewport.setGizmo"_s, {{u"space"_s, local ? u"local"_s : u"world"_s}}); });
    // Play / Stop (Ctrl+P): one button, which runs play.start or play.stop.
    m_playAction = new QAction(u"Play"_s, this);
    m_playAction->setCheckable(true);
    m_playAction->setIcon(transportIcon(TransportShape::Play, TransportShape::Stop));
    m_playAction->setShortcut(QKeySequence{Qt::CTRL | Qt::Key_P});
    m_playAction->setToolTip(u"Play the scene's physics; Stop puts the scene back as it was (Ctrl+P)"_s);
    connect(m_playAction, &QAction::triggered, this,
            [this] { run(m_playMode->playing() ? u"play.stop"_s : u"play.start"_s, {}); });
    addAction(m_playAction); // the shortcut works wherever the focus is in the window
    // Pause (Ctrl+Shift+P, as in Unity): checked while paused; only while playing.
    m_pauseAction = new QAction(u"Pause"_s, this);
    m_pauseAction->setCheckable(true);
    m_pauseAction->setIcon(transportIcon(TransportShape::Pause, TransportShape::Pause));
    m_pauseAction->setShortcut(QKeySequence{Qt::CTRL | Qt::SHIFT | Qt::Key_P});
    m_pauseAction->setToolTip(u"Pause the scene while it plays; press again to resume (Ctrl+Shift+P)"_s);
    connect(m_pauseAction, &QAction::triggered, this,
            [this](bool pause) { run(pause ? u"play.pause"_s : u"play.resume"_s, {}); });
    addAction(m_pauseAction);

    m_snapAction = new QAction(u"Snap"_s, this);
    m_snapAction->setCheckable(true);
    m_snapAction->setToolTip(u"Snap to the steps in Settings (or hold Ctrl while dragging)"_s);
    connect(m_snapAction, &QAction::triggered, this,
            [this](bool snap) { run(u"viewport.setGizmo"_s, {{u"snap"_s, snap}}); });
    // The 2D view (as Unity's 2D button): in a 2D scene, off lets the camera orbit and fly to see depth.
    m_view2DAction = new QAction(u"2D"_s, this);
    m_view2DAction->setObjectName(u"View2DAction"_s);
    m_view2DAction->setCheckable(true);
    m_view2DAction->setToolTip(u"2D view: the scene from the front, flat. Off, the camera orbits and flies as in 3D, "
                               u"to see and change how far back things are (2D scenes only)"_s);
    connect(m_view2DAction, &QAction::triggered, this,
            [this](bool twoD) { run(u"viewport.set2DView"_s, {{u"enabled"_s, twoD}}); });
    m_uiViewAction = new QAction(u"UI"_s, this);
    m_uiViewAction->setObjectName(u"UiViewAction"_s);
    m_uiViewAction->setCheckable(true);
    m_uiViewAction->setToolTip(u"UI view: the game screen with its UI, to move, resize and anchor elements with the "
                               u"Rect tool. Wheel zooms, middle or right button pans."_s);
    connect(m_uiViewAction, &QAction::triggered, this,
            [this](bool on) { run(u"viewport.setUiView"_s, {{u"enabled"_s, on}}); });

    QMenu* file = menuBar()->addMenu(u"&File"_s);
    file->addAction(newAction);
    file->addAction(new2DAction);
    file->addAction(open);
    m_recentMenu = file->addMenu(u"Open recent"_s);
    file->addAction(save);
    file->addAction(saveAs);
    file->addSeparator();
    file->addAction(newProject);
    file->addAction(openProject);
    file->addAction(importModel);
    file->addAction(exportGame);
    file->addSeparator();
    file->addAction(sceneSettings);
    file->addAction(settings);
    QMenu* edit = menuBar()->addMenu(u"&Edit"_s);
    edit->addAction(m_undoAction);
    edit->addAction(m_redoAction);
    edit->addSeparator();
    edit->addAction(createEntity);
    QMenu* createLight = edit->addMenu(u"Create light"_s);
    createLight->addAction(addCommandAction(u"Point light"_s, u"light.create"_s, {{u"kind"_s, u"point"_s}}));
    createLight->addAction(addCommandAction(u"Spot light"_s, u"light.create"_s, {{u"kind"_s, u"spot"_s}}));
    createLight->addAction(addCommandAction(u"Global light (2D)"_s, u"light.create"_s, {{u"kind"_s, u"global"_s}}));
    QMenu* createStar = edit->addMenu(u"Create star"_s);
    for (const StarKind& kind : starKinds())
    {
        createStar->addAction(addCommandAction(
            QString::fromUtf8(kind.label.data(), static_cast<qsizetype>(kind.label.size())), u"star.create"_s,
            {{u"kind"_s, QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size()))}}));
    }
    QMenu* createNebula = edit->addMenu(u"Create nebula"_s);
    for (const NebulaKind& kind : nebulaKinds())
    {
        createNebula->addAction(addCommandAction(
            QString::fromUtf8(kind.label.data(), static_cast<qsizetype>(kind.label.size())), u"nebula.create"_s,
            {{u"kind"_s, QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size()))}}));
    }
    QMenu* createEffect = edit->addMenu(u"Create effect"_s);
    for (const EffectKind& kind : effectKinds())
    {
        createEffect->addAction(addCommandAction(
            QString::fromUtf8(kind.label.data(), static_cast<qsizetype>(kind.label.size())), u"effect.create"_s,
            {{u"kind"_s, QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size()))}}));
    }
    // Game UI: elements go under the scene's first canvas, which is made when there's none (ui.create).
    QMenu* createUi = edit->addMenu(u"Create UI"_s);
    for (const auto& [label, kind] :
         {std::pair{u"Canvas"_s, u"canvas"_s}, std::pair{u"Image"_s, u"image"_s}, std::pair{u"Text"_s, u"text"_s},
          std::pair{u"Rect"_s, u"rect"_s}, std::pair{u"Button"_s, u"button"_s}, std::pair{u"Toggle"_s, u"toggle"_s},
          std::pair{u"Slider"_s, u"slider"_s}, std::pair{u"Progress bar"_s, u"progressBar"_s},
          std::pair{u"Input field"_s, u"inputField"_s}, std::pair{u"Scroll view"_s, u"scrollView"_s},
          std::pair{u"Drop-down"_s, u"dropdown"_s}, std::pair{u"Arc"_s, u"arc"_s},
          std::pair{u"Brackets"_s, u"brackets"_s}, std::pair{u"Target marker"_s, u"targetMarker"_s},
          std::pair{u"Canvas in the world"_s, u"worldCanvas"_s}})
    {
        createUi->addAction(addCommandAction(label, u"ui.create"_s, {{u"kind"_s, kind}}));
    }
    edit->addAction(duplicate);
    edit->addAction(deleteEntity);
    QMenu* view = menuBar()->addMenu(u"&View"_s);
    view->addAction(focus);
    view->addSeparator();
    view->addAction(m_orbitAction);
    view->addAction(m_flyAction);
    view->addSeparator();
    view->addAction(m_translateAction);
    view->addAction(m_rotateAction);
    view->addAction(m_scaleAction);
    view->addAction(m_localAction);
    view->addAction(m_snapAction);
    view->addAction(m_view2DAction);
    view->addAction(m_uiViewAction);
    view->addSeparator();
    // F9 anywhere in the window, as in Meow2Renderer: keeps the next frame (the Render graph dock shows it).
    QAction* captureFrame = addCommandAction(u"Capture frame"_s, u"capture.frame"_s);
    captureFrame->setShortcut(QKeySequence{Qt::Key_F9});
    addAction(captureFrame);
    view->addAction(captureFrame);
    // F3 as in Meow2Renderer and the player: the next of off, counter and full.
    QAction* overlay = addCommandAction(u"Performance overlay"_s, u"debug.setOverlay"_s);
    overlay->setShortcut(QKeySequence{Qt::Key_F3});
    addAction(overlay);
    view->addAction(overlay);
    if (navigation != nullptr)
    {
        QMenu* navigationMenu = view->addMenu(u"Navigation"_s);
        QAction* show = addCommandAction(u"Show navigation mesh"_s, u"navigation.show"_s);
        show->setCheckable(true);
        navigationMenu->addAction(show);
        navigationMenu->addAction(addCommandAction(u"Bake navigation mesh"_s, u"navigation.bake"_s));
        navigationMenu->addAction(addCommandAction(u"Clear baked mesh"_s, u"navigation.clear"_s));
        // Commands change it from elsewhere too (agents), so it's looked up when the menu opens.
        connect(navigationMenu, &QMenu::aboutToShow, show,
                [show, navigation] { show->setChecked(navigation->shown()); });
    }
    view->addSeparator();
    view->addAction(m_playAction);
    view->addAction(m_pauseAction);
    QMenu* window = menuBar()->addMenu(u"&Window"_s);
    window->addAction(m_sceneAction);
    window->addAction(m_gameAction);
    window->addAction(m_hierarchyAction);
    window->addAction(m_inspectorAction);
    window->addAction(m_assetsAction);
    window->addAction(m_consoleAction);
    window->addSeparator();
    window->addAction(m_sceneSettingsAction);
    window->addAction(m_animationAction);
    window->addAction(m_debugAction);
    window->addAction(m_statsAction);
    window->addAction(m_audioAction);
    window->addAction(m_inputAction);
    window->addAction(m_layersAction);
    window->addAction(m_tilePaletteAction);
    window->addAction(m_renderGraphAction);
    window->addSeparator();
    window->addAction(addCommandAction(u"Reset layout"_s, u"view.resetLayout"_s));
    QMenu* help = menuBar()->addMenu(u"&Help"_s);
    // The line that connects Claude Code to this editor (its address and token); greyed out without --mcp.
    help->addAction(addCommandAction(u"Copy MCP setup"_s, u"mcp.copySetup"_s));

    QToolBar* toolbar = addToolBar(u"Main"_s);
    toolbar->setObjectName(u"MainToolbar"_s);
    toolbar->setMovable(false);
    toolbar->addAction(save);
    toolbar->addSeparator();
    toolbar->addAction(m_undoAction);
    toolbar->addAction(m_redoAction);
    toolbar->addSeparator();
    toolbar->addAction(m_translateAction);
    toolbar->addAction(m_rotateAction);
    toolbar->addAction(m_scaleAction);
    toolbar->addAction(m_localAction);
    toolbar->addAction(m_snapAction);
    toolbar->addSeparator();
    toolbar->addAction(m_view2DAction);
    toolbar->addAction(m_uiViewAction);
    toolbar->addSeparator();
    toolbar->addAction(m_closePrefabAction);
    toolbar->addAction(m_playAction);
    toolbar->addAction(m_pauseAction);
    toolbar->addSeparator();
    // The Window menu again, a click away: which windows are open, and the closed ones to open (owner request).
    auto* windows = new QToolButton(toolbar);
    windows->setObjectName(u"WindowsButton"_s);
    windows->setText(u"Windows"_s);
    windows->setToolTip(u"Open or close the editor's windows, or put them back where they were at first."_s);
    windows->setPopupMode(QToolButton::InstantPopup);
    windows->setMenu(window);
    toolbar->addWidget(windows);
    toolbar->addAction(settings);
}

QWidget* EditorMainWindow::panelWidget(const QString& name) const
{
    const std::pair<QLatin1StringView, QWidget*> panels[] = {{c_assetsPanel, m_assetsDock},
                                                             {c_animationPanel, m_animationDock},
                                                             {c_audioPanel, m_audioDock},
                                                             {c_consolePanel, m_console},
                                                             {c_debugPanel, m_debugDock},
                                                             {c_exportPanel, m_exportDialog},
                                                             {c_gamePanel, m_gameDock},
                                                             {c_hierarchyPanel, m_hierarchyDock},
                                                             {c_inputPanel, m_inputDock},
                                                             {c_inspectorPanel, m_inspectorDock},
                                                             {c_layersPanel, m_layersDock},
                                                             {c_renderGraphPanel, m_renderGraphDock},
                                                             {c_scenePanel, m_sceneDock},
                                                             {c_sceneSettingsPanel, m_sceneSettingsDock},
                                                             {c_settingsPanel, m_settingsDialog},
                                                             {c_statsPanel, m_statsDock},
                                                             {c_tilePalettePanel, m_tilePaletteDock}};
    const auto* const found = std::ranges::find(panels, name, &std::pair<QLatin1StringView, QWidget*>::first);
    return found != std::ranges::end(panels) ? found->second : nullptr;
}

void EditorMainWindow::registerViewCommands()
{
    QJsonObject panel = propertySchema(u"string"_s, u"Which panel."_s);
    const QJsonArray names{c_animationPanel,  c_assetsPanel,        c_audioPanel,    c_consolePanel,
                           c_debugPanel,      c_exportPanel,        c_gamePanel,     c_hierarchyPanel,
                           c_inputPanel,      c_inspectorPanel,     c_layersPanel,   c_renderGraphPanel,
                           c_scenePanel,      c_sceneSettingsPanel, c_settingsPanel, c_statsPanel,
                           c_tilePalettePanel};
    panel.insert(u"enum", names);
    [[maybe_unused]] const Result<void> added = m_commands.add(
        {.name = u"view.showPanel"_s,
         .description =
             u"Opens (in front) or closes a window: the Animation, Assets, Audio, console, Debug, game view, "
             u"Hierarchy, Input, "
             u"Inspector, Layers, Render graph, scene view, Scene settings, Stats or Tile palette dock, or the Export "
             u"game or "
             u"settings window. view.panels says which are open."_s,
         .parameters = objectSchema({{.name = u"panel"_s, .schema = panel, .required = true},
                                     {.name = u"visible"_s,
                                      .schema = propertySchema(u"boolean"_s, u"Shown or hidden."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const bool visible = parameters.value(u"visible").toBool();
            const QString name = parameters.value(u"panel").toString();
            QWidget* widget = panelWidget(name);
            if (widget == nullptr) // the schema refuses other names, so it's the one that can be missing
            {
                return fail(ErrorCode::Unsupported, "this editor has no Tile palette");
            }
            if (widget == m_settingsDialog && visible)
            {
                m_settingsDialog->refresh(); // an agent may have changed a setting since it was last open
            }
            if (widget == m_exportDialog && visible)
            {
                m_exportDialog->prepare();
            }
            widget->setVisible(visible);
            if (visible)
            {
                widget->raise();
            }
            return CommandOutcome{};
        });
    MEOW2_ASSERT(added, "view.showPanel is registered once, by the one main window");

    [[maybe_unused]] const Result<void> panels = m_commands.add(
        {.name = u"view.panels"_s,
         .description = u"Which windows are open, by view.showPanel's names: true also for one behind "
                        u"another as a tab."_s,
         .kind = CommandKind::Query},
        [this, names](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonObject open;
            for (const QJsonValue& name : names)
            {
                const QWidget* const widget = panelWidget(name.toString());
                // A dock behind another tab is open; the settings and export windows have no tabs.
                const bool dock = qobject_cast<const QDockWidget*>(widget) != nullptr;
                open.insert(name.toString(), widget != nullptr && (dock ? !widget->isHidden() : widget->isVisible()));
            }
            return CommandOutcome{.result = open};
        });
    MEOW2_ASSERT(panels, "view.panels is registered once, by the one main window");

    [[maybe_unused]] const Result<void> reset =
        m_commands.add({.name = u"view.resetLayout"_s,
                        .description = u"Puts the editor's windows back where they were at first: Hierarchy left, "
                                       u"scene and game view in the middle, Inspector right, Assets and console "
                                       u"below, the rest closed."_s},
                       [this](const QJsonObject&) -> Result<CommandOutcome>
                       {
                           applyDefaultLayout();
                           return CommandOutcome{};
                       });
    MEOW2_ASSERT(reset, "view.resetLayout is registered once, by the one main window");

    [[maybe_unused]] const Result<void> open = m_commands.add(
        {.name = u"asset.open"_s,
         .description =
             u"Opens an asset's editor window: the texture viewer for a .png or .jpg, the material editor for "
             u"a .m2material, the sound group editor for a .m2soundgroup, the behaviour tree graph for a .m2tree."_s,
         .parameters = objectSchema({{.name = u"path"_s,
                                      .schema = propertySchema(u"string"_s, u"Relative to the project folder."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            if (openAssetEditor(path) == nullptr)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("'{}' has no editor (textures, materials, sound groups and behaviour trees do)",
                                        path.toStdString()));
            }
            return CommandOutcome{};
        });
    MEOW2_ASSERT(open, "asset.open is registered once, by the one main window");
}

AssetsDock& EditorMainWindow::assetsDock()
{
    return *m_assetsDock;
}

HierarchyDock& EditorMainWindow::hierarchyDock()
{
    return *m_hierarchyDock;
}

InspectorDock& EditorMainWindow::inspectorDock()
{
    return *m_inspectorDock;
}

DebugDock& EditorMainWindow::debugDock()
{
    return *m_debugDock;
}

StatsDock& EditorMainWindow::statsDock()
{
    return *m_statsDock;
}

AnimationDock& EditorMainWindow::animationDock()
{
    return *m_animationDock;
}

LayersDock& EditorMainWindow::layersDock()
{
    return *m_layersDock;
}

InputDock& EditorMainWindow::inputDock()
{
    return *m_inputDock;
}

AudioDock& EditorMainWindow::audioDock()
{
    return *m_audioDock;
}

RenderGraphDock& EditorMainWindow::renderGraphDock()
{
    return *m_renderGraphDock;
}

bool EditorMainWindow::ensureScriptLanguage()
{
    if (m_document.projectLanguage())
    {
        return true;
    }
    const std::optional<Scripting::ScriptLanguage> language =
        m_askScriptLanguage ? m_askScriptLanguage(false) : std::nullopt;
    return language && tryRun(u"project.setScriptLanguage"_s,
                              {{u"language"_s, QString::fromUtf8(Scripting::scriptLanguageId(*language))}});
}

bool EditorMainWindow::tryRun(const QString& command, const QJsonObject& parameters)
{
    const Result<QJsonValue> ran = m_commands.execute(command, parameters);
    if (!ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
    refreshActions();
    return ran.has_value();
}

bool EditorMainWindow::resolveUnsaved()
{
    if (!m_document.hasUnsavedChanges())
    {
        return true;
    }
    switch (m_askUnsaved ? m_askUnsaved() : UnsavedAnswer::Cancel)
    {
        case UnsavedAnswer::Save:
            return saveScene();
        case UnsavedAnswer::Discard:
            return true;
        case UnsavedAnswer::Cancel:
            break;
    }
    return false;
}

bool EditorMainWindow::newScene(bool twoD)
{
    // The user answered (or nothing was unsaved), so the command may drop what's left.
    return resolveUnsaved() && tryRun(u"scene.new"_s, {{u"discard"_s, true}, {u"mode"_s, twoD ? u"2d"_s : u"3d"_s}});
}

bool EditorMainWindow::openScene(const QString& path)
{
    return !path.isEmpty() && resolveUnsaved() && tryRun(u"scene.open"_s, {{u"path"_s, path}, {u"discard"_s, true}});
}

bool EditorMainWindow::openPrefab(const QString& path)
{
    return resolveUnsaved() && tryRun(u"prefab.open"_s, {{u"path"_s, path}, {u"discard"_s, true}});
}

bool EditorMainWindow::closePrefab()
{
    return resolveUnsaved() && tryRun(u"prefab.close"_s, {{u"discard"_s, true}});
}

bool EditorMainWindow::saveScene()
{
    if (!m_document.scenePath().isEmpty())
    {
        return tryRun(u"scene.save"_s);
    }
    const QString path = m_pickSaveAs ? m_pickSaveAs() : QString{};
    return !path.isEmpty() && tryRun(u"scene.saveAs"_s, {{u"path"_s, path}});
}

void EditorMainWindow::activateAsset(const QString& nativePath)
{
    const QString path = m_document.projectPath(nativePath.toStdWString());
    if (path.isEmpty())
    {
        return;
    }
    if (path.endsWith(u".m2scene"_s, Qt::CaseInsensitive))
    {
        openScene(path);
    }
    else if (path.endsWith(u".m2prefab"_s, Qt::CaseInsensitive))
    {
        openPrefab(path);
    }
    else if (path.endsWith(u".gltf"_s, Qt::CaseInsensitive) || path.endsWith(u".glb"_s, Qt::CaseInsensitive))
    {
        tryRun(u"asset.importModel"_s, {{u"path"_s, path}});
    }
    else if (const QString suffix = QFileInfo{path}.suffix().toLower();
             suffix == u"wav"_s || suffix == u"mp3"_s || suffix == u"flac"_s || suffix == u"ogg"_s)
    {
        tryRun(u"sound.preview"_s, {{u"sound"_s, path}}); // sounds: heard once (no window of their own yet)
    }
    else if (suffix == u"png"_s || suffix == u"jpg"_s || suffix == u"jpeg"_s || suffix == u"m2material"_s ||
             suffix == u"m2soundgroup"_s || suffix == u"m2tree"_s)
    {
        tryRun(u"asset.open"_s, {{u"path"_s, path}}); // their editor window
    }
    else
    {
        // Everything else opens in the program the user has for it, as in Explorer: scripts in their text editor (Play
        // reloads them when they're saved), saved games, notes. Windows asks when no program is set.
        QDesktopServices::openUrl(QUrl::fromLocalFile(nativePath));
    }
}

QDockWidget* EditorMainWindow::openAssetEditor(const QString& path)
{
    if (const QPointer<QDockWidget> open = m_assetEditors.value(path).dock; open != nullptr)
    {
        open->show();
        open->raise();
        return open;
    }
    const std::function<std::uint64_t()> revision = [this]
    {
        return m_assetCommands != nullptr ? m_assetCommands->revision() : 0;
    };
    QDockWidget* editor = nullptr;
    QSize size{520, 640};
    std::function<void()> refresh;
    const QString lower = path.toLower();
    if (lower.endsWith(u".png"_s) || lower.endsWith(u".jpg"_s) || lower.endsWith(u".jpeg"_s))
    {
        // The viewer reads mips straight from the asset commands' preview cook: no PNG per change.
        std::function<Result<QImage>(int)> mipPicture;
        if (m_assetCommands != nullptr)
        {
            mipPicture = [this, path](int mip)
            {
                return m_assetCommands->textureMip(path, mip);
            };
        }
        auto* texture = new TextureViewerDock(m_commands, path, revision, std::move(mipPicture), m_log, this);
        refresh = [texture]
        {
            texture->refresh();
        };
        editor = texture;
    }
    else if (lower.endsWith(u".m2material"_s))
    {
        auto* material = new MaterialEditorDock(m_commands, path, revision, m_log, this);
        refresh = [material]
        {
            material->refresh();
        };
        editor = material;
    }
    else if (lower.endsWith(u".m2soundgroup"_s))
    {
        // Add asks for sound files inside the project, turned into project-relative paths.
        const std::function<QStringList()> chooseSounds = [this]
        {
            const QStringList files = QFileDialog::getOpenFileNames(
                this, u"Add sounds"_s, QString::fromStdWString(m_document.projectFolder().wstring()),
                u"Sounds (*.wav *.mp3 *.flac *.ogg)"_s);
            QStringList paths;
            for (const QString& file : files)
            {
                if (const QString inProject = m_document.projectPath(file.toStdWString()); !inProject.isEmpty())
                {
                    paths.append(inProject);
                }
            }
            return paths;
        };
        auto* group = new SoundGroupEditorDock(m_commands, path, revision, chooseSounds, m_log, this);
        refresh = [group]
        {
            group->refresh();
        };
        editor = group;
    }
    else if (lower.endsWith(u".m2tree"_s))
    {
        auto* tree = new BehaviorTreeDock(m_commands, path, revision, m_log, this);
        refresh = [tree]
        {
            tree->refresh();
        };
        editor = tree;
        size = {1200, 760}; // a graph needs room
    }
    else
    {
        return nullptr;
    }
    // A window of its own (Unreal opens asset editors in their own windows); it docks as a tab wherever it's dropped.
    addDockWidget(Qt::RightDockWidgetArea, editor);
    editor->setFloating(true);
    editor->resize(size);
    editor->move(geometry().center() - QPoint(size.width(), size.height()) / 2 +
                 QPoint(24, 24) * static_cast<int>(m_assetEditors.size() % 8));
    editor->show();
    editor->raise();
    m_assetEditors.insert(path, AssetEditor{.dock = editor, .refresh = std::move(refresh)});
    return editor;
}

void EditorMainWindow::showEntityMenu(const QString& id, bool inPrefab, const QPoint& at)
{
    QMenu menu(this);
    const auto add = [&](const QString& text, const QString& command, const QJsonObject& parameters)
    {
        connect(menu.addAction(text), &QAction::triggered, this,
                [this, command, parameters] { tryRun(command, parameters); });
    };
    const QJsonObject entity{{u"id"_s, id}};
    add(u"Create child"_s, u"entity.create"_s, {{u"name"_s, u"Entity"_s}, {u"parent"_s, id}});
    add(u"Duplicate"_s, u"entity.duplicate"_s, entity);
    add(u"Delete"_s, u"entity.delete"_s, entity);
    menu.addSeparator();
    if (inPrefab)
    {
        const Result<QJsonValue> info = m_commands.execute(u"prefab.info", entity);
        const QString path = info ? info->toObject().value(u"path").toString() : QString{};
        if (!path.isEmpty())
        {
            connect(menu.addAction(u"Open prefab"_s), &QAction::triggered, this, [this, path] { openPrefab(path); });
            add(u"Apply changes to prefab"_s, u"prefab.apply"_s, entity);
            // The whole copy, whichever of its entities was clicked.
            add(u"Revert to prefab"_s, u"prefab.revert"_s, {{u"id"_s, info->toObject().value(u"root")}});
            add(u"Unpack prefab"_s, u"prefab.unpack"_s, entity);
        }
    }
    else
    {
        connect(menu.addAction(u"Create prefab"_s), &QAction::triggered, this,
                [this, id]
                {
                    // Named after the entity, in Assets/Prefabs; characters file names can't have become underscores.
                    const Result<QJsonValue> read = m_commands.execute(u"entity.get", {{u"id"_s, id}});
                    QString name = read ? read->toObject().value(u"name").toString().trimmed() : QString{};
                    for (QChar& character : name)
                    {
                        if (u"<>:\"/\\|?*"_s.contains(character) || character < u' ')
                        {
                            character = u'_';
                        }
                    }
                    if (name.isEmpty())
                    {
                        name = u"Prefab"_s;
                    }
                    QString path;
                    for (int n = 1; path.isEmpty(); ++n)
                    {
                        const QString candidate =
                            u"Assets/Prefabs/%1%2.m2prefab"_s.arg(name, n == 1 ? QString{} : QString::number(n));
                        if (!QFileInfo::exists(QString::fromStdWString(
                                (m_document.projectFolder() / candidate.toStdWString()).wstring())))
                        {
                            path = candidate;
                        }
                    }
                    tryRun(u"prefab.create"_s, {{u"id"_s, id}, {u"path"_s, path}});
                });
    }
    menu.exec(at);
}

void EditorMainWindow::showAssetMenu(const QString& nativePath, const QPoint& at)
{
    const QString path = m_document.projectPath(nativePath.toStdWString());
    const QFileInfo info(nativePath);
    // New files go in the clicked folder (or the clicked file's folder); the project's Assets folder by default.
    QString folder = info.isDir() ? path : path.section(u'/', 0, -2);
    if (folder.isEmpty() || folder == u"."_s)
    {
        folder = u"Assets"_s;
    }
    const auto freeName = [&](const QString& stem, const QString& extension = u".m2material"_s)
    {
        for (int n = 1;; ++n)
        {
            const QString candidate = folder + u'/' + stem + (n == 1 ? QString{} : QString::number(n)) + extension;
            if (!QFileInfo::exists(
                    QString::fromStdWString((m_document.projectFolder() / candidate.toStdWString()).wstring())))
            {
                return candidate;
            }
        }
    };
    QMenu menu(this);
    QAction* createMaterial = menu.addAction(u"Create material"_s);
    QAction* createScript = menu.addAction(u"Create Lua script"_s);
    QAction* createCSharpScript = menu.addAction(u"Create C# script"_s);
    QAction* createSoundGroup = menu.addAction(u"Create sound group"_s);
    QAction* createTree = menu.addAction(u"Create behaviour tree"_s);
    QAction* createCompute = menu.addAction(u"Create compute shader"_s);
    QAction* createInstance = nullptr;
    if (path.endsWith(u".m2material"_s, Qt::CaseInsensitive))
    {
        createInstance = menu.addAction(u"Create material instance"_s);
    }
    QAction* place = nullptr;
    if (path.endsWith(u".m2prefab"_s, Qt::CaseInsensitive))
    {
        place = menu.addAction(u"Place in the scene"_s);
    }
    QAction* startScene = nullptr;
    QAction* loadingScene = nullptr;
    if (path.endsWith(u".m2scene"_s, Qt::CaseInsensitive))
    {
        // Ticked for the scene that is one; choosing the loading scene again means none.
        const auto addChoice = [&](const QString& text, const std::string& current)
        {
            QAction* choice = menu.addAction(text);
            choice->setCheckable(true);
            choice->setChecked(QString::fromStdString(current) == path);
            return choice;
        };
        startScene = addChoice(u"Start scene of the game"_s, m_document.project().startScene);
        loadingScene = addChoice(u"Shown while scenes load"_s, m_document.project().loadingScene);
    }
    QAction* open = nullptr;
    if (!info.isDir() && !path.isEmpty())
    {
        open = menu.addAction(u"Open"_s);
    }
    QAction* chosen = menu.exec(at);
    if (chosen == nullptr)
    {
        return;
    }
    if (chosen == startScene)
    {
        tryRun(u"project.setStartScene"_s, {{u"path"_s, path}});
        return;
    }
    if (chosen == loadingScene)
    {
        tryRun(u"project.setLoadingScene"_s, {{u"path"_s, chosen->isChecked() ? path : QString{}}});
        return;
    }
    if (chosen == place)
    {
        tryRun(u"prefab.place"_s, {{u"prefab"_s, path}});
        return;
    }
    if (chosen == open)
    {
        activateAsset(nativePath);
        return;
    }
    if (chosen == createScript || chosen == createCSharpScript)
    {
        const QString script = freeName(u"NewScript"_s, chosen == createScript ? u".lua"_s : u".cs"_s);
        if (const Result<QJsonValue> made = m_commands.execute(u"script.create", {{u"path"_s, script}}); !made)
        {
            MEOW2_LOG_WARN(m_log, "Create script: {}", made.error());
            return;
        }
        activateAsset(QString::fromStdWString((m_document.projectFolder() / script.toStdWString()).wstring()));
        return;
    }
    if (chosen == createCompute)
    {
        const QString program = freeName(u"NewCompute"_s, u".m2compute"_s);
        const Result<QJsonValue> made = m_commands.execute(u"compute.create", {{u"path"_s, program}});
        if (!made)
        {
            MEOW2_LOG_WARN(m_log, "Create compute shader: {}", made.error());
            return;
        }
        // The code opens in the user's editor; the Console says what doesn't compile.
        const QString shader = made->toObject().value(u"shader").toString();
        activateAsset(QString::fromStdWString((m_document.projectFolder() / shader.toStdWString()).wstring()));
        return;
    }
    if (chosen == createTree)
    {
        const QString tree = freeName(u"NewBehaviorTree"_s, u".m2tree"_s);
        if (const Result<QJsonValue> made = m_commands.execute(u"behaviorTree.create", {{u"path"_s, tree}}); !made)
        {
            MEOW2_LOG_WARN(m_log, "Create behaviour tree: {}", made.error());
            return;
        }
        openAssetEditor(tree);
        return;
    }
    if (chosen == createSoundGroup)
    {
        const QString group = freeName(u"NewSoundGroup"_s, u".m2soundgroup"_s);
        if (const Result<QJsonValue> made = m_commands.execute(u"soundGroup.create", {{u"path"_s, group}}); !made)
        {
            MEOW2_LOG_WARN(m_log, "Create sound group: {}", made.error());
            return;
        }
        openAssetEditor(group);
        return;
    }
    if (chosen != createMaterial && chosen != createInstance)
    {
        return;
    }
    const QString target =
        chosen == createInstance ? freeName(info.completeBaseName() + u"_Instance"_s) : freeName(u"NewMaterial"_s);
    const Result<QJsonValue> made =
        chosen == createInstance
            ? m_commands.execute(u"material.createInstance", {{u"parent"_s, path}, {u"path"_s, target}})
            : m_commands.execute(u"material.create", {{u"path"_s, target}});
    if (!made)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", chosen->text().toStdString(), made.error());
        return;
    }
    openAssetEditor(target);
}

void EditorMainWindow::refreshRecent()
{
    if (m_recentMenu == nullptr || m_document.recentScenes() == m_recentShown)
    {
        return;
    }
    m_recentShown = m_document.recentScenes();
    m_recentMenu->clear();
    for (const QString& path : m_recentShown)
    {
        QAction* entry = m_recentMenu->addAction(path);
        connect(entry, &QAction::triggered, this, [this, path] { openScene(path); });
    }
    m_recentMenu->setEnabled(!m_recentShown.isEmpty());
}

void EditorMainWindow::closeEvent(QCloseEvent* event)
{
    if (resolveUnsaved())
    {
        event->accept();
    }
    else
    {
        event->ignore();
    }
}
} // namespace Meow2::Editor
