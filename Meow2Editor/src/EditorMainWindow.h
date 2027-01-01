#pragma once

/// @file
/// @brief EditorMainWindow: the editor's top-level window, its menus, toolbar and docks.

#include "Commands/EditorCommandRegistry.h"
#include "Commands/EditorSettings.h"
#include "Viewports/GameTypes.h"
#include "ViewportWidget.h"

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Log/ConsoleBuffer.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <utility>
#include <vector>

class QAction;
class QCloseEvent;
class QDockWidget;
class QMenu;

namespace Meow2::Editor
{
class AssetsDock;
class DebugDock;
class HierarchyDock;
class InspectorDock;
class NavigationCommands;
class SceneSettingsDock;
class SceneEditor;
class ConsoleDock;
class GameViewportDock;
class QtInputSource;
class SceneDocument;
class RenderGraphDock;
class ExportDialog;
class SettingsDialog;
class StatsDock;
class AnimationDock;
class AudioDock;
class InputCommands;
class InputDock;
class LayerCommands;
class LayersDock;
class TilePaletteDock;
class TilePainter;
class ViewportController;
class AssetCommands;
class PlayMode;

/// @brief The answer to "save the changes?": what the window asks before dropping unsaved changes.
enum class UnsavedAnswer
{
    Save,    ///< Save first (asking for a file if the scene is untitled), then go on.
    Discard, ///< Drop the changes and go on.
    Cancel,  ///< Don't go on.
};

/// @brief What the main window works with. Plain data (references), filled by the composition root.
struct EditorMainWindowDeps
{
    EditorCommandRegistry& commands;   ///< Every menu item, toolbar button and shortcut runs a command here.
    EditorSettings& settings;          ///< Shown by the settings window.
    const Log::ConsoleBuffer& console; ///< Shown by the console dock.
    Log::Logger& log;                  ///< Receives commands that fail when the user triggers them.
    GameWorld& world;                  ///< The scene the viewports show.
    Input::InputSystem& input;         ///< Fed by the viewports' keyboard and mouse (QtInputSource).
    SceneDocument& document;          ///< The project folder and the scene file: titles, recent files, the Assets dock.
    SceneEditor& editor;              ///< The selection and the edit commands: the Hierarchy and Inspector docks.
    GameRenderer* renderer = nullptr; ///< Draws the viewports; null without a GPU (offscreen platform, tests).
    /// Headless: the viewports' fixed size in pixels (ViewportControllerDeps::headlessSize); unset with a window.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> headlessSize = std::nullopt;
    Physics::PhysicsLibrary* physics = nullptr;       ///< For Play; null: Play is refused (tests without physics).
    Physics2D::PhysicsLibrary2D* physics2D = nullptr; ///< For Play's 2D bodies; null: they don't move.
    Scripting::DotNetLibrary* dotnet = nullptr;       ///< For Play and script.describe: C# scripts; null: they fail.
    Audio::AudioSystem* audio = nullptr;              ///< For Play: the scene's sound; null: Play is silent.
    Audio::SoundBank* sounds = nullptr;               ///< For Play: the sound assets; null as with audio.
    AssetCommands* assets =
        nullptr; ///< Material and texture commands, for the asset windows; null: they never refresh.
    /// The Tile palette's painter: the Tile palette dock and painting in the editor viewport; null: neither.
    TilePainter* tilePainter = nullptr;
    /// The navigation commands: the mesh drawn in the editor viewport, and the playing game's; null: neither.
    NavigationCommands* navigation = nullptr;
};

/// @brief The editor's main window: the editor viewport in the middle, the game viewport and console docks, menus
///        and a toolbar.
///
/// **It never changes editor state itself** (techstack.md §20): every menu item, toolbar button and shortcut runs a
/// command through the EditorCommandRegistry, so an agent can do the same over MCP. A button is enabled exactly when
/// its command exists and its isEnabled() says yes; tick() refreshes that every frame, so the Save button lights up by
/// itself once `scene.save` exists (PR 3).
///
/// File → New, Open, Open Recent, Save, Save As, Open Project and Import Model run the SceneDocument's commands; before
/// dropping unsaved changes (New, Open, a double-click in the Assets dock, closing) it asks Save / Discard / Cancel.
/// The title shows the scene's file and a `*` while it has unsaved changes.
///
/// **Windows:** everything inside it is a dock, the editor viewport (the Scene dock) too; the central widget is empty.
/// Each can be closed (the cross on its tab or title) and opened again from the toolbar's Windows button or the Window
/// menu. The first layout is Unity's: Hierarchy left, Scene and Game as tabs in the middle, Inspector right, Assets and
/// Console below; the other windows start closed. While the Scene and Game docks share a place, Play brings the game to
/// the front and Stop the scene.
///
/// It registers `view.showPanel {panel, visible}`, `view.panels` and `view.resetLayout`, and its ViewportController the
/// `viewport.*` commands; all are removed when it's destroyed. The dock layout is restored from `editor.layout` and
/// saved there by saveLayout().
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every QWidget.
/// @par Lifetime
/// Everything in EditorMainWindowDeps must outlive it.
class EditorMainWindow final : public QMainWindow
{
public:
    /// @brief Creates the window with its viewport, console dock, menus and toolbar. It isn't shown until
    ///        showWithDesc() (WindowPlacement.h).
    /// @param deps   What it works with.
    /// @param parent Owning widget; null for a top-level window.
    explicit EditorMainWindow(const EditorMainWindowDeps& deps, QWidget* parent = nullptr);

    /// @brief Removes its commands from the registry.
    ~EditorMainWindow() override;

    EditorMainWindow(const EditorMainWindow&) = delete;            ///< A window isn't copied.
    EditorMainWindow& operator=(const EditorMainWindow&) = delete; ///< A window isn't copied.

    /// @brief Once per frame (the editor's frame timer): new console lines, the viewports (camera, scene, drawing),
    ///        and the actions' state.
    /// @param deltaSeconds The frame's length, for the camera.
    void tick(float deltaSeconds = 0.0F);

    /// @brief Stores the dock layout in the settings (`editor.layout`), to restore at the next start.
    void saveLayout();

    /// @brief The game viewport's dock.
    /// @return The dock, owned by this window.
    [[nodiscard]] GameViewportDock& gameDock();

    /// @brief The viewports' controller (camera, drawing, `viewport.*` commands).
    /// @return It, owned by this window.
    [[nodiscard]] ViewportController& viewports();

    /// @brief Play and Stop (`play.*`), whose fixedUpdate() the game loop calls.
    /// @return It, owned by this window.
    [[nodiscard]] PlayMode& playMode();

    /// @brief The viewport in the middle of the window.
    /// @return The viewport, owned by this window.
    [[nodiscard]] ViewportWidget& viewport();

    /// @brief The console dock.
    /// @return The dock, owned by this window.
    [[nodiscard]] ConsoleDock& console();

    /// @brief The Export game window (hidden until opened).
    /// @return The window, owned by this one.
    [[nodiscard]] ExportDialog& exportDialog();

    /// @brief The settings window (hidden until opened).
    /// @return The window, owned by this one.
    [[nodiscard]] SettingsDialog& settingsDialog();

    /// @brief The action that runs a command, for tests and shortcuts.
    /// @param command The command's name, e.g. `edit.undo`.
    /// @return The first menu or toolbar action bound to it, or null.
    [[nodiscard]] QAction* actionFor(const QString& command) const;

    /// @brief The Assets dock.
    /// @return It.
    [[nodiscard]] AssetsDock& assetsDock();

    /// @brief The Hierarchy dock.
    /// @return It.
    [[nodiscard]] HierarchyDock& hierarchyDock();

    /// @brief The Inspector dock.
    /// @return It.
    [[nodiscard]] InspectorDock& inspectorDock();

    /// @brief The Debug dock.
    /// @return It.
    [[nodiscard]] DebugDock& debugDock();

    /// @brief The Stats dock.
    /// @return It.
    [[nodiscard]] StatsDock& statsDock();

    /// @brief The Animation dock: previews and events.
    /// @return It.
    [[nodiscard]] AnimationDock& animationDock();
    /// @brief The Audio dock: buses and voices.
    /// @return It.
    [[nodiscard]] AudioDock& audioDock();

    /// @brief The Input dock: the project's input actions.
    /// @return The dock; owned by the window.
    [[nodiscard]] InputDock& inputDock();

    /// @brief The Layers dock: the project's collision layers.
    /// @return The dock; owned by the window.
    [[nodiscard]] LayersDock& layersDock();

    /// @brief The Tile palette dock.
    /// @return It, or null without a painter (EditorMainWindowDeps::tilePainter).
    [[nodiscard]] TilePaletteDock* tilePaletteDock()
    {
        return m_tilePaletteDock;
    }

    /// @brief The Render graph dock (the frame capture).
    /// @return It.
    [[nodiscard]] RenderGraphDock& renderGraphDock();

    /// @brief Starts a new scene, asking about unsaved changes first (File → New scene, File → New 2D scene).
    /// @param twoD A 2D scene instead of a 3D one.
    /// @return True if a new scene was started.
    bool newScene(bool twoD = false);

    /// @brief Opens a scene file, asking about unsaved changes first (File → Open, the Assets dock).
    /// @param path Relative to the project.
    /// @return True if it opened.
    bool openScene(const QString& path);

    /// @brief Opens a prefab on its own (`prefab.open`), asking about unsaved changes first.
    /// @param path The `.m2prefab`, relative to the project folder.
    /// @return False if the user cancelled or it failed.
    bool openPrefab(const QString& path);

    /// @brief Leaves the prefab that's open (`prefab.close`), asking about unsaved changes first.
    /// @return False if the user cancelled or it failed.
    bool closePrefab();

    /// @brief Saves the scene (File → Save): to its file, or to one picked in a dialog when it's untitled.
    /// @return True if it was saved.
    bool saveScene();

    /// @brief Opens an asset's editor window (Unreal-style, one per asset): the texture viewer for a `.png`/`.jpg`, the
    ///        material editor for a `.m2material`. An asset already open is brought to the front. The window floats
    ///        and can be docked as a tab anywhere.
    /// @param path Relative to the project.
    /// @return The window, or null for another kind of file.
    QDockWidget* openAssetEditor(const QString& path);

    /// @brief Replaces how the window asks about unsaved changes (a message box by default); tests answer directly.
    /// @param ask Returns the answer.
    void setUnsavedPrompt(std::function<UnsavedAnswer()> ask)
    {
        m_askUnsaved = std::move(ask);
    }

    /// @brief Replaces how the window asks for a project's script language (a list of Lua and C# by default); tests
    ///        answer directly.
    /// @param ask Gets whether it's for a new project (else an older one without a language); returns the language,
    ///            or nothing for cancelled.
    void setScriptLanguagePrompt(std::function<std::optional<Scripting::ScriptLanguage>(bool newProject)> ask)
    {
        m_askScriptLanguage = std::move(ask);
    }

    /// @brief Asks for the open project's script language when it has none (an older project), once: the answer is
    ///        saved in the project file (`project.setScriptLanguage`). Done on Open project and at startup.
    /// @return True if the project has a language afterwards.
    bool ensureScriptLanguage();

    /// @brief Replaces how the window picks a file to save to (a file dialog by default); tests answer directly.
    /// @param pick Returns a path relative to the project, or empty for cancelled.
    void setSaveAsPrompt(std::function<QString()> pick)
    {
        m_pickSaveAs = std::move(pick);
    }

    /// @brief Replaces how the window reads the mouse buttons held down (QGuiApplication::mouseButtons() by default):
    ///        dock titles don't change while one is held, so a dock drag isn't cut short. Tests hold one directly.
    /// @param buttons Returns the buttons held down.
    void setMouseButtonsSource(std::function<Qt::MouseButtons()> buttons)
    {
        m_mouseButtons = std::move(buttons);
    }

protected:
    /// @brief Asks about unsaved changes before the window closes; Cancel keeps it open.
    /// @param event The close event.
    void closeEvent(QCloseEvent* event) override;

private:
    /// @brief If there are unsaved changes, asks what to do and saves if told to.
    /// @return True to go on (saved, discarded or nothing to save); false for Cancel or a failed save.
    bool resolveUnsaved();

    /// @brief Runs a command; true if it succeeded (a failure is logged).
    bool tryRun(const QString& command, const QJsonObject& parameters = {});

    /// @brief What a double-click in the Assets dock does with a file: opens a scene, imports a model.
    void activateAsset(const QString& nativePath);
    /// @brief The Hierarchy's right-click menu: rename, duplicate, delete, and what prefabs offer.
    void showEntityMenu(const QString& id, bool inPrefab, const QPoint& at);
    /// @brief The Assets dock's right-click menu: create a material, an instance of the one clicked, open.
    void showAssetMenu(const QString& nativePath, const QPoint& at);

    /// @brief Rebuilds File → Open Recent from the document's list.
    void refreshRecent();

    /// @brief A menu or toolbar action and the command it runs.
    struct CommandAction
    {
        QAction* action = nullptr; ///< Owned by Qt (parent–child).
        QString command;           ///< The command's name.
    };

    /// @brief Creates an action that runs `command` with `parameters` when triggered.
    QAction* addCommandAction(const QString& text, const QString& command, const QJsonObject& parameters = {});

    /// @brief Runs a command for the user; a failure is logged (the UI has nowhere better to show it yet).
    void run(const QString& command, const QJsonObject& parameters);

    /// @brief Builds the menus and the toolbar from the command actions.
    /// @param navigation The navigation commands, for the View menu; null: no such menu.
    void createMenusAndToolbar(NavigationCommands* navigation);

    /// @brief Registers `view.showPanel`, `view.panels` and `view.resetLayout`.
    void registerViewCommands();

    /// @brief A panel's widget by its `view.showPanel` name.
    /// @param name Such as "console".
    /// @return The dock or dialog; null for a name it doesn't know, or the Tile palette without a painter.
    [[nodiscard]] QWidget* panelWidget(const QString& name) const;

    /// @brief Puts every dock back where the first run has it (the class comment). The sizes follow in the next tick
    ///        with the window shown, because they're shares of the window.
    void applyDefaultLayout();

    /// @brief The default layout's sizes, for the window as large as it is now.
    void sizeDefaultLayout();

    /// @brief Gives the tabs of docks that share a place a cross to close them. Qt makes those tab bars as docks are
    ///        stacked, so this runs every tick; it changes only new ones.
    void makeDockTabsClosable();

    /// @brief When Play starts with the Scene and Game docks in one place, shows the game; the scene again on Stop.
    void followPlayMode();

    /// @brief Refreshes the actions: enabled state, Undo/Redo labels, checked panels and camera mode, the render scale.
    void refreshActions();
    /// @brief Hides the title bar of a dock that shares its place with other docks as tabs (its tab already names
    ///        it), and shows it again when it stands alone or floats. Run every tick; changes only what changed.
    void updateDockTitles();

    EditorCommandRegistry& m_commands;
    Log::Logger& m_log;
    ViewportWidget* m_viewport;       ///< Owned by Qt (parent–child), never null.
    QDockWidget* m_sceneDock;         ///< Holds m_viewport; owned by Qt, never null.
    ConsoleDock* m_console;           ///< Owned by Qt, never null.
    SettingsDialog* m_settingsDialog; ///< Owned by Qt, never null.
    ExportDialog* m_exportDialog;     ///< Owned by Qt, never null.
    GameViewportDock* m_gameDock;     ///< Owned by Qt, never null.
    QtInputSource* m_inputSource;     ///< Owned by Qt, never null.
    EditorSettings& m_settings;
    std::unique_ptr<ViewportController> m_viewports;     ///< After the widgets it drives.
    std::unique_ptr<InputCommands> m_inputCommands;      ///< `input.*`: the project's actions.
    std::unique_ptr<LayerCommands> m_layerCommands;      ///< `physics.*Layer*`: the project's collision layers.
    std::unique_ptr<PlayMode> m_playMode;                ///< Play and Stop; goes before the viewports.
    QAction* m_closePrefabAction = nullptr;              ///< Back to the scene; shown while a prefab is open.
    QAction* m_playAction = nullptr;                     ///< Play / Stop (Ctrl+P), checked while playing.
    QAction* m_pauseAction = nullptr;                    ///< Pause (Ctrl+Shift+P), checked while paused.
    QAction* m_sceneAction = nullptr;                    ///< Checked while the Scene dock is shown.
    QAction* m_gameAction = nullptr;                     ///< Checked while the game dock is shown.
    bool m_sizeDocks = false;                            ///< The default layout still needs its sizes (next tick).
    bool m_wasPlaying = false;                           ///< followPlayMode() last saw the game playing.
    bool m_raisedGame = false;                           ///< Play brought the game to the front: Stop goes back.
    QAction* m_orbitAction = nullptr;                    ///< Checked in Orbit mode.
    QAction* m_flyAction = nullptr;                      ///< Checked in Fly mode.
    QAction* m_translateAction = nullptr;                ///< Gizmo: move (W).
    QAction* m_rotateAction = nullptr;                   ///< Gizmo: rotate (E).
    QAction* m_scaleAction = nullptr;                    ///< Gizmo: scale (R).
    QAction* m_localAction = nullptr;                    ///< Gizmo: checked for local axes.
    QAction* m_snapAction = nullptr;                     ///< Gizmo: checked while snapping is on.
    QAction* m_view2DAction = nullptr;                   ///< Checked for the 2D view; enabled in 2D scenes.
    QAction* m_uiViewAction = nullptr;                   ///< Checked in the editor viewport's UI view.
    std::vector<QAction*> m_gizmoKeys;                   ///< W/E/R on the viewport; off while the camera flies.
    std::vector<CommandAction> m_commandActions;         ///< Every action bound to a command.
    QAction* m_undoAction = nullptr;                     ///< Its text names the step it undoes.
    QAction* m_redoAction = nullptr;                     ///< Its text names the step it redoes.
    QAction* m_consoleAction = nullptr;                  ///< Checked while the console dock is shown.
    std::uint64_t m_historyRevision = ~std::uint64_t{0}; ///< The history's revision the labels show.
    SceneDocument& m_document;
    SceneEditor& m_editor;
    HierarchyDock* m_hierarchyDock = nullptr;         ///< Owned by Qt.
    InspectorDock* m_inspectorDock = nullptr;         ///< Owned by Qt.
    SceneSettingsDock* m_sceneSettingsDock = nullptr; ///< Owned by Qt.
    QAction* m_hierarchyAction = nullptr;             ///< Checked while the Hierarchy dock is shown.
    QAction* m_inspectorAction = nullptr;             ///< Checked while the Inspector dock is shown.
    QAction* m_sceneSettingsAction = nullptr;         ///< Checked while the Scene settings dock is shown.
    AssetsDock* m_assetsDock = nullptr;               ///< Owned by Qt, never null after construction.
    QAction* m_assetsAction = nullptr;                ///< Checked while the Assets dock is shown.
    DebugDock* m_debugDock = nullptr;                 ///< Owned by Qt.
    StatsDock* m_statsDock = nullptr;                 ///< Owned by Qt.
    AnimationDock* m_animationDock = nullptr;         ///< Owned by Qt.
    AudioDock* m_audioDock = nullptr;                 ///< Owned by Qt.
    InputDock* m_inputDock = nullptr;                 ///< Owned by Qt.
    LayersDock* m_layersDock = nullptr;               ///< Owned by Qt.
    TilePaletteDock* m_tilePaletteDock = nullptr;     ///< Owned by Qt; null without a painter (deps.tilePainter).
    QAction* m_debugAction = nullptr;                 ///< Checked while the Debug dock is shown.
    QAction* m_statsAction = nullptr;                 ///< Checked while the Stats dock is shown.
    QAction* m_animationAction = nullptr;             ///< Checked while the Animation dock is shown.
    QAction* m_inputAction = nullptr;                 ///< Checked while the Input dock is shown.
    QAction* m_layersAction = nullptr;                ///< Checked while the Layers dock is shown.
    QAction* m_audioAction = nullptr;                 ///< Checked while the Audio dock is shown.
    QAction* m_tilePaletteAction = nullptr;           ///< Checked while the Tile palette dock is shown.
    RenderGraphDock* m_renderGraphDock = nullptr;     ///< Owned by Qt.
    QAction* m_renderGraphAction = nullptr;           ///< Checked while the Render graph dock is shown.
    QMenu* m_recentMenu = nullptr;                    ///< File → Open Recent.
    QStringList m_recentShown;                        ///< What m_recentMenu lists.
    std::function<UnsavedAnswer()> m_askUnsaved;      ///< setUnsavedPrompt().
    std::function<std::optional<Scripting::ScriptLanguage>(bool)> m_askScriptLanguage; ///< setScriptLanguagePrompt().
    std::function<QString()> m_pickSaveAs;                                             ///< setSaveAsPrompt().
    std::function<Qt::MouseButtons()> m_mouseButtons; ///< setMouseButtonsSource(); unset: the real buttons.
    AssetCommands* m_assetCommands = nullptr;         ///< EditorMainWindowDeps::assets.
    /// @brief An open asset editor window and how to show what changed in it.
    struct AssetEditor
    {
        QPointer<QDockWidget> dock;      ///< Null once the window is closed (it deletes itself).
        std::function<void()> refresh{}; ///< The window's refresh().
    };
    QHash<QString, AssetEditor> m_assetEditors; ///< openAssetEditor(): by path.
};
} // namespace Meow2::Editor
