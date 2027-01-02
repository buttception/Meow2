/// @file
/// @brief SceneDocument (SceneDocument.h).

#include "Project/SceneDocument.h"

#include "Commands/CommandSchema.h"
#include "Project/ProjectShaders.h"

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Process.h>
#include <Meow2/Scene/Environment.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <memory>
#include <QJsonArray>
#include <QJsonObject>
#include <system_error>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
std::string toUtf8(const QString& text)
{
    return text.toStdString(); // QString::toStdString() is UTF-8
}

/// @brief A path's extension in lower case ("GLB" files exist).
std::string lowerExtension(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

QJsonObject pathParameter(const QString& description)
{
    return propertySchema(u"string"_s, description);
}

/// @brief The `scriptLanguage`/`language` parameter: one of the language ids.
QJsonObject languageParameter(const QString& description)
{
    QJsonObject schema = propertySchema(u"string"_s, description);
    schema.insert(u"enum",
                  QJsonArray{QString::fromUtf8(Scripting::scriptLanguageId(Scripting::ScriptLanguage::Lua)),
                             QString::fromUtf8(Scripting::scriptLanguageId(Scripting::ScriptLanguage::CSharp))});
    return schema;
}

/// @brief A language id from a parameter: nothing when it's absent, an error when it's unknown.
Result<std::optional<Scripting::ScriptLanguage>> languageFrom(const QJsonObject& parameters, const QString& key)
{
    if (!parameters.contains(key))
    {
        return std::optional<Scripting::ScriptLanguage>{};
    }
    const std::string id = parameters.value(key).toString().toStdString();
    const std::optional<Scripting::ScriptLanguage> language = Scripting::scriptLanguageFromId(id);
    if (!language)
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't a script language: lua or csharp", id));
    }
    return language;
}

QJsonObject discardParameter()
{
    return propertySchema(u"boolean"_s,
                          u"Drop the scene's unsaved changes; without it the command fails when there are some."_s);
}
} // namespace

SceneDocument::SceneDocument(const SceneDocumentDeps& deps)
    : m_deps(deps)
{
    registerCommands();
    const std::string configured = deps.config.getString(c_projectKey, "");
    const std::filesystem::path folder =
        configured.empty() ? executablePath().parent_path() / "project" : std::filesystem::path{configured};
    if (Result<void> mounted = mountProject(folder); !mounted)
    {
        MEOW2_LOG_ERROR(m_deps.log, "No project folder ({}): {}", folder.string(), mounted.error());
    }
    for (const QString& line : QString::fromStdString(deps.config.getString(c_recentScenesKey, "")).split(u'\n'))
    {
        if (!line.isEmpty())
        {
            m_recent.push_back(line);
        }
    }
    // Back where the user left off: the most recent scene, if it still opens.
    if (!m_recent.isEmpty() && !m_mount.empty())
    {
        if (Result<void> opened = openScene(QString{m_recent.front()}); opened)
        {
            return;
        }
        else
        {
            MEOW2_LOG_WARN(m_deps.log, "{} didn't open: {}", toUtf8(m_recent.front()), opened.error());
        }
    }
    startNewScene();
}

SceneDocument::~SceneDocument()
{
    for (const QString& name : m_commandNames)
    {
        m_deps.commands.remove(name);
    }
}

std::filesystem::path SceneDocument::nativePath(const QString& path) const
{
    return m_projectFolder / std::filesystem::path{reinterpret_cast<const char8_t*>(toUtf8(path).c_str())};
}

QString SceneDocument::projectPath(const std::filesystem::path& path) const
{
    std::error_code error;
    const std::filesystem::path relative = std::filesystem::relative(path, m_projectFolder, error);
    if (error || relative.empty() || *relative.begin() == "..")
    {
        return {};
    }
    const std::u8string text = relative.generic_u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<qsizetype>(text.size()));
}

Result<QString> SceneDocument::copyIntoProject(const std::filesystem::path& model)
{
    if (m_mount.empty())
    {
        return fail(ErrorCode::NotFound, "no project folder is open");
    }
    const std::string extension = lowerExtension(model);
    if (extension != ".gltf" && extension != ".glb")
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} isn't a .gltf or .glb file", model.string()));
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(model, error))
    {
        return fail(ErrorCode::NotFound, model.string());
    }
    // The whole folder: a .gltf names its buffers and textures by paths relative to itself.
    const std::filesystem::path target = m_projectFolder / "Assets" / "Models" / model.stem();
    if (!std::filesystem::exists(target / model.filename(), error))
    {
        std::filesystem::create_directories(target, error);
        std::filesystem::copy(model.parent_path(), target,
                              std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing,
                              error);
        if (error)
        {
            return fail(ErrorCode::IoError, std::format("can't copy {} into the project: {}",
                                                        model.parent_path().string(), error.message()));
        }
        MEOW2_LOG_INFO(m_deps.log, "Copied {} into {}", model.parent_path().string(), target.string());
    }
    return projectPath(target / model.filename());
}

Result<void> SceneDocument::mountProject(const std::filesystem::path& folder,
                                         std::optional<Scripting::ScriptLanguage> language)
{
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
    {
        return fail(ErrorCode::IoError, std::format("can't create {}: {}", folder.string(), error.message()));
    }
    // A mount named after the folder's path: the asset manager keeps its records by virtual path, so each project
    // folder gets its own name rather than one "project" mount pointed at different folders over time.
    const std::filesystem::path normal = std::filesystem::absolute(folder, error).lexically_normal();
    const std::string mount =
        std::format("p{:016x}", static_cast<std::uint64_t>(std::hash<std::string>{}(normal.generic_string())));
    if (!m_deps.files.isMounted(mount))
    {
        if (Result<void> mounted = m_deps.files.mountDirectory(mount, normal, FileSystem::MountAccess::ReadWrite);
            !mounted)
        {
            return Unexpected<Error>{mounted.error()};
        }
    }
    // The project's layout (as in Unity): Assets/ for everything imported, Scenes/ for scenes, and a project file
    // that names it. Made when missing, so any folder opened becomes a project.
    std::filesystem::create_directories(normal / "Assets", error);
    std::filesystem::create_directories(normal / "Scenes", error);
    std::string projectFile;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(normal, error))
    {
        if (projectFile.empty() && entry.path().extension() == c_projectExtension)
        {
            const std::u8string name = entry.path().filename().u8string();
            projectFile.assign(reinterpret_cast<const char*>(name.data()), name.size());
        }
    }
    Packaging::ProjectFile project;
    if (projectFile.empty())
    {
        const std::u8string name = normal.filename().u8string();
        project.name.assign(reinterpret_cast<const char*>(name.data()), name.size());
        project.scriptLanguage = language;
        projectFile = project.name + std::string{c_projectExtension};
        if (Result<void> written =
                m_deps.files.writeText(std::format("{}/{}", mount, projectFile), Packaging::writeProjectFile(project));
            !written)
        {
            MEOW2_LOG_WARN(m_deps.log, "Project {}: no project file: {}", normal.string(), written.error());
        }
    }
    else
    {
        Result<std::string> text = m_deps.files.readText(std::format("{}/{}", mount, projectFile));
        Result<Packaging::ProjectFile> parsed =
            text ? Packaging::parseProjectFile(*text) : Result<Packaging::ProjectFile>{Unexpected<Error>{text.error()}};
        if (!parsed)
        {
            // A broken or newer project file isn't overwritten: the user may want it back.
            return fail(parsed.error().code, std::format("{}: {}", projectFile, parsed.error().message));
        }
        project = std::move(*parsed);
    }
    if (Result<std::size_t> scanned = m_deps.assets.scan(mount); !scanned)
    {
        MEOW2_LOG_WARN(m_deps.log, "Project {}: {}", normal.string(), scanned.error());
    }
    m_projectFolder = normal;
    m_mount = mount;
    m_projectFile = std::move(projectFile);
    m_project = std::move(project);
    // An older project without a language takes the one asked for when it's opened (once: it's then saved).
    if (!m_project.scriptLanguage && language)
    {
        m_project.scriptLanguage = language;
        if (Result<void> saved = saveProjectFile(); !saved)
        {
            MEOW2_LOG_WARN(m_deps.log, "Project {}: {}", normal.string(), saved.error());
        }
    }
    if (m_deps.shaders != nullptr)
    {
        m_deps.shaders->openProject(m_projectFolder, m_mount);
    }
    MEOW2_LOG_INFO(m_deps.log, "Project: {}", normal.string());
    return {};
}

Result<void> SceneDocument::saveProjectFile()
{
    if (m_mount.empty())
    {
        return fail(ErrorCode::NotFound, "no project folder is open");
    }
    return m_deps.files.writeText(std::format("{}/{}", m_mount, m_projectFile), Packaging::writeProjectFile(m_project));
}

Result<void> SceneDocument::setInputActions(std::vector<Input::InputAction> actions)
{
    if (Result<void> checked = Input::checkActions(actions); !checked)
    {
        return checked;
    }
    std::swap(m_project.actions, actions);
    Result<void> saved = saveProjectFile();
    if (!saved)
    {
        std::swap(m_project.actions, actions);
    }
    return saved;
}

Result<void> SceneDocument::setCollisionLayers(std::vector<Physics::CollisionLayerDesc> layers)
{
    if (const Result<Physics::CollisionLayers> checked = Physics::CollisionLayers::create(layers); !checked)
    {
        return Unexpected<Error>{checked.error()};
    }
    std::swap(m_project.collisionLayers, layers);
    Result<void> saved = saveProjectFile();
    if (!saved)
    {
        std::swap(m_project.collisionLayers, layers);
    }
    return saved;
}

Result<Packaging::InstallerDetails> SceneDocument::installerDetails(UuidGenerator& ids)
{
    if (!m_project.gameId.isValid())
    {
        m_project.gameId = ids.next<IdKind::Game>();
        if (Result<void> saved = saveProjectFile(); !saved)
        {
            m_project.gameId = {}; // an installer whose ID is forgotten could never be updated
            return Unexpected<Error>{saved.error()};
        }
    }
    Packaging::InstallerDetails details{.publisher = m_project.publisher, .id = m_project.gameId};
    if (!m_project.gameVersion.empty())
    {
        details.version = m_project.gameVersion;
    }
    return details;
}

QStringList SceneDocument::scriptsInOtherLanguage() const
{
    QStringList found;
    if (!m_project.scriptLanguage)
    {
        return found;
    }
    std::error_code error;
    for (auto entry = std::filesystem::recursive_directory_iterator{m_projectFolder / "Assets", error};
         !error && entry != std::filesystem::recursive_directory_iterator{}; entry.increment(error))
    {
        const std::u8string name = entry->path().filename().u8string();
        const std::optional<Scripting::ScriptLanguage> language =
            Scripting::scriptLanguageOf(std::string_view{reinterpret_cast<const char*>(name.data()), name.size()});
        if (language && *language != *m_project.scriptLanguage && entry->is_regular_file(error))
        {
            found.push_back(projectPath(entry->path()));
        }
    }
    found.sort();
    return found;
}

Result<std::string> SceneDocument::virtualPath(const QString& path, std::initializer_list<const char*> extensions) const
{
    if (m_mount.empty())
    {
        return fail(ErrorCode::NotFound, "no project folder is open");
    }
    const std::string text = toUtf8(path);
    const std::filesystem::path relative{reinterpret_cast<const char8_t*>(text.c_str())};
    // Inside the project only (techstack §20): no drive, no leading slash, no step up. A ':' is refused everywhere, as
    // the file system does: elsewhere than on Windows "C:/Game" would be a folder named "C:".
    if (text.empty())
    {
        return fail(ErrorCode::InvalidArgument, "no path given (a file outside the project folder has none)");
    }
    if (text.find(':') != std::string::npos || relative.has_root_name() || relative.has_root_directory() ||
        std::ranges::any_of(relative, [](const std::filesystem::path& part) { return part == ".."; }))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' isn't a path inside the project (relative, without ..)", text));
    }
    const std::string extension = lowerExtension(relative);
    if (extensions.size() != 0 &&
        std::ranges::none_of(extensions, [&extension](const char* wanted) { return extension == wanted; }))
    {
        std::string allowed;
        for (const char* wanted : extensions)
        {
            allowed += allowed.empty() ? wanted : std::format(" or {}", wanted);
        }
        return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't a {} file", text, allowed));
    }
    const std::u8string generic = relative.lexically_normal().generic_u8string();
    return m_mount + "/" + std::string{reinterpret_cast<const char*>(generic.data()), generic.size()};
}

Packaging::GamePackageDesc SceneDocument::packageDesc() const
{
    if (m_deps.shaders != nullptr)
    {
        m_deps.shaders->compileNow(); // packing writes the same files as a compile in the background would
    }
    return {.projectFolder = m_mount,
            .projectFile = m_projectFile,
            .cookedFolder = m_deps.files.isMounted(c_cookedMount) ? std::string{c_cookedMount} : std::string{},
            .dotnet = m_deps.dotnet,
            .shaders = m_deps.shaders != nullptr ? m_deps.shaders->cooker() : nullptr};
}

bool SceneDocument::playing() const
{
    return m_deps.world.playing();
}

Result<void> SceneDocument::checkUnsaved(const QJsonObject& parameters) const
{
    if (hasUnsavedChanges() && !parameters.value(u"discard").toBool(false))
    {
        return fail(ErrorCode::InvalidArgument,
                    "the scene has unsaved changes: save it first, or pass discard = true to drop them");
    }
    return {};
}

Renderer::GpuScene* SceneDocument::gpu()
{
    return m_deps.renderer != nullptr ? &m_deps.renderer->scene() : nullptr;
}

Renderer::GpuScene* SceneDocument::freshGpu()
{
    if (m_deps.renderer == nullptr)
    {
        return nullptr;
    }
    if (Result<void> reset = m_deps.renderer->resetScene(); !reset)
    {
        MEOW2_LOG_ERROR(m_deps.log, "The GPU scene wasn't emptied, old meshes stay loaded: {}", reset.error());
    }
    return &m_deps.renderer->scene();
}

void SceneDocument::startNewScene(Scene::SceneMode mode)
{
    m_deps.world.newScene([this] { return freshGpu(); }, mode);
    m_scenePath.clear();
    m_prefab = {};
    m_returnTo.clear();
    m_deps.history.clear(); // undo steps refer to the old scene's entities
}

Result<void> SceneDocument::openScene(const QString& path)
{
    Result<std::string> file = virtualPath(path, {".m2scene"});
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }
    Result<Assets::SceneReadReport> read = m_deps.world.openScene(*file, [this] { return freshGpu(); });
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    m_scenePath = path;
    m_prefab = {};
    m_returnTo.clear();
    m_deps.history.clear();
    rememberScene(path);
    MEOW2_LOG_INFO(m_deps.log, "Opened {}: {} entities ({} warnings)", toUtf8(path), read->entities,
                   read->warnings.size());
    return {};
}

Result<void> SceneDocument::openPrefabFile(const QString& path)
{
    Result<std::string> file = virtualPath(path, {Assets::c_prefabExtension.data()});
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }
    if (!m_deps.files.exists(*file))
    {
        return fail(ErrorCode::NotFound, std::format("'{}' doesn't exist", toUtf8(path)));
    }
    Result<AssetId> prefab = m_deps.assets.importSource(*file);
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    const std::optional<Scene::Environment> before = m_deps.world.environment();
    if (Result<Assets::SceneReadReport> read = m_deps.world.openScene(*file, [this] { return freshGpu(); }); !read)
    {
        return Unexpected<Error>{read.error()};
    }
    // A prefab has no settings: it's lit by a plain sun and sky, or seen as 2D when it was opened from a 2D scene.
    const bool twoD = before && before->mode == Scene::SceneMode::TwoD;
    Scene::setEnvironment(m_deps.world.scene(), twoD ? *before : c_newSceneEnvironment);
    m_scenePath = path;
    m_prefab = *prefab;
    m_deps.history.clear();
    m_deps.world.markChanged();
    MEOW2_LOG_INFO(m_deps.log, "Opened the prefab {}", toUtf8(path));
    return {};
}

Result<void> SceneDocument::saveScene(const QString& path)
{
    if (m_prefab.isValid())
    {
        if (path != m_scenePath)
        {
            return fail(ErrorCode::InvalidArgument, "a prefab is open: prefab.close goes back to the scene first");
        }
        Result<std::string> prefabFile = virtualPath(path, {Assets::c_prefabExtension.data()});
        if (!prefabFile)
        {
            return Unexpected<Error>{prefabFile.error()};
        }
        if (Result<void> saved = m_deps.world.savePrefab(*prefabFile); !saved)
        {
            return Unexpected<Error>{saved.error()};
        }
        m_deps.history.markClean();
        MEOW2_LOG_INFO(m_deps.log, "Saved the prefab {}", toUtf8(path));
        return {};
    }
    Result<std::string> file = virtualPath(path, {".m2scene"});
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }
    if (Result<void> saved = m_deps.world.saveScene(*file); !saved)
    {
        return Unexpected<Error>{saved.error()};
    }
    m_scenePath = path;
    m_deps.history.markClean();
    rememberScene(path);
    MEOW2_LOG_INFO(m_deps.log, "Saved {}", toUtf8(path));
    return {};
}

void SceneDocument::rememberScene(QString path)
{
    // By value: `path` may be an element of m_recent itself (reopening the most recent scene), which removeAll() below
    // would destroy while it's still needed.

    m_recent.removeAll(path);
    m_recent.prepend(path);
    while (static_cast<std::size_t>(m_recent.size()) > c_maxRecentScenes)
    {
        m_recent.removeLast();
    }
    m_deps.config.setString(c_recentScenesKey, toUtf8(m_recent.join(u'\n')));
    if (Result<void> saved = m_deps.config.save(); !saved)
    {
        MEOW2_LOG_WARN(m_deps.log, "Recent scenes not saved: {}", saved.error());
    }
}

void SceneDocument::registerCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        // While the scene is being simulated (Play), nothing may replace, save or import into it: Stop throws the
        // simulation away, and a save would keep its state. The queries still answer.
        if (info.kind == CommandKind::Action)
        {
            info.isEnabled = [this, enabled = std::move(info.isEnabled)]
            {
                return !m_deps.world.playing() && (!enabled || enabled());
            };
        }
        m_commandNames.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "scene commands are registered once, by the one document");
    };

    add({.name = u"project.open"_s,
         .description =
             u"Opens a project: a folder (made if it doesn't exist) with Assets/ for what's imported, Scenes/ for "
             u"scenes and a <name>.m2project file, added if missing. Starts a new scene in it."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s, .schema = pathParameter(u"The folder, a full native path."_s), .required = true},
              {.name = u"discard"_s, .schema = discardParameter(), .required = false},
              {.name = u"scriptLanguage"_s,
               .schema = languageParameter(u"The language of every script of a new project (or of an older one "
                                           u"that has none yet); it can't be changed afterwards."_s),
               .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> unsaved = checkUnsaved(parameters); !unsaved)
            {
                return Unexpected<Error>{unsaved.error()};
            }
            Result<std::optional<Scripting::ScriptLanguage>> language = languageFrom(parameters, u"scriptLanguage"_s);
            if (!language)
            {
                return Unexpected<Error>{language.error()};
            }
            const std::string text = toUtf8(parameters.value(u"path").toString());
            const std::filesystem::path folder{reinterpret_cast<const char8_t*>(text.c_str())};
            if (!folder.is_absolute())
            {
                return fail(ErrorCode::InvalidArgument, "the project folder must be a full path");
            }
            if (Result<void> mounted = mountProject(folder, *language); !mounted)
            {
                return Unexpected<Error>{mounted.error()};
            }
            m_deps.config.setString(c_projectKey, m_projectFolder.string());
            m_recent.clear(); // recent scenes are paths in the old project
            m_deps.config.setString(c_recentScenesKey, "");
            static_cast<void>(m_deps.config.save());
            startNewScene();
            return CommandOutcome{};
        });

    add({.name = u"project.info"_s,
         .description =
             u"The open project: its folder, name, script language (null until chosen), the scene a packed "
             u"game starts in, its version and publisher, and any scripts written in a language other than the project's."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            return CommandOutcome{
                .result = QJsonObject{
                    {u"folder"_s, QString::fromStdString(m_projectFolder.string())},
                    {u"name"_s, QString::fromStdString(m_project.name)},
                    {u"scriptLanguage"_s,
                     m_project.scriptLanguage
                         ? QJsonValue{QString::fromUtf8(Scripting::scriptLanguageId(*m_project.scriptLanguage))}
                         : QJsonValue{QJsonValue::Null}},
                    {u"startScene"_s, QString::fromStdString(m_project.startScene)},
                    {u"loadingScene"_s, QString::fromStdString(m_project.loadingScene)},
                    {u"gameVersion"_s, m_project.gameVersion.empty() ? QString{Packaging::c_defaultGameVersion.data()}
                                                                     : QString::fromStdString(m_project.gameVersion)},
                    {u"publisher"_s, QString::fromStdString(m_project.publisher)},
                    {u"scriptsInOtherLanguage"_s, QJsonArray::fromStringList(scriptsInOtherLanguage())}}};
        });

    add({.name = u"project.setScriptLanguage"_s,
         .description = u"Chooses the language every script of the project is written in. Only once: a project's "
                        u"language can't be changed. Nothing to undo."_s,
         .parameters = objectSchema(
             {{.name = u"language"_s, .schema = languageParameter(u"lua or csharp."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::optional<Scripting::ScriptLanguage>> language = languageFrom(parameters, u"language"_s);
            if (!language)
            {
                return Unexpected<Error>{language.error()};
            }
            if (m_mount.empty())
            {
                return fail(ErrorCode::NotFound, "no project folder is open");
            }
            if (m_project.scriptLanguage)
            {
                if (*m_project.scriptLanguage == **language)
                {
                    return CommandOutcome{};
                }
                return fail(ErrorCode::InvalidArgument,
                            std::format("the project's scripts are {}: a project's language can't be changed",
                                        Scripting::scriptLanguageName(*m_project.scriptLanguage)));
            }
            m_project.scriptLanguage = *language;
            if (Result<void> saved = saveProjectFile(); !saved)
            {
                m_project.scriptLanguage.reset();
                return Unexpected<Error>{saved.error()};
            }
            MEOW2_LOG_INFO(m_deps.log, "Project {}: scripts are {}", m_project.name,
                           Scripting::scriptLanguageName(**language));
            return CommandOutcome{};
        });

    add({.name = u"project.setStartScene"_s,
         .description = u"Sets the scene a packed game starts in, a .m2scene of the project. Nothing to undo."_s,
         .parameters =
             objectSchema({{.name = u"path"_s,
                            .schema = pathParameter(u"Relative to the project folder, e.g. Scenes/Main.m2scene."_s),
                            .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> checked = virtualPath(path, {".m2scene"});
            if (!checked)
            {
                return Unexpected<Error>{checked.error()};
            }
            if (!m_deps.files.exists(*checked))
            {
                return fail(ErrorCode::NotFound, std::format("{} doesn't exist", toUtf8(path)));
            }
            const std::string previous = m_project.startScene;
            m_project.startScene = toUtf8(path);
            if (Result<void> saved = saveProjectFile(); !saved)
            {
                m_project.startScene = previous;
                return Unexpected<Error>{saved.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"project.setLoadingScene"_s,
         .description =
             u"Sets the scene shown while another one loads, for every scene.open that names none itself; an "
             u"empty path: none. With it, changing scenes never stops the game. Nothing to undo."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s,
               .schema = pathParameter(u"Relative to the project folder, e.g. Scenes/Loading.m2scene; empty: none."_s),
               .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            if (!path.isEmpty())
            {
                Result<std::string> checked = virtualPath(path, {".m2scene"});
                if (!checked)
                {
                    return Unexpected<Error>{checked.error()};
                }
                if (!m_deps.files.exists(*checked))
                {
                    return fail(ErrorCode::NotFound, std::format("{} doesn't exist", toUtf8(path)));
                }
            }
            const std::string previous = m_project.loadingScene;
            m_project.loadingScene = toUtf8(path);
            if (Result<void> saved = saveProjectFile(); !saved)
            {
                m_project.loadingScene = previous;
                return Unexpected<Error>{saved.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"project.setGameDetails"_s,
         .description = u"Sets what the game's installer says: its version and who publishes it. Raise the version for "
                        u"every release: an installer only replaces the same or an older one. Nothing to undo."_s,
         .parameters = objectSchema(
             {{.name = u"version"_s,
               .schema = propertySchema(u"string"_s, u"Three numbers, e.g. 1.2.0; at most 255.255.65535."_s),
               .required = false},
              {.name = u"publisher"_s,
               .schema = propertySchema(u"string"_s, u"Who makes the game; empty: the game's name is shown."_s),
               .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Packaging::ProjectFile changed = m_project;
            if (parameters.contains(u"version"))
            {
                changed.gameVersion = toUtf8(parameters.value(u"version").toString());
                if (Result<void> checked = Packaging::checkGameVersion(changed.gameVersion); !checked)
                {
                    return Unexpected<Error>{checked.error()};
                }
            }
            if (parameters.contains(u"publisher"))
            {
                changed.publisher = toUtf8(parameters.value(u"publisher").toString());
                if (Result<void> checked = Packaging::checkPublisher(changed.publisher); !checked)
                {
                    return Unexpected<Error>{checked.error()};
                }
            }
            if (changed == m_project)
            {
                return CommandOutcome{};
            }
            std::swap(m_project, changed);
            if (Result<void> saved = saveProjectFile(); !saved)
            {
                std::swap(m_project, changed);
                return Unexpected<Error>{saved.error()};
            }
            return CommandOutcome{};
        });

    QJsonObject level = propertySchema(u"integer"_s, u"zstd's compression level, 1 (fastest) to 22 (smallest); "
                                                     u"19 by default."_s);
    level.insert(u"minimum", 1);
    level.insert(u"maximum", 22);
    add({.name = u"project.pack"_s,
         .description =
             u"Packs the project into one game package (.m2pak): its project file, Assets/, Scenes/ and the engine's "
             u"cooked shaders, compressed with zstd. Needs a script language and a start scene, and refuses scripts in "
             u"another language. Save the scene first: files are packed as they are on disk."_s,
         .parameters = objectSchema({{.name = u"output"_s,
                                      .schema = pathParameter(u"Relative to the project folder, ending in .m2pak; "
                                                              u"Builds/<name>.m2pak by default."_s),
                                      .required = false},
                                     {.name = u"level"_s, .schema = level, .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString output = parameters.contains(u"output")
                                       ? parameters.value(u"output").toString()
                                       : u"Builds/%1.m2pak"_s.arg(QString::fromStdString(m_project.name));
            if (Result<std::string> checked = virtualPath(output, {".m2pak"}); !checked)
            {
                return Unexpected<Error>{checked.error()};
            }
            Packaging::GamePackageDesc desc = packageDesc();
            desc.output = nativePath(output);
            desc.compressionLevel = parameters.value(u"level").toInt(FileSystem::c_defaultPackageCompressionLevel);
            Result<Packaging::GamePackageReport> report =
                Packaging::packGame(m_deps.files, desc, &m_deps.world.jobs(), m_deps.log);
            if (!report)
            {
                return Unexpected<Error>{report.error()};
            }
            return CommandOutcome{.result =
                                      QJsonObject{{u"output"_s, output},
                                                  {u"files"_s, static_cast<qint64>(report->files)},
                                                  {u"compressedFiles"_s, static_cast<qint64>(report->compressedFiles)},
                                                  {u"bytes"_s, static_cast<qint64>(report->size)},
                                                  {u"packageBytes"_s, static_cast<qint64>(report->packageSize)}}};
        });

    QJsonObject sceneMode = propertySchema(
        u"string"_s,
        u"3d (the default): a sky, a perspective camera; 2d: a background colour, an orthographic camera."_s);
    sceneMode.insert(u"enum", QJsonArray{u"3d"_s, u"2d"_s});
    add({.name = u"scene.new"_s,
         .description = u"Starts a new, untitled scene with a main camera and an Environment: a 3D one, or a 2D one "
                        u"viewed from the front."_s,
         .parameters = objectSchema({{.name = u"discard"_s, .schema = discardParameter(), .required = false},
                                     {.name = u"mode"_s, .schema = sceneMode, .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> unsaved = checkUnsaved(parameters); !unsaved)
            {
                return Unexpected<Error>{unsaved.error()};
            }
            startNewScene(parameters.value(u"mode").toString() == u"2d" ? Scene::SceneMode::TwoD
                                                                        : Scene::SceneMode::ThreeD);
            return CommandOutcome{};
        });

    add({.name = u"scene.open"_s,
         .description = u"Opens a scene file (.m2scene) of the project, with the models it uses."_s,
         .parameters =
             objectSchema({{.name = u"path"_s,
                            .schema = pathParameter(u"Relative to the project folder, e.g. Levels/Main.m2scene."_s),
                            .required = true},
                           {.name = u"discard"_s, .schema = discardParameter(), .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> unsaved = checkUnsaved(parameters); !unsaved)
            {
                return Unexpected<Error>{unsaved.error()};
            }
            if (Result<void> opened = openScene(parameters.value(u"path").toString()); !opened)
            {
                return Unexpected<Error>{opened.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"scene.save"_s,
         .description = u"Saves the scene to its file. An untitled scene needs scene.saveAs."_s,
         .isEnabled =
             [this]
         {
             return !m_scenePath.isEmpty();
         }},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            if (m_scenePath.isEmpty())
            {
                return fail(ErrorCode::InvalidArgument, "the scene is untitled: use scene.saveAs with a path");
            }
            if (Result<void> saved = saveScene(m_scenePath); !saved)
            {
                return Unexpected<Error>{saved.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"scene.saveAs"_s,
         .description = u"Saves the scene to a .m2scene file of the project, which becomes the scene's file."_s,
         .parameters = objectSchema({{.name = u"path"_s,
                                      .schema = pathParameter(u"Relative to the project folder, ending in .m2scene."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> saved = saveScene(parameters.value(u"path").toString()); !saved)
            {
                return Unexpected<Error>{saved.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"prefab.open"_s,
         .description =
             u"Opens a prefab (.m2prefab) on its own, to edit it like a small scene: every entity command works on it, "
             u"and scene.save writes it. Its copies in the project's scenes follow. prefab.close goes back."_s,
         .parameters =
             objectSchema({{.name = u"path"_s,
                            .schema = pathParameter(u"Relative to the project folder, ending in .m2prefab."_s),
                            .required = true},
                           {.name = u"discard"_s, .schema = discardParameter(), .required = false}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (Result<void> unsaved = checkUnsaved(parameters); !unsaved)
            {
                return Unexpected<Error>{unsaved.error()};
            }
            const QString before = m_scenePath;
            const QString path = parameters.value(u"path").toString();
            if (Result<void> opened = openPrefabFile(path); !opened)
            {
                return Unexpected<Error>{opened.error()};
            }
            if (path != before)
            {
                m_returnTo.push_back(before); // a prefab opened from a prefab goes back to that one
            }
            return CommandOutcome{};
        });

    add({.name = u"prefab.close"_s,
         .description = u"Leaves a prefab opened with prefab.open: back to the scene (or prefab) open before, read "
                        u"again, so its copies are as the prefab now is. Coming from an untitled scene, starts a new "
                        u"one."_s,
         .parameters = objectSchema({{.name = u"discard"_s, .schema = discardParameter(), .required = false}}),
         .isEnabled =
             [this]
         {
             return editingPrefab();
         }},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (!editingPrefab())
            {
                return fail(ErrorCode::InvalidArgument, "no prefab is open");
            }
            if (Result<void> unsaved = checkUnsaved(parameters); !unsaved)
            {
                return Unexpected<Error>{unsaved.error()};
            }
            QStringList returnTo = m_returnTo;
            const QString back = returnTo.isEmpty() ? QString{} : returnTo.takeLast();
            if (back.endsWith(QLatin1StringView{Assets::c_prefabExtension.data()}, Qt::CaseInsensitive))
            {
                if (Result<void> opened = openPrefabFile(back); !opened)
                {
                    return Unexpected<Error>{opened.error()};
                }
                m_returnTo = std::move(returnTo);
                return CommandOutcome{};
            }
            if (back.isEmpty())
            {
                startNewScene(Scene::is2D(m_deps.world.scene()) ? Scene::SceneMode::TwoD : Scene::SceneMode::ThreeD);
                return CommandOutcome{};
            }
            if (Result<void> opened = openScene(back); !opened)
            {
                return Unexpected<Error>{opened.error()};
            }
            return CommandOutcome{};
        });

    add({.name = u"scene.info"_s,
         .description = u"The scene's file, whether it's a prefab opened on its own (prefab), whether it has unsaved "
                        u"changes, the project folder and recent scenes."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            return CommandOutcome{
                .result = QJsonObject{{u"path"_s, m_scenePath},
                                      {u"prefab"_s, editingPrefab()},
                                      {u"unsaved"_s, hasUnsavedChanges()},
                                      {u"project"_s, QString::fromStdString(m_projectFolder.string())},
                                      {u"recent"_s, QJsonArray::fromStringList(m_recent)},
                                      {u"entities"_s, static_cast<qint64>(m_deps.world.scene().entityCount())}}};
        });

    add({.name = u"asset.list"_s,
         .description =
             u"The project's scene files (.m2scene), prefabs (.m2prefab), models (.gltf, .glb), materials "
             u"(.m2material), textures "
             u"(.png, .jpg), sounds (.wav, .mp3, .flac, .ogg), fonts (.ttf, .otf), behaviour trees (.m2tree) and "
             u"compute shaders (.m2compute), relative to the project."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QStringList scenes;
            QStringList prefabs;
            QStringList models;
            QStringList materials;
            QStringList textures;
            QStringList sounds;
            QStringList fonts;
            QStringList behaviorTrees;
            QStringList computeShaders;
            std::error_code error;
            for (auto entry = std::filesystem::recursive_directory_iterator{m_projectFolder, error};
                 !error && entry != std::filesystem::recursive_directory_iterator{}; entry.increment(error))
            {
                if (!entry->is_regular_file(error))
                {
                    continue;
                }
                const std::string extension = lowerExtension(entry->path());
                if (extension == Assets::c_sceneExtension)
                {
                    scenes.push_back(projectPath(entry->path()));
                }
                else if (extension == Assets::c_prefabExtension)
                {
                    prefabs.push_back(projectPath(entry->path()));
                }
                else if (extension == ".gltf" || extension == ".glb")
                {
                    models.push_back(projectPath(entry->path()));
                }
                else if (extension == Assets::c_materialExtension)
                {
                    materials.push_back(projectPath(entry->path()));
                }
                else if (extension == ".png" || extension == ".jpg" || extension == ".jpeg")
                {
                    textures.push_back(projectPath(entry->path()));
                }
                else if (Assets::isSoundExtension(extension))
                {
                    sounds.push_back(projectPath(entry->path()));
                }
                else if (Assets::isFontExtension(extension))
                {
                    fonts.push_back(projectPath(entry->path()));
                }
                else if (extension == Ai::c_behaviorTreeExtension)
                {
                    behaviorTrees.push_back(projectPath(entry->path()));
                }
                else if (extension == Assets::c_computeExtension)
                {
                    computeShaders.push_back(projectPath(entry->path()));
                }
            }
            scenes.sort();
            prefabs.sort();
            models.sort();
            materials.sort();
            textures.sort();
            sounds.sort();
            fonts.sort();
            behaviorTrees.sort();
            computeShaders.sort();
            return CommandOutcome{.result =
                                      QJsonObject{{u"scenes"_s, QJsonArray::fromStringList(scenes)},
                                                  {u"prefabs"_s, QJsonArray::fromStringList(prefabs)},
                                                  {u"models"_s, QJsonArray::fromStringList(models)},
                                                  {u"materials"_s, QJsonArray::fromStringList(materials)},
                                                  {u"textures"_s, QJsonArray::fromStringList(textures)},
                                                  {u"sounds"_s, QJsonArray::fromStringList(sounds)},
                                                  {u"fonts"_s, QJsonArray::fromStringList(fonts)},
                                                  {u"behaviorTrees"_s, QJsonArray::fromStringList(behaviorTrees)},
                                                  {u"computeShaders"_s, QJsonArray::fromStringList(computeShaders)}}};
        });

    add({.name = u"asset.importModel"_s,
         .description = u"Brings a glTF model (.gltf or .glb) of the project into the scene, under one root entity."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s, .schema = pathParameter(u"Relative to the project folder."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> source = virtualPath(path, {".gltf", ".glb"});
            if (!source)
            {
                return Unexpected<Error>{source.error()};
            }
            Result<std::vector<entt::entity>> made = m_deps.world.importModel(*source, gpu());
            if (!made)
            {
                return Unexpected<Error>{made.error()};
            }
            // Undo destroys what was made; redo imports again (new entities, the same meshes and mesh IDs). By ID: a
            // scene put back from a snapshot (Stop, an applied prefab) has other handles for the same entities.
            const auto idsOf = [this](const std::vector<entt::entity>& handles)
            {
                std::vector<EntityId> ids;
                for (const entt::entity entity : handles)
                {
                    ids.push_back(m_deps.world.scene().idOf(entity));
                }
                return ids;
            };
            auto entities = std::make_shared<std::vector<EntityId>>(idsOf(*made));
            const std::string file = *source;
            const QString root = m_deps.world.scene().registry().get<Scene::NameComponent>(made->front()).name.c_str();
            return CommandOutcome{
                .result = QJsonObject{{u"root"_s, QString::fromStdString(entities->front().uuid().toString())},
                                      {u"entities"_s, static_cast<qint64>(entities->size())}},
                .undoStep =
                    UndoStep{.label = u"Import "_s + root,
                             .undo =
                                 [this, entities]
                             {
                                 std::vector<entt::entity> handles;
                                 for (const EntityId id : *entities)
                                 {
                                     if (const std::optional<entt::entity> entity = m_deps.world.scene().find(id))
                                     {
                                         handles.push_back(*entity);
                                     }
                                 }
                                 m_deps.world.destroyEntities(handles);
                             },
                             .redo =
                                 [this, entities, file, idsOf]
                             {
                                 if (Result<std::vector<entt::entity>> again = m_deps.world.importModel(file, gpu()))
                                 {
                                     *entities = idsOf(*again);
                                 }
                             }}};
        });
}
} // namespace Meow2::Editor
