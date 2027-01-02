/// @file
/// @brief Opening a game package (GamePackage.h).

#include "Meow2/Packaging/GamePackage.h"

#include "Meow2/Core/Version.h"
#include "Meow2/Packaging/ProjectFile.h"
#include "Meow2/Platform/FileSystem/FileSystem.h"
#include "Meow2/Platform/FileSystem/Package.h"

#include <format>
#include <string_view>
#include <system_error>

namespace Meow2::Packaging
{
Result<OpenedGame> openGame(FileSystem::FileSystem& files, const std::filesystem::path& path, Log::Logger& log)
{
    Result<std::shared_ptr<const FileSystem::Package>> package = FileSystem::Package::open(path);
    if (!package)
    {
        return Unexpected<Error>{package.error()};
    }
    const FileSystem::Package& opened = **package;
    Result<std::vector<std::byte>> manifestBytes = opened.read(c_packageManifestPath);
    if (!manifestBytes)
    {
        return fail(ErrorCode::NotFound,
                    std::format("{}: not a game package (no {})", path.string(), c_packageManifestPath));
    }
    Result<PackageManifest> manifest = parsePackageManifest(
        std::string_view{reinterpret_cast<const char*>(manifestBytes->data()), manifestBytes->size()});
    if (!manifest)
    {
        return fail(manifest.error().code, std::format("{}: {}", path.string(), manifest.error().message));
    }
    // Every part the game needs, before anything is mounted.
    for (const std::string& part : {std::format("{}/{}", c_packageProjectFolder, manifest->projectFile),
                                    std::format("{}/{}", c_packageProjectFolder, manifest->startScene)})
    {
        if (opened.find(part) == nullptr)
        {
            return fail(ErrorCode::NotFound, std::format("{}: {} is missing", path.string(), part));
        }
    }
    if (!Scripting::scriptLanguageAvailable(manifest->scriptLanguage))
    {
        return fail(ErrorCode::Unsupported,
                    std::format("{}: its scripts are {}, which this build doesn't run", path.string(),
                                Scripting::scriptLanguageName(manifest->scriptLanguage)));
    }
    // The project file, for what the manifest doesn't repeat: the input actions and collision layers.
    Result<std::vector<std::byte>> projectBytes =
        opened.read(std::format("{}/{}", c_packageProjectFolder, manifest->projectFile));
    if (!projectBytes)
    {
        return Unexpected<Error>{projectBytes.error()};
    }
    Result<ProjectFile> project =
        parseProjectFile(std::string_view{reinterpret_cast<const char*>(projectBytes->data()), projectBytes->size()});
    if (!project)
    {
        return fail(project.error().code, std::format("{}: {}", path.string(), project.error().message));
    }
    OpenedGame game{.manifest = std::move(*manifest),
                    .package = *package,
                    .startScene = {},
                    .compiledScripts = {},
                    .apiImage = {},
                    .actions = std::move(project->actions),
                    .collisionLayers = std::move(project->collisionLayers),
                    .loadingScene = std::move(project->loadingScene)};
    if (game.manifest.scriptLanguage == Scripting::ScriptLanguage::CSharp)
    {
        Result<std::vector<std::byte>> api =
            opened.read(std::format("{}/{}", c_packageScriptsFolder, c_packageApiAssembly));
        if (!api)
        {
            return fail(ErrorCode::NotFound,
                        std::format("{}: its C# scripts aren't compiled (no {}): pack the game again", path.string(),
                                    c_packageApiAssembly));
        }
        game.apiImage = std::move(*api);
        // The package's cooked/ is mounted at c_gameCookedMount, so cooked/scripts is under it as "scripts".
        game.compiledScripts = std::format("{}/scripts", c_gameCookedMount);
    }
    if (game.manifest.engineVersion != c_versionString)
    {
        MEOW2_LOG_WARN(log, "{} was packed by engine {}; this is {}", path.string(), game.manifest.engineVersion,
                       c_versionString);
    }

    if (Result<void> mounted = files.mountPackage(c_gameMount, game.package, c_packageProjectFolder); !mounted)
    {
        return Unexpected<Error>{mounted.error()};
    }
    if (opened.isFolder(c_packageCookedFolder))
    {
        if (Result<void> mounted = files.mountPackage(c_gameCookedMount, game.package, c_packageCookedFolder); !mounted)
        {
            static_cast<void>(files.unmount(c_gameMount));
            return Unexpected<Error>{mounted.error()};
        }
    }
    game.startScene = std::format("{}/{}", c_gameMount, game.manifest.startScene);
    MEOW2_LOG_INFO(log, "Opened {} ({}, {} scripts, {} files)", game.manifest.name, path.string(),
                   Scripting::scriptLanguageName(game.manifest.scriptLanguage), opened.entries().size());
    return game;
}

Result<std::filesystem::path> findGamePackage(const std::filesystem::path& folder)
{
    std::error_code error;
    std::filesystem::path found;
    int count = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator{folder, error})
    {
        if (entry.is_regular_file(error) && entry.path().extension() == ".m2pak")
        {
            found = entry.path();
            ++count;
        }
    }
    if (count == 0)
    {
        return fail(ErrorCode::NotFound, std::format("no game package (.m2pak) in {}", folder.string()));
    }
    if (count > 1)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} game packages in {}: say which with --package <file>", count, folder.string()));
    }
    return found;
}
} // namespace Meow2::Packaging
