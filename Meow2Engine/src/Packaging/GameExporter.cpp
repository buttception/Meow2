/// @file
/// @brief Exporting a project as a game folder that runs on its own (GameExporter.h).

#include "Meow2/Packaging/GameExporter.h"

#include "Meow2/Core/Jobs/JobSystem.h"
#include "Meow2/Core/Platform.h"
#include "Meow2/Platform/FileSystem/FileSystem.h"
#include "Meow2/Scripting/DotNetRuntimeFiles.h"
#include "Packaging/PackagePlan.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <format>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace Meow2::Packaging
{
namespace
{
namespace fs = std::filesystem;

#if MEOW2_PLATFORM_WINDOWS
constexpr std::string_view c_executableExtension = ".exe";
#else
constexpr std::string_view c_executableExtension = "";
#endif

/// @brief A UTF-8 name as a path (a plain std::string would be read in Windows' ANSI code page).
fs::path pathOf(std::string_view utf8)
{
    return fs::path{std::u8string{reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()}};
}

/// @brief A path as UTF-8, for messages.
std::string textOf(const fs::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string{reinterpret_cast<const char*>(text.data()), text.size()};
}

/// @brief A name in lower case (ASCII), to compare file names as Windows does.
std::string lowered(std::string text)
{
    std::ranges::transform(text, text.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return text;
}

/// @brief A file to copy into the game folder. Plain data.
struct CopyItem
{
    fs::path from; ///< On disk.
    fs::path to;   ///< Relative to the game folder.
};

/// @brief Adds every file under a folder, keeping its subfolders.
/// @param keep Says which files to take; null: all.
void addFolder(std::vector<CopyItem>& items, const fs::path& from, const fs::path& to,
               bool (*keep)(const fs::path& file) = nullptr)
{
    std::error_code error;
    for (auto entry = fs::recursive_directory_iterator{from, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error))
    {
        std::error_code ignored;
        if (entry->is_regular_file(ignored) && (keep == nullptr || keep(entry->path())))
        {
            items.push_back({.from = entry->path(), .to = to / entry->path().lexically_relative(from)});
        }
    }
}

/// @brief Whether a DLL belongs to the Visual C++ runtime: its names are fixed, so nothing else next to the player
///        (the editor's Qt DLLs, the shader compiler) is taken along.
bool isCppRuntime(const fs::path& file)
{
    const std::string name = lowered(textOf(file.filename()));
    return name.ends_with(".dll") &&
           (name.starts_with("vcruntime") || name.starts_with("msvcp") || name.starts_with("concrt") ||
            name.starts_with("vccorlib") || name.starts_with("ucrtbase") || name.starts_with("api-ms-win-"));
}

/// @brief What goes into the game folder besides the package.
Result<std::vector<CopyItem>> planCopies(const GameExportDesc& desc, const fs::path& executable, bool csharp,
                                         std::string& dotnetVersion)
{
    const fs::path& player = desc.player.build.executable;
    const fs::path playerFolder = player.parent_path();
    std::error_code error;
    if (player.empty() || !fs::is_regular_file(player, error))
    {
        return fail(ErrorCode::NotFound, std::format("there's no player to export with ({})", textOf(player)));
    }
    std::vector<CopyItem> items{{.from = player, .to = executable}};
    addFolder(items, playerFolder / "fonts", "fonts");
    if (items.size() == 1)
    {
        return fail(ErrorCode::NotFound, std::format("no fonts/ next to the player in {}", textOf(playerFolder)));
    }
    // The D3D12 runtime. Its debug layer (d3d12SDKLayers.dll) is for development, so it stays behind.
    addFolder(items, playerFolder / "D3D12", "D3D12",
              [](const fs::path& file) { return lowered(textOf(file.filename())) != "d3d12sdklayers.dll"; });
    // AMD FSR with its licence; a player built without it has no such folder.
    addFolder(items, playerFolder / "FSR", "FSR");
    // The C++ runtime: in redist/ in a build folder (cmake/Meow2Packaging.cmake), next to the player in a release zip.
    for (const fs::path& folder : {playerFolder / "redist", playerFolder})
    {
        const std::size_t before = items.size();
        for (auto entry = fs::directory_iterator{folder, error}; !error && entry != fs::directory_iterator{};
             entry.increment(error))
        {
            if (isCppRuntime(entry->path()))
            {
                items.push_back({.from = entry->path(), .to = entry->path().filename()});
            }
        }
        if (items.size() > before)
        {
            break; // one complete set, never a mix of two versions
        }
    }
    if (!csharp)
    {
        return items;
    }
    const fs::path host = playerFolder / "dotnet";
    for (const char* file : {"Meow2.Scripting.dll", "Meow2.Scripting.runtimeconfig.json"})
    {
        if (!fs::is_regular_file(host / file, error))
        {
            return fail(ErrorCode::NotFound, std::format("no {} in {}: this player can't run C#", file, textOf(host)));
        }
        items.push_back({.from = host / file, .to = fs::path{"dotnet"} / file});
        // Not its deps.json: that lists the C# compiler, which isn't shipped, and .NET refuses to start a host with
        // listed files missing. Without one it looks for assemblies beside the host, which is all a game needs.
    }
    const Result<Scripting::DotNetRuntimeFiles> runtime = Scripting::findDotNetRuntime(host);
    if (!runtime)
    {
        return fail(runtime.error().code,
                    std::format("a C# game ships .NET beside it, copied from this PC: {}", runtime.error().message));
    }
    dotnetVersion = runtime->version;
    items.push_back(
        {.from = runtime->hostFxr, .to = fs::path{"dotnet"} / runtime->hostFxr.lexically_relative(runtime->root)});
    addFolder(items, runtime->framework, fs::path{"dotnet"} / runtime->framework.lexically_relative(runtime->root),
              // A tool that writes crash dumps of .NET itself; the player writes its own.
              [](const fs::path& file) { return !lowered(textOf(file.filename())).starts_with("createdump"); });
    for (const char* licence : {"LICENSE.txt", "ThirdPartyNotices.txt"})
    {
        if (fs::is_regular_file(runtime->root / licence, error))
        {
            items.push_back({.from = runtime->root / licence, .to = fs::path{"dotnet"} / licence});
        }
    }
    return items;
}

/// @brief Whether `inner` is `outer` or inside it. Both canonical.
bool isInside(const fs::path& inner, const fs::path& outer)
{
    return std::ranges::mismatch(outer, inner).in1 == outer.end();
}

/// @brief A path with links resolved as far as it exists, without a trailing slash.
fs::path canonicalPath(const fs::path& path)
{
    std::error_code error;
    fs::path canonical = fs::weakly_canonical(fs::absolute(path, error), error);
    if (error)
    {
        canonical = path.lexically_normal();
    }
    return canonical.has_filename() ? canonical : canonical.parent_path();
}

/// @brief The names (without extension) of the games in a folder: a package and an executable of the same name.
std::vector<fs::path> exportedGames(const fs::path& folder)
{
    std::vector<fs::path> games;
    std::error_code error;
    for (auto entry = fs::directory_iterator{folder, error}; !error && entry != fs::directory_iterator{};
         entry.increment(error))
    {
        if (entry->path().extension() == ".m2pak")
        {
            std::error_code ignored;
            fs::path executable = entry->path();
            executable.replace_extension(c_executableExtension);
            if (fs::is_regular_file(executable, ignored))
            {
                games.push_back(entry->path().stem());
            }
        }
    }
    return games;
}

/// @brief Refuses a target folder that would overwrite something of the user's.
Result<void> checkTarget(const GameExportDesc& desc, const fs::path& folder)
{
    std::error_code error;
    if (folder.empty() || folder == folder.root_path())
    {
        return fail(ErrorCode::InvalidArgument, "no folder to export to");
    }
    const fs::path project = canonicalPath(desc.projectRoot);
    const fs::path player = canonicalPath(desc.player.build.executable).parent_path();
    if (isInside(project, folder) || isInside(player, folder) || isInside(folder, project / "Assets") ||
        isInside(folder, project / "Scenes"))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("can't export to {}: it holds the project, its assets or the player", textOf(folder)));
    }
    if (!fs::exists(folder, error))
    {
        return {};
    }
    if (!fs::is_directory(folder, error))
    {
        return fail(ErrorCode::AlreadyExists, std::format("{} is a file", textOf(folder)));
    }
    if (!fs::is_empty(folder, error) && exportedGames(folder).empty())
    {
        return fail(
            ErrorCode::AlreadyExists,
            std::format("{} has other files in it: choose an empty folder, or a game exported before", textOf(folder)));
    }
    return {};
}

/// @brief Moves what a game wrote into its folder (settings, logs, saves) from the old export into the new one.
///        What an export wrote itself is left behind.
void keepGameFiles(const fs::path& old, const fs::path& fresh, std::error_code& error)
{
    const std::vector<fs::path> games = exportedGames(old);
    const auto writtenByExport = [&games](const fs::path& name)
    {
        return name == "fonts" || name == "D3D12" || name == "FSR" || name == "dotnet" || isCppRuntime(name) ||
               std::ranges::any_of(games,
                                   [&name](const fs::path& game)
                                   {
                                       fs::path package = game;
                                       package += ".m2pak";
                                       fs::path executable = game;
                                       executable += c_executableExtension;
                                       return name == package || name == executable;
                                   });
    };
    std::vector<fs::path> kept; // listed first: moving entries while iterating a folder may skip some
    for (auto entry = fs::directory_iterator{old, error}; !error && entry != fs::directory_iterator{};
         entry.increment(error))
    {
        const fs::path name = entry->path().filename();
        std::error_code ignored;
        if (!writtenByExport(name) && !fs::exists(fresh / name, ignored))
        {
            kept.push_back(name);
        }
    }
    for (const fs::path& name : kept)
    {
        if (!error)
        {
            fs::rename(old / name, fresh / name, error);
        }
    }
}

/// @brief Puts the finished staging folder in the target's place. On an error the old export is put back.
Result<void> replaceTarget(const fs::path& staging, const fs::path& target, Log::Logger& log)
{
    std::error_code error;
    const bool replacing = fs::exists(target, error);
    fs::path old;
    if (replacing)
    {
        // A free name: an earlier one may hold files that couldn't be moved over.
        int number = 0;
        do
        {
            old = staging;
            old += std::format(".old{}", number++);
        } while (fs::exists(old, error));
        // Renaming a folder fails while anything in it is open, so a running game is noticed before it's touched.
        fs::rename(target, old, error);
        if (error)
        {
            return fail(ErrorCode::AccessDenied, std::format("can't replace {}: {}. Is the game still running?",
                                                             textOf(target), error.message()));
        }
    }
    fs::rename(staging, target, error);
    if (error)
    {
        const std::string why = error.message();
        if (replacing)
        {
            fs::rename(old, target, error);
        }
        return fail(ErrorCode::IoError, std::format("can't write {}: {}", textOf(target), why));
    }
    if (replacing)
    {
        keepGameFiles(old, target, error);
        if (error)
        {
            // Never delete what the game wrote because it couldn't be moved.
            MEOW2_LOG_WARN(log, "Not everything from the last export could be kept; it's still in {}: {}", textOf(old),
                           error.message());
            return {};
        }
        fs::remove_all(old, error);
        if (error)
        {
            MEOW2_LOG_WARN(log, "Can't remove {}: {}", textOf(old), error.message());
        }
    }
    return {};
}
} // namespace

Result<void> checkGameName(std::string_view name)
{
    constexpr std::size_t c_longest = 100; // leaves room in Windows' 260-character paths
    if (name.empty() || name.size() > c_longest)
    {
        return fail(ErrorCode::InvalidArgument, "a game's name has 1 to 100 characters");
    }
    static constexpr std::string_view c_forbidden = "<>:\"/\\|?*";
    if (std::ranges::any_of(
            name, [](char c)
            { return static_cast<unsigned char>(c) < 0x20 || c_forbidden.find(c) != std::string_view::npos; }))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' can't name a file: leave out < > : \" / \\ | ? *", name));
    }
    if (name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ')
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("'{}' can't name a file: no dot or space at the start or end", name));
    }
    const std::string stem = lowered(std::string{name.substr(0, name.find('.'))});
    const bool numbered = stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
                          std::isdigit(static_cast<unsigned char>(stem.back())) != 0;
    if (numbered || stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
    {
        return fail(ErrorCode::InvalidArgument, std::format("Windows keeps the name '{}' for a device", name));
    }
    return {};
}

/// @brief An export's state: what the main thread prepared, what both threads watch, and the result.
struct GameExport::Impl
{
    Impl(FileSystem::FileSystem& fileSystem, Log::Logger& logger)
        : files(fileSystem)
        , log(logger)
    {
    }

    FileSystem::FileSystem& files;
    Log::Logger& log;
    // Set before the thread starts, and only read after that.
    GameExportDesc desc;
    PackagePlan plan;
    std::vector<CopyItem> copies;
    fs::path folder;          ///< The target, canonical.
    fs::path staging;         ///< Beside it: `.<name>.exporting`.
    fs::path executable;      ///< The game's executable, relative to the folder.
    fs::path installerTool;   ///< WiX; empty without an installer.
    fs::path installerWork;   ///< WiX's temporary files, and the installer until it's moved out: `.<name>.installer`.
    fs::path installerOutput; ///< The finished `.msi`.
    std::string dotnetVersion;

    PackageProgress progress;
    std::atomic<GameExportStage> stage{GameExportStage::Packing};
    /// @brief Written by the thread before it sets the last stage; read after joining it.
    Result<GameExportReport> result{Unexpected<Error>{Error{ErrorCode::Unknown, "still running"}}};
    std::thread thread;

    /// @brief The thread: writes the staging folder, then swaps it in; cleans up after a failure.
    void run()
    {
        Result<GameExportReport> made = write();
        std::error_code ignored;
        if (!installerWork.empty())
        {
            fs::remove_all(installerWork, ignored);
        }
        if (!made)
        {
            fs::remove_all(staging, ignored);
            MEOW2_LOG_WARN(log, "Export of {} stopped: {}", desc.name, made.error());
        }
        const GameExportStage last = made ? GameExportStage::Finished : GameExportStage::Failed;
        result = std::move(made);
        stage = last;
    }

    /// @brief Packs, copies and swaps.
    Result<GameExportReport> write()
    {
        GameExportReport report{.folder = folder,
                                .executable = folder / executable,
                                .package = {},
                                .size = 0,
                                .dotnetVersion = dotnetVersion,
                                .warning = desc.player.warning,
                                .installer = {}};
        {
            // Its own job system: the app's belongs to the main thread, which keeps drawing frames with it.
            const std::uint32_t half = std::max(std::thread::hardware_concurrency() / 2, 1U);
            Jobs::JobSystem jobs{{.threadCount = desc.threadCount != 0 ? desc.threadCount : half}, log};
            const Result<GamePackageReport> packed = writeGamePackage(files, plan, &jobs, log, progress);
            if (!packed)
            {
                return Unexpected<Error>{packed.error()};
            }
            report.package = *packed;
            report.size = packed->packageSize;
        }
        stage = GameExportStage::Copying;
        for (const CopyItem& item : copies)
        {
            if (progress.cancelled)
            {
                return fail(ErrorCode::Cancelled, "cancelled");
            }
            const fs::path to = staging / item.to;
            std::error_code error;
            fs::create_directories(to.parent_path(), error);
            if (!error)
            {
                fs::copy_file(item.from, to, fs::copy_options::overwrite_existing, error);
            }
            if (error)
            {
                return fail(ErrorCode::IoError,
                            std::format("can't copy {} to {}: {}", textOf(item.from), textOf(to), error.message()));
            }
            // Installed files can be read-only; the next export must be able to replace them.
            fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, error);
            report.size += fs::file_size(to, error);
        }
        const fs::path installer = installerWork / "game.msi";
        if (desc.installer)
        {
            stage = GameExportStage::Installer;
            if (Result<void> built = buildInstaller({.tool = installerTool,
                                                     .name = desc.name,
                                                     .gameFolder = staging,
                                                     .details = *desc.installer,
                                                     .workFolder = installerWork,
                                                     .output = installer},
                                                    progress.cancelled);
                !built)
            {
                return Unexpected<Error>{built.error()};
            }
        }
        if (progress.cancelled)
        {
            return fail(ErrorCode::Cancelled, "cancelled");
        }
        if (Result<void> placed = replaceTarget(staging, folder, log); !placed)
        {
            return Unexpected<Error>{placed.error()};
        }
        if (desc.installer)
        {
            std::error_code error;
            fs::rename(installer, installerOutput, error); // replaces an earlier one
            if (error)
            {
                return fail(ErrorCode::IoError,
                            std::format("the game is in {}, but its installer can't be written to {}: {}. Is it open?",
                                        textOf(folder), textOf(installerOutput), error.message()));
            }
            report.installer = installerOutput;
            MEOW2_LOG_INFO(log, "Installer: {}", textOf(installerOutput));
        }
        MEOW2_LOG_INFO(log, "Exported {} to {}: {} bytes, {} player{}", desc.name, textOf(folder), report.size,
                       desc.player.build.configuration,
                       dotnetVersion.empty() ? std::string{} : std::format(", .NET {}", dotnetVersion));
        return report;
    }
};

Result<std::unique_ptr<GameExport>> GameExport::start(FileSystem::FileSystem& files, const GameExportDesc& desc,
                                                      Log::Logger& log)
{
    if (Result<void> named = checkGameName(desc.name); !named)
    {
        return Unexpected<Error>{named.error()};
    }
    const fs::path folder = desc.folder.empty() ? fs::path{} : canonicalPath(desc.folder);
    if (Result<void> target = checkTarget(desc, folder); !target)
    {
        return Unexpected<Error>{target.error()};
    }
    auto impl = std::make_unique<Impl>(files, log);
    if (desc.installer)
    {
        if (Result<void> checked = checkGameVersion(desc.installer->version); !checked)
        {
            return Unexpected<Error>{checked.error()};
        }
        if (Result<void> checked = checkPublisher(desc.installer->publisher); !checked)
        {
            return Unexpected<Error>{checked.error()};
        }
        if (!desc.installer->id.isValid())
        {
            return fail(ErrorCode::InvalidArgument, "an installer needs the project's gameId");
        }
        Result<fs::path> tool = findInstallerTool();
        if (!tool)
        {
            return Unexpected<Error>{tool.error()};
        }
        impl->installerTool = std::move(*tool);
        impl->installerOutput =
            folder.parent_path() / pathOf(std::format("{} {}.msi", desc.name, desc.installer->version));
        impl->installerWork = folder.parent_path() / ".";
        impl->installerWork += folder.filename();
        impl->installerWork += ".installer";
    }
    impl->desc = desc;
    impl->folder = folder;
    impl->staging = folder.parent_path() / ".";
    impl->staging += folder.filename();
    impl->staging += ".exporting";
    impl->executable = pathOf(desc.name + std::string{c_executableExtension});
    impl->desc.package.gameName = desc.name;
    impl->desc.package.output = impl->staging / pathOf(desc.name + ".m2pak");

    Result<PackagePlan> plan = planGamePackage(files, impl->desc.package);
    if (!plan)
    {
        return Unexpected<Error>{plan.error()};
    }
    impl->plan = std::move(*plan);
    const bool csharp = impl->plan.project.scriptLanguage == Scripting::ScriptLanguage::CSharp;
    Result<std::vector<CopyItem>> copies = planCopies(impl->desc, impl->executable, csharp, impl->dotnetVersion);
    if (!copies)
    {
        return Unexpected<Error>{copies.error()};
    }
    impl->copies = std::move(*copies);

    // Left by an export that was killed. Only ever made here, so it can go.
    std::error_code error;
    fs::remove_all(impl->staging, error);
    if (!impl->installerWork.empty())
    {
        fs::remove_all(impl->installerWork, error);
    }
    fs::create_directories(impl->staging, error);
    if (error)
    {
        return fail(ErrorCode::IoError,
                    std::format("can't write to {}: {}", textOf(folder.parent_path()), error.message()));
    }
    Impl* running = impl.get();
    impl->thread = std::thread{[running]
                               {
                                   running->run();
                               }};
    return std::make_unique<GameExport>(std::move(impl));
}

GameExport::GameExport(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

GameExport::~GameExport()
{
    cancel();
    if (m_impl->thread.joinable())
    {
        m_impl->thread.join();
    }
}

GameExportProgress GameExport::progress() const
{
    return {.stage = m_impl->stage, .filesDone = m_impl->progress.filesDone, .files = m_impl->plan.sources.size()};
}

bool GameExport::finished() const
{
    const GameExportStage stage = m_impl->stage;
    return stage == GameExportStage::Finished || stage == GameExportStage::Failed;
}

void GameExport::cancel()
{
    m_impl->progress.cancelled = true;
}

const Result<GameExportReport>& GameExport::wait()
{
    if (m_impl->thread.joinable())
    {
        m_impl->thread.join();
    }
    return m_impl->result;
}
} // namespace Meow2::Packaging
