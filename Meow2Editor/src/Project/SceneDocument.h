#pragma once

/// @file
/// @brief SceneDocument: the project folder, the open scene file, unsaved changes and recent scenes, and the commands
///        that work on them (`project.open`, `scene.*`, `asset.*`).

#include "Commands/EditorCommandRegistry.h"
#include "Commands/UndoStack.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Config/Config.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Packaging/GamePackager.h>
#include <Meow2/Packaging/Installer.h>
#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputActions.h>

#include <filesystem>
#include <optional>
#include <QString>
#include <QStringList>
#include <string>
#include <vector>

namespace Meow2::Scripting
{
class DotNetLibrary;
} // namespace Meow2::Scripting

namespace Meow2::Editor
{
class ProjectShaders;

/// @brief The config key of the project folder (a native path).
inline constexpr const char* c_projectKey = "editor.project";
/// @brief The extension of a project's file, `<name>.m2project`, in its folder beside Assets/ and Scenes/.
inline constexpr std::string_view c_projectExtension = Packaging::c_projectExtension;
/// @brief The cooked engine shaders' mount (made by the composition root), packed into games when it exists.
inline constexpr const char* c_cookedMount = "cooked";
/// @brief The config key of the recent scenes: project-relative paths, newest first, one per line.
inline constexpr const char* c_recentScenesKey = "editor.recentScenes";
/// @brief How many recent scenes are kept.
inline constexpr std::size_t c_maxRecentScenes = 8;

/// @brief What a SceneDocument uses. Plain data; everything must outlive the document.
struct SceneDocumentDeps
{
    EditorCommandRegistry& commands; ///< Where its commands are registered.
    UndoStack& history;              ///< Its clean mark is "saved"; cleared when another scene opens.
    Config::Config& config;          ///< The project folder and recent scenes.
    GameWorld& world;                ///< The scene being edited.
    GameRenderer* renderer;          ///< Its GPU scene is emptied when another scene opens; null without a GPU.
    FileSystem::FileSystem& files;   ///< The project folder's mount.
    Assets::AssetManager& assets;    ///< Scans the project's `.meta` files.
    Log::Logger& log;                ///< What happened.
    Scripting::DotNetLibrary* dotnet =
        nullptr;                       ///< Compiles a C# project's scripts when it's packed; null: it can't be.
    ProjectShaders* shaders = nullptr; ///< Compiles the project's compute shaders; null: they aren't, nor packed.
};

/// @brief The document side of the editor: which project folder is open, which scene file is being edited, whether
///        it has unsaved changes, and the recent scenes.
///
/// It registers these commands (techstack §20), so menus, the Assets dock and MCP all go through them:
///
/// | Command | Kind | Parameters | What it does |
/// |---|---|---|---|
/// | `project.open` | action | `path`, `discard`, `scriptLanguage` | Opens (or creates) a project folder and starts a
/// new scene | | `project.info` | query | — | The project's name, script language, start scene, scripts in another
/// language | | `project.setScriptLanguage` | action | `language` | Chooses the project's one script language, once |
/// | `project.setStartScene` | action | `path` | The scene a packed game starts in |
/// | `project.setLoadingScene` | action | `path` | The scene shown while others load; empty for none |
/// | `project.pack` | action | `output`, `level` | Packs the project into one game package (`.m2pak`) |
/// | `scene.new` | action | `discard` | A new scene: a main camera and an Environment |
/// | `scene.open` | action | `path`, `discard` | Opens a `.m2scene` of the project |
/// | `scene.save` | action | — | Saves to the scene's file (fails for an untitled scene) |
/// | `scene.saveAs` | action | `path` | Saves to a `.m2scene` of the project, which becomes the scene's file |
/// | `prefab.open` | action | `path`, `discard` | Opens a `.m2prefab` on its own, to edit it like a small scene |
/// | `prefab.close` | action | `discard` | Back to the scene (or prefab) that was open before |
/// | `scene.info` | query | — | The scene's file, whether it has unsaved changes, the project, the recent scenes |
/// | `asset.list` | query | — | The project's scenes and models |
/// | `asset.importModel` | action | `path` | Brings a `.gltf`/`.glb` of the project into the scene (undoable) |
///
/// Paths are relative to the project folder (`Levels/Main.m2scene`); absolute paths and `..` are refused, so nothing
/// outside the project is read or written. Commands that would drop unsaved changes refuse unless `discard` is true:
/// the window asks the user first, and an agent has to say so.
///
/// While a prefab is open it's the document: `scene.save` writes the prefab, and every copy of it in the project
/// follows when its scene is opened (the one gone back to with `prefab.close` at once).
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class SceneDocument
{
public:
    /// @brief Registers the commands and opens the project folder from the config (default: `project/` next to the
    ///        exe), then the most recent scene, or a new one.
    /// @param deps What it uses.
    explicit SceneDocument(const SceneDocumentDeps& deps);

    /// @brief Removes its commands.
    ~SceneDocument();

    SceneDocument(const SceneDocument&) = delete;            ///< Not copyable: registers commands.
    SceneDocument& operator=(const SceneDocument&) = delete; ///< Not copyable: registers commands.

    /// @brief The mount the open project folder has in the file system.
    /// @return Its name; empty without a project.
    [[nodiscard]] const std::string& mount() const
    {
        return m_mount;
    }

    /// @brief The empty GPU scene for a new or opened scene, or one the playing game changes to.
    /// @return It; null without a GPU.
    [[nodiscard]] Renderer::GpuScene* freshGpu();

    /// @brief The open project folder.
    /// @return A native path.
    [[nodiscard]] const std::filesystem::path& projectFolder() const
    {
        return m_projectFolder;
    }

    /// @brief What an installer says about the project's game (project.setGameDetails), with the game's ID. The first
    ///        call for a project makes the ID and saves it in the project file: later versions must have the same one.
    /// @param ids Makes the ID.
    /// @return The details; NotFound without a project, or IoError when the project file can't be written.
    [[nodiscard]] Result<Packaging::InstallerDetails> installerDetails(UuidGenerator& ids);

    /// @brief The open project's settings (its `.m2project` file).
    [[nodiscard]] const Packaging::ProjectFile& project() const
    {
        return m_project;
    }

    /// @brief Replaces the project's named input actions and saves the project file (for the `input.*` commands).
    /// @param actions The whole list.
    /// @return Nothing; InvalidArgument for a bad one (Input::checkActions()), NotFound without a project, or IoError
    ///         when the file can't be written. The project keeps what it had then.
    [[nodiscard]] Result<void> setInputActions(std::vector<Input::InputAction> actions);

    /// @brief Replaces the project's collision layers and saves the project file (for the `physics.*Layer*` commands).
    /// @param layers The whole list, without "Default".
    /// @return Nothing; InvalidArgument for a bad one (Physics::CollisionLayers::create()), NotFound without a project,
    ///         or IoError when the file can't be written. The project keeps what it had then.
    [[nodiscard]] Result<void> setCollisionLayers(std::vector<Physics::CollisionLayerDesc> layers);

    /// @brief The language every script of the project is written in; unset until it's chosen (owner decision
    ///        2026-12-13: chosen once, never changed).
    [[nodiscard]] std::optional<Scripting::ScriptLanguage> projectLanguage() const
    {
        return m_project.scriptLanguage;
    }

    /// @brief The project's scripts written in another language than its own (none while it has no language).
    /// @return Project-relative paths, sorted.
    [[nodiscard]] QStringList scriptsInOtherLanguage() const;

    /// @brief What packing the project takes: its files, the cooked shaders and the C# compiler.
    /// @return For packGame() or GameExport::start(); the output and the level are the caller's.
    [[nodiscard]] Packaging::GamePackageDesc packageDesc() const;

    /// @brief Whether the scene is being simulated (Play).
    /// @return True from Play until Stop.
    [[nodiscard]] bool playing() const;

    /// @brief The scene's file, relative to the project.
    /// @return The path, or empty for an untitled scene.
    [[nodiscard]] const QString& scenePath() const
    {
        return m_scenePath;
    }

    /// @brief Whether a prefab is open on its own rather than a scene.
    /// @return True from `prefab.open` until a scene is opened.
    [[nodiscard]] bool editingPrefab() const
    {
        return m_prefab.isValid();
    }

    /// @brief The prefab open on its own.
    /// @return Its asset, or an invalid ID while a scene is open.
    [[nodiscard]] AssetId openPrefab() const
    {
        return m_prefab;
    }

    /// @brief Whether the scene changed since it was opened, started or saved.
    /// @return True when there are unsaved changes.
    [[nodiscard]] bool hasUnsavedChanges() const
    {
        return !m_deps.history.isClean();
    }

    /// @brief The recent scenes, newest first.
    /// @return Project-relative paths.
    [[nodiscard]] const QStringList& recentScenes() const
    {
        return m_recent;
    }

    /// @brief A project-relative path as a native path, for the Assets dock and file dialogs.
    /// @param path Relative to the project.
    /// @return The native path.
    [[nodiscard]] std::filesystem::path nativePath(const QString& path) const;

    /// @brief A native path as a path relative to the project, for what a file dialog returns.
    /// @param path A native path.
    /// @return The relative path (generic separators), or empty if it isn't inside the project.
    [[nodiscard]] QString projectPath(const std::filesystem::path& path) const;

    /// @brief Copies a model from outside the project into it, with the rest of its folder (its `.bin` buffers and
    ///        textures), to `Models/<model name>/`. A model already copied there is reused.
    ///
    /// Only the window calls it, for a file the user picked in a dialog: commands never read outside the project
    /// (techstack §20), so an agent works with what's in the project.
    /// @param model The `.gltf` or `.glb`, a native path outside the project.
    /// @return Its copy's path relative to the project, or the error.
    [[nodiscard]] Result<QString> copyIntoProject(const std::filesystem::path& model);

    /// @brief A project-relative path as a virtual path in the project's mount, after checking that it stays inside
    ///        the project (relative, no `..`) and has one of the extensions (techstack §20: commands never reach
    ///        outside the project).
    /// @param path       Relative to the project folder, e.g. `Assets/Bricks.png`.
    /// @param extensions The allowed extensions, lower case with the dot (`".png"`).
    /// @return The virtual path, or why not (no project open, outside it, another extension).
    [[nodiscard]] Result<std::string> virtualPath(const QString& path,
                                                  std::initializer_list<const char*> extensions) const;

private:
    /// @brief Mounts a project folder (creating it if needed), reads or writes its project file and scans its
    ///        `.meta` files.
    /// @param folder   The folder.
    /// @param language The script language a new project file gets, or one without a language (an older project).
    [[nodiscard]] Result<void> mountProject(const std::filesystem::path& folder,
                                            std::optional<Scripting::ScriptLanguage> language = std::nullopt);
    /// @brief Writes m_project to the project file.
    [[nodiscard]] Result<void> saveProjectFile();
    /// @brief Fails when there are unsaved changes and `discard` isn't set.
    [[nodiscard]] Result<void> checkUnsaved(const QJsonObject& parameters) const;
    /// @brief Starts a new, untitled scene.
    /// @param mode A 3D scene, or a 2D one (GameWorld::newScene()).
    void startNewScene(Scene::SceneMode mode = Scene::SceneMode::ThreeD);
    /// @brief Opens a prefab of the project on its own (already checked).
    [[nodiscard]] Result<void> openPrefabFile(const QString& path);
    /// @brief Opens a scene file of the project (already checked).
    [[nodiscard]] Result<void> openScene(const QString& path);
    /// @brief Saves to a scene file of the project (already checked) and makes it the scene's file.
    [[nodiscard]] Result<void> saveScene(const QString& path);
    /// @brief Puts a scene at the front of the recent list and saves the config.
    void rememberScene(QString path);
    /// @brief The GPU scene, or null.
    [[nodiscard]] Renderer::GpuScene* gpu();
    void registerCommands();

    SceneDocumentDeps m_deps;
    std::filesystem::path m_projectFolder; ///< Native.
    std::string m_mount;                   ///< The project folder's mount: a name from a hash of its path.
    std::string m_projectFile;             ///< The project file's name in the folder (`<name>.m2project`).
    Packaging::ProjectFile m_project;      ///< What the project file says.
    QString m_scenePath;                   ///< Relative to the project; empty for an untitled scene.
    AssetId m_prefab;                      ///< The prefab open on its own; invalid while a scene is.
    QStringList m_returnTo;                ///< Where prefab.close goes, the last one first back; empty: untitled.
    QStringList m_recent;                  ///< Newest first.
    std::vector<QString> m_commandNames;   ///< What it registered.
};
} // namespace Meow2::Editor
