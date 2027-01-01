/// @file
/// @brief Meow2Packer entry point (composition root): packs a project folder into a game package (`.m2pak`) with the
///        engine's cooked shaders, compiling C# scripts on the way, or exports it as a game folder (techstack.md §15).
///
/// @code
/// Meow2Packer <project folder> [--output <file>] [--level <1..22>]
/// Meow2Packer <project folder> --export <folder> [--name <game>] [--level <1..22>] [--installer]
/// @endcode
/// The project folder holds one `.m2project`; the package goes to `--output`, by default `Builds/<name>.m2pak` in the
/// project folder. `--export` makes the whole game folder instead, as the editor's File → Export game does: the
/// Meow2Player next to this exe (or a more optimised one), the package and what they need. `--installer` also
/// builds a Windows installer beside that folder, with the WiX Toolset. The cooked shaders come from
/// `cooked/` next to the exe. Exit code 0 when packed, 1 when refused (the reason on stderr: a missing start scene, C#
/// that doesn't compile with `path:line`), 2 for bad arguments.

#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Core/CpuFeatures.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/LeakCheck.h>
#include <Meow2/Core/Process.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Graphics/Shader/ShaderCompiler.h>
#include <Meow2/Packaging/GameExporter.h>
#include <Meow2/Packaging/GamePackager.h>
#include <Meow2/Packaging/PlayerBuild.h>
#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
namespace fs = std::filesystem;

#if MEOW2_SHADER_TOOLS
/// @brief Whether a folder holds a compute shader, at any depth.
bool hasComputeShaders(const fs::path& folder)
{
    std::error_code error;
    for (auto entry = fs::recursive_directory_iterator{folder, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error))
    {
        if (entry->path().extension() == Meow2::Assets::c_computeExtension)
        {
            return true;
        }
    }
    return false;
}
#endif

/// @brief The command line. Plain data.
struct Options
{
    fs::path project; ///< The project folder.
    fs::path output;  ///< The package; empty: `Builds/<name>.m2pak` in the project.
    fs::path exportFolder; ///< The game folder to export to; empty: only pack.
    std::string name;      ///< The exported game's name; empty: the project's.
    bool installer = false; ///< Also build an installer.
    int level = Meow2::FileSystem::c_defaultPackageCompressionLevel; ///< zstd's level.
};

/// @brief Reads the command line; nothing when it's wrong.
std::optional<Options> parseArguments(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument{argv[i]};
        if (argument == "--output" && i + 1 < argc)
        {
            options.output = argv[++i];
        }
        else if (argument == "--export" && i + 1 < argc)
        {
            options.exportFolder = argv[++i];
        }
        else if (argument == "--name" && i + 1 < argc)
        {
            options.name = argv[++i];
        }
        else if (argument == "--installer")
        {
            options.installer = true;
        }
        else if (argument == "--level" && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            if (std::from_chars(value.data(), value.data() + value.size(), options.level).ec != std::errc{} ||
                options.level < 1 || options.level > 22)
            {
                return std::nullopt;
            }
        }
        else if (options.project.empty() && !argument.starts_with("--"))
        {
            options.project = argument;
        }
        else
        {
            return std::nullopt;
        }
    }
    if (options.project.empty() || (!options.output.empty() && !options.exportFolder.empty()) ||
        (options.installer && options.exportFolder.empty()))
    {
        return std::nullopt;
    }
    return options;
}

/// @brief The one `.m2project` file in a folder.
Meow2::Result<fs::path> findProjectFile(const fs::path& folder)
{
    std::error_code error;
    std::optional<fs::path> found;
    for (const fs::directory_entry& entry : fs::directory_iterator{folder, error})
    {
        if (entry.path().extension() == ".m2project")
        {
            if (found)
            {
                return Meow2::fail(Meow2::ErrorCode::InvalidArgument,
                                   std::format("{} has more than one .m2project", folder.string()));
            }
            found = entry.path();
        }
    }
    if (error || !found)
    {
        return Meow2::fail(Meow2::ErrorCode::NotFound, std::format("no .m2project in {}", folder.string()));
    }
    return *found;
}

/// @brief Prints why packing stopped and returns the refusal exit code.
int refuse(const Meow2::Error& error)
{
    std::fprintf(stderr, "Meow2Packer: %s\n", error.message.c_str());
    return 1;
}

/// @brief What the installer says, from the project file.
Meow2::Result<Meow2::Packaging::InstallerDetails> installerDetails(const Meow2::FileSystem::FileSystem& files,
                                                                   const Meow2::Packaging::GamePackageDesc& package)
{
    const Meow2::Result<std::string> text =
        files.readText(std::format("{}/{}", package.projectFolder, package.projectFile));
    if (!text)
    {
        return Meow2::Unexpected<Meow2::Error>{text.error()};
    }
    const Meow2::Result<Meow2::Packaging::ProjectFile> project = Meow2::Packaging::parseProjectFile(*text);
    if (!project)
    {
        return Meow2::Unexpected<Meow2::Error>{project.error()};
    }
    if (!project->gameId.isValid())
    {
        // Not written here: a build step that changes the project would give every fresh checkout another game.
        Meow2::UuidGenerator ids;
        return Meow2::fail(Meow2::ErrorCode::InvalidArgument,
                           std::format("an installer needs the game's ID, the same for all its versions: export one "
                                       "from the editor once, or add this line to {}: gameId = \"{}\"",
                                       package.projectFile, ids.next(Meow2::IdKind::Game)));
    }
    Meow2::Packaging::InstallerDetails details{.publisher = project->publisher, .id = project->gameId};
    if (!project->gameVersion.empty())
    {
        details.version = project->gameVersion;
    }
    return details;
}

/// @brief Exports the project as a game folder, waiting until it's done.
int exportGame(Meow2::FileSystem::FileSystem& files, Meow2::Packaging::GamePackageDesc package, const Options& options,
               const std::string& projectName, Meow2::Log::Logger& log)
{
    Meow2::Result<Meow2::Packaging::PlayerChoice> player =
        Meow2::Packaging::findPlayer(Meow2::executablePath().parent_path(), Meow2::getVersionString());
    if (!player)
    {
        return refuse(player.error());
    }
    std::optional<Meow2::Packaging::InstallerDetails> installer;
    if (options.installer)
    {
        Meow2::Result<Meow2::Packaging::InstallerDetails> details = installerDetails(files, package);
        if (!details)
        {
            return refuse(details.error());
        }
        installer = std::move(*details);
    }
    Meow2::Result<std::unique_ptr<Meow2::Packaging::GameExport>> started =
        Meow2::Packaging::GameExport::start(files,
                                            {.package = std::move(package),
                                             .projectRoot = options.project,
                                             .name = options.name.empty() ? projectName : options.name,
                                             .folder = options.exportFolder,
                                             .player = std::move(*player),
                                             .threadCount = 0,
                                             .installer = std::move(installer)},
                                            log);
    if (!started)
    {
        return refuse(started.error());
    }
    const Meow2::Result<Meow2::Packaging::GameExportReport>& report = (*started)->wait();
    if (!report)
    {
        return refuse(report.error());
    }
    std::printf("Exported %s: %llu bytes\n", report->executable.string().c_str(),
                static_cast<unsigned long long>(report->size));
    if (!report->installer.empty())
    {
        std::printf("Installer %s\n", report->installer.string().c_str());
    }
    if (!report->warning.empty())
    {
        std::printf("Note: %s\n", report->warning.c_str());
    }
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    if (!Meow2::checkCpuFeatures("Meow2Packer"))
    {
        return 1;
    }
    const std::optional<Options> options = parseArguments(argc, argv);
    if (!options)
    {
        std::fputs("usage: Meow2Packer <project folder> [--output <file> | --export <folder> [--name <game>] "
                   "[--installer]] [--level <1..22>]\n", stderr);
        return 2;
    }

    // Composition root (techstack.md §18). The log goes to the console only: this is a build step.
    Meow2::Log::LogSystem logSystem{{.appName = "Packer", .directory = {}, .console = true}};
    Meow2::Log::Logger log = logSystem.createLogger("Engine");
    // The scripts' API table (described to the C# compiler) is built once and freed after main returns: built before
    // the leak check takes its baseline, so it isn't reported.
    static_cast<void>(Meow2::Scripting::scriptApi());
    const Meow2::Memory::ScopedLeakCheck leakCheck{Meow2::Memory::globalTracker(), log};
    Meow2::Jobs::JobSystem jobs{{}, log};
    Meow2::FileSystem::FileSystem files{log};

    const Meow2::Result<fs::path> projectFile = findProjectFile(options->project);
    if (!projectFile)
    {
        return refuse(projectFile.error());
    }
    if (const Meow2::Result<void> mounted =
            files.mountDirectory("project", options->project, Meow2::FileSystem::MountAccess::ReadOnly);
        !mounted)
    {
        return refuse(mounted.error());
    }
    const fs::path cooked = Meow2::executablePath().parent_path() / "cooked";
    const bool haveCooked = files.mountDirectory("cooked", cooked, Meow2::FileSystem::MountAccess::ReadOnly).has_value();
    if (!haveCooked)
    {
        MEOW2_LOG_WARN(log, "No cooked shaders in {}: the game will have none", cooked.string());
    }
    // The .NET host compiles C# scripts; started only if the project has them (packGame asks it).
    Meow2::Scripting::DotNetLibrary dotnet{log, Meow2::Scripting::DotNetLibrary::defaultFolder()};

    // Compiles the project's compute shaders, if it has any, into the folder the editor keeps them in.
    std::optional<Meow2::Shader::ShaderCompiler> compiler;
    std::unique_ptr<Meow2::Assets::ShaderCooker> cooker;
#if MEOW2_SHADER_TOOLS
    if (hasComputeShaders(options->project / "Assets"))
    {
        const fs::path cache = options->project / ".meow2";
        std::error_code error;
        fs::create_directories(cache, error);
        if (const Meow2::Result<void> mounted = files.mountDirectory(Meow2::Assets::c_projectCacheMount, cache,
                                                                     Meow2::FileSystem::MountAccess::ReadWrite);
            !mounted)
        {
            return refuse(mounted.error());
        }
        Meow2::Result<Meow2::Shader::ShaderCompiler> made = Meow2::Shader::ShaderCompiler::create(files);
        if (!made)
        {
            return refuse(made.error());
        }
        compiler.emplace(std::move(*made));
        cooker = std::make_unique<Meow2::Assets::ShaderCooker>(files, *compiler, jobs, log);
    }
#endif

    Meow2::Packaging::GamePackageDesc desc{.projectFolder = "project",
                                           .projectFile = projectFile->filename().string(),
                                           .cookedFolder = haveCooked ? "cooked" : "",
                                           .output = {},
                                           .compressionLevel = options->level,
                                           .dotnet = &dotnet,
                                           .gameName = {},
                                           .shaders = cooker.get()};
    if (!options->exportFolder.empty())
    {
        return exportGame(files, std::move(desc), *options, projectFile->stem().string(), log);
    }
    fs::path output = options->output;
    if (output.empty())
    {
        std::string name = projectFile->stem().string();
        output = options->project / "Builds" / (name + ".m2pak");
    }
    desc.output = output;
    const Meow2::Result<Meow2::Packaging::GamePackageReport> report =
        Meow2::Packaging::packGame(files, desc, &jobs, log);
    if (!report)
    {
        return refuse(report.error());
    }
    std::printf("Packed %s: %zu files (%zu C# scripts compiled), %llu bytes\n", output.string().c_str(), report->files,
                report->compiledScripts, static_cast<unsigned long long>(report->packageSize));
    return 0;
}
