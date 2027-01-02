/// @file
/// @brief Packing a project into a game package (GamePackager.h).

#include "Meow2/Packaging/GamePackager.h"

#include "Meow2/Assets/Shader/ComputeProgram.h"
#include "Meow2/Assets/Shader/ShaderAsset.h"
#include "Meow2/Assets/Shader/ShaderCooker.h"
#include "Meow2/Core/Jobs/JobSystem.h"
#include "Meow2/Core/Log/Logger.h"
#include "Meow2/Core/Version.h"
#include "Meow2/Packaging/ProjectFile.h"
#include "Meow2/Platform/FileSystem/FileSystem.h"
#include "Meow2/Scripting/DotNetLibrary.h"
#include "Packaging/PackagePlan.h"

#include <toml++/toml.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace Meow2::Packaging
{
namespace
{
/// @brief Files read and compressed together before they're written: big enough to keep every job thread busy, small
///        enough that a large project isn't held in memory at once.
constexpr std::uint64_t c_batchBytes = 64ULL << 20;
constexpr std::size_t c_batchFiles = 256; ///< See c_batchBytes.

/// @brief Formats compressed already: zstd would spend time to save nothing, so they're stored as they are.
constexpr std::array<std::string_view, 6> c_storedExtensions{".png", ".jpg", ".jpeg", ".ogg", ".mp3", ".flac"};

/// @brief A path's extension in lower case, with its dot; empty without one.
std::string lowerExtension(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
    {
        return {};
    }
    std::string extension{path.substr(dot)};
    std::ranges::transform(extension, extension.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return extension;
}

/// @brief `folder/name`, or `name` when the folder is empty.
std::string joined(std::string_view folder, std::string_view name)
{
    return folder.empty() ? std::string{name} : std::format("{}/{}", folder, name);
}

/// @brief Adds every file under a virtual folder (at any depth), skipping hidden and temporary files.
Result<void> collect(const FileSystem::FileSystem& files, const std::string& folder, const std::string& packageFolder,
                     std::vector<SourceFile>& out)
{
    Result<std::vector<FileSystem::DirectoryEntry>> entries = files.list(folder);
    if (!entries)
    {
        return Unexpected<Error>{entries.error()};
    }
    for (const FileSystem::DirectoryEntry& entry : *entries)
    {
        // Editors and tools leave these behind (".DS_Store", atomic writes' ".tmp"); they're never assets.
        if (entry.name.starts_with('.') || entry.name.ends_with(".tmp"))
        {
            continue;
        }
        const std::string path = joined(folder, entry.name);
        const std::string packagePath = joined(packageFolder, entry.name);
        if (entry.isDirectory)
        {
            if (Result<void> nested = collect(files, path, packagePath, out); !nested)
            {
                return nested;
            }
        }
        else
        {
            out.push_back({.virtualPath = path, .packagePath = packagePath});
        }
    }
    return {};
}

/// @brief The asset ID in a `.meta` file's text.
Result<AssetId> metaId(std::string_view text, std::string_view metaPath)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", metaPath, parsed.error().description()));
    }
    Result<Uuid> uuid = Uuid::parse(parsed.table()["id"].value_or(std::string_view{}));
    if (!uuid)
    {
        return fail(ErrorCode::ParseError, std::format("{}: no valid id", metaPath));
    }
    return AssetId::fromUuid(*uuid);
}

/// @brief Compiles a C# project's scripts for the package and takes their sources out of `sources`.
/// @return The assemblies to store (the API's first), or every compile error.
Result<std::vector<MadeFile>> compileCSharp(FileSystem::FileSystem& files, std::vector<SourceFile>& sources,
                                            Scripting::DotNetLibrary& dotnet)
{
    std::vector<MadeFile> made;
    Result<std::vector<std::byte>> api = dotnet.apiImage();
    if (!api)
    {
        return fail(api.error().code, std::format("C# scripts can't be compiled: {}", api.error().message));
    }
    made.push_back({joined(c_packageScriptsFolder, c_packageApiAssembly), std::move(*api)});
    std::string errors;
    const std::string projectPrefix = std::format("{}/", c_packageProjectFolder);
    for (const SourceFile& source : sources)
    {
        if (lowerExtension(source.packagePath) != ".cs")
        {
            continue;
        }
        Result<std::string> metaText = files.readText(source.virtualPath + ".meta");
        Result<std::string> text = files.readText(source.virtualPath);
        Result<AssetId> id = metaText ? metaId(*metaText, source.virtualPath + ".meta")
                                      : Result<AssetId>{fail(ErrorCode::NotFound, std::format("{}: no .meta (open the "
                                                                                              "project in the editor "
                                                                                              "once)",
                                                                                              source.virtualPath))};
        if (!id || !text)
        {
            errors += std::format("{}{}", errors.empty() ? "" : "\n", (!id ? id.error() : text.error()).message);
            continue;
        }
        // Named as the running game knows the file (its project mounted at c_gameMount), for errors and stack traces.
        const std::string gamePath =
            joined(c_gameMount, std::string_view{source.packagePath}.substr(projectPrefix.size()));
        Result<std::vector<std::byte>> image = dotnet.compile(*id, gamePath, *text);
        if (!image)
        {
            errors += std::format("{}{}", errors.empty() ? "" : "\n", image.error().message);
            continue;
        }
        made.push_back({joined(c_packageScriptsFolder, std::format("{}.dll", id->uuid())), std::move(*image)});
    }
    if (!errors.empty())
    {
        return fail(ErrorCode::InvalidArgument, std::format("C# scripts don't compile:\n{}", errors));
    }
    std::erase_if(sources, [](const SourceFile& source) { return lowerExtension(source.packagePath) == ".cs"; });
    return made;
}

/// @brief Whether a file is shader source, or the `.meta` of some: of no use in a game, which has no compiler.
bool isShaderSource(const SourceFile& source)
{
    std::string_view path = source.packagePath;
    if (path.ends_with(".meta"))
    {
        path.remove_suffix(std::string_view{".meta"}.size());
    }
    const std::string extension = lowerExtension(path);
    return path.starts_with(c_packageProjectFolder) && (extension == ".hlsl" || extension == ".hlsli");
}

/// @brief Compiles the project's compute shaders for the package and takes the HLSL out of `sources`.
/// @return The compiled shaders to store, or every compile error.
Result<std::vector<MadeFile>> compileComputeShaders(FileSystem::FileSystem& files, std::vector<SourceFile>& sources,
                                                    [[maybe_unused]] Assets::ShaderCooker* cooker)
{
    std::vector<MadeFile> made;
    std::string errors;
    for (const SourceFile& source : sources)
    {
        if (lowerExtension(source.packagePath) != Assets::c_computeExtension)
        {
            continue;
        }
#if MEOW2_SHADER_TOOLS
        if (cooker != nullptr)
        {
            const std::string metaPath = source.virtualPath + ".meta";
            const Result<std::string> metaText = files.readText(metaPath);
            const Result<AssetId> id =
                metaText ? metaId(*metaText, metaPath)
                         : Result<AssetId>{fail(
                               ErrorCode::NotFound,
                               std::format("{}: no .meta (open the project in the editor once)", source.virtualPath))};
            const Result<Assets::ShaderCookResult> cooked =
                id ? cooker->cook({.id = *id, .sourcePath = source.virtualPath, .metaPath = metaPath}, {})
                   : Result<Assets::ShaderCookResult>{Unexpected<Error>{id.error()}};
            Result<std::vector<std::byte>> bytes =
                cooked ? files.readFile(Assets::projectShaderPath(*id))
                       : Result<std::vector<std::byte>>{Unexpected<Error>{cooked.error()}};
            if (!bytes)
            {
                errors += std::format("{}{}", errors.empty() ? "" : "\n", bytes.error().message);
                continue;
            }
            // Where the game looks for every cooked shader, the engine's included.
            made.push_back(
                {joined(c_packageCookedFolder, std::format("shaders/{}.m2shader", id->uuid())), std::move(*bytes)});
            continue;
        }
#else
        static_cast<void>(files);
#endif
        return fail(ErrorCode::Unsupported, std::format("{}: packing compute shaders needs the shader compiler",
                                                        source.packagePath.substr(c_packageProjectFolder.size() + 1)));
    }
    if (!errors.empty())
    {
        return fail(ErrorCode::InvalidArgument, std::format("compute shaders don't compile:\n{}", errors));
    }
    std::erase_if(sources, isShaderSource);
    return made;
}

/// @brief A TOML basic string (the manifest's values are names and paths: quotes and backslashes escaped).
std::string tomlQuoted(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
        }
        out += c;
    }
    return out + '"';
}
} // namespace

Result<PackageManifest> parsePackageManifest(std::string_view text)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("not a package manifest: {}", parsed.error().description()));
    }
    const toml::table& table = parsed.table();
    if (table["format"].value<std::string_view>() != "meow2-package")
    {
        return fail(ErrorCode::ParseError, "not a Meow2 package manifest (format isn't \"meow2-package\")");
    }
    const std::int64_t version = table["version"].value_or(std::int64_t{0});
    if (version < 1 || version > c_packageManifestVersion)
    {
        return fail(ErrorCode::ParseError,
                    std::format("package manifest version {} isn't supported (this engine reads up to {})", version,
                                c_packageManifestVersion));
    }
    PackageManifest manifest{.name = std::string{table["name"].value_or(std::string_view{})},
                             .engineVersion = std::string{table["engine"].value_or(std::string_view{})},
                             .startScene = std::string{table["startScene"].value_or(std::string_view{})},
                             .projectFile = std::string{table["projectFile"].value_or(std::string_view{})}};
    const std::optional<Scripting::ScriptLanguage> language =
        Scripting::scriptLanguageFromId(table["scriptLanguage"].value_or(std::string_view{}));
    if (!language || manifest.startScene.empty() || manifest.projectFile.empty())
    {
        return fail(ErrorCode::ParseError, "the package manifest misses its script language, start scene or project "
                                           "file");
    }
    manifest.scriptLanguage = *language;
    return manifest;
}

std::string writePackageManifest(const PackageManifest& manifest)
{
    return std::format("# Meow2 game package: what the game is and where it starts.\n"
                       "format = \"meow2-package\"\nversion = {}\nname = {}\nengine = {}\nscriptLanguage = {}\n"
                       "startScene = {}\nprojectFile = {}\n",
                       c_packageManifestVersion, tomlQuoted(manifest.name), tomlQuoted(manifest.engineVersion),
                       tomlQuoted(Scripting::scriptLanguageId(manifest.scriptLanguage)),
                       tomlQuoted(manifest.startScene), tomlQuoted(manifest.projectFile));
}

Result<PackagePlan> planGamePackage(FileSystem::FileSystem& files, const GamePackageDesc& desc)
{
    // The project file first: everything else depends on what it says.
    const std::string projectFilePath = joined(desc.projectFolder, desc.projectFile);
    Result<std::string> projectText = files.readText(projectFilePath);
    if (!projectText)
    {
        return Unexpected<Error>{projectText.error()};
    }
    Result<ProjectFile> project = parseProjectFile(*projectText);
    if (!project)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", projectFilePath, project.error().message));
    }
    if (!project->scriptLanguage)
    {
        return fail(ErrorCode::InvalidArgument, "the project has no script language yet: choose it first");
    }
    if (project->startScene.empty())
    {
        return fail(ErrorCode::InvalidArgument, "the project has no start scene: choose the scene the game starts in");
    }

    // The project's content: Assets/ and Scenes/ (either may be missing in a new project).
    std::vector<SourceFile> sources;
    for (const std::string_view folder : {std::string_view{"Assets"}, std::string_view{"Scenes"}})
    {
        const std::string path = joined(desc.projectFolder, folder);
        if (!files.exists(path))
        {
            continue;
        }
        if (Result<void> collected = collect(files, path, joined(c_packageProjectFolder, folder), sources); !collected)
        {
            return Unexpected<Error>{collected.error()};
        }
    }
    const std::string startScene = joined(c_packageProjectFolder, project->startScene);
    if (std::ranges::find(sources, startScene, &SourceFile::packagePath) == sources.end())
    {
        return fail(ErrorCode::NotFound,
                    std::format("the start scene {} isn't in the project's Assets/ or Scenes/", project->startScene));
    }
    const std::string loadingScene = joined(c_packageProjectFolder, project->loadingScene);
    if (!project->loadingScene.empty() &&
        std::ranges::find(sources, loadingScene, &SourceFile::packagePath) == sources.end())
    {
        return fail(ErrorCode::NotFound, std::format("the loading scene {} isn't in the project's Assets/ or Scenes/",
                                                     project->loadingScene));
    }
    // One language per project: a script in the other couldn't run in the game, so packing stops and names them all.
    std::string otherLanguage;
    for (const SourceFile& source : sources)
    {
        const std::optional<Scripting::ScriptLanguage> language = Scripting::scriptLanguageOf(source.virtualPath);
        if (language && *language != *project->scriptLanguage)
        {
            otherLanguage += std::format("{}{}", otherLanguage.empty() ? "" : ", ",
                                         source.packagePath.substr(c_packageProjectFolder.size() + 1));
        }
    }
    if (!otherLanguage.empty())
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("the project's scripts are {}, but these aren't: {}",
                                Scripting::scriptLanguageName(*project->scriptLanguage), otherLanguage));
    }
    if (!desc.cookedFolder.empty())
    {
        if (Result<void> collected = collect(files, desc.cookedFolder, std::string{c_packageCookedFolder}, sources);
            !collected)
        {
            return fail(collected.error().code, std::format("cooked shaders: {}", collected.error().message));
        }
    }

    // C# is compiled before anything is written, so a script that doesn't compile leaves no package behind.
    std::vector<MadeFile> made;
    if (*project->scriptLanguage == Scripting::ScriptLanguage::CSharp)
    {
        if (desc.dotnet == nullptr)
        {
            return fail(ErrorCode::Unsupported, "packing a C# project needs .NET to compile its scripts");
        }
        Result<std::vector<MadeFile>> compiled = compileCSharp(files, sources, *desc.dotnet);
        if (!compiled)
        {
            return Unexpected<Error>{compiled.error()};
        }
        made = std::move(*compiled);
    }
    Result<std::vector<MadeFile>> shaders = compileComputeShaders(files, sources, desc.shaders);
    if (!shaders)
    {
        return Unexpected<Error>{shaders.error()};
    }
    const std::size_t shaderCount = shaders->size();
    std::ranges::move(*shaders, std::back_inserter(made));

    return PackagePlan{.desc = desc,
                       .project = std::move(*project),
                       .projectText = std::move(*projectText),
                       .sources = std::move(sources),
                       .made = std::move(made),
                       .shaders = shaderCount};
}

Result<GamePackageReport> writeGamePackage(FileSystem::FileSystem& files, const PackagePlan& plan,
                                           Jobs::JobSystem* jobs, Log::Logger& log, PackageProgress& progress)
{
    const GamePackageDesc& desc = plan.desc;
    const std::vector<SourceFile>& sources = plan.sources;
    std::error_code error;
    if (desc.output.has_parent_path())
    {
        std::filesystem::create_directories(desc.output.parent_path(), error);
    }
    Result<FileSystem::PackageWriter> writer = FileSystem::PackageWriter::create(desc.output);
    if (!writer)
    {
        return Unexpected<Error>{writer.error()};
    }
    const std::size_t scripts = plan.made.size() - plan.shaders;
    const PackageManifest manifest{.name = desc.gameName.empty() ? plan.project.name : desc.gameName,
                                   .engineVersion = c_versionString,
                                   .scriptLanguage = *plan.project.scriptLanguage,
                                   .startScene = plan.project.startScene,
                                   .projectFile = desc.projectFile};
    const std::string manifestText = writePackageManifest(manifest);
    if (Result<void> added = writer->add(std::string{c_packageManifestPath}, std::as_bytes(std::span{manifestText}),
                                         FileSystem::PackageCompression::None);
        !added)
    {
        return Unexpected<Error>{added.error()};
    }
    if (Result<void> added =
            writer->add(joined(c_packageProjectFolder, desc.projectFile), std::as_bytes(std::span{plan.projectText}),
                        FileSystem::PackageCompression::None);
        !added)
    {
        return Unexpected<Error>{added.error()};
    }

    for (const MadeFile& file : plan.made)
    {
        if (Result<void> added =
                writer->add(file.packagePath, file.bytes, FileSystem::PackageCompression::Zstd, desc.compressionLevel);
            !added)
        {
            return Unexpected<Error>{added.error()};
        }
    }

    // In batches: read the files, compress them in parallel (zstd's high levels are slow), then write them in order.
    for (std::size_t first = 0; first < sources.size();)
    {
        if (progress.cancelled)
        {
            return fail(ErrorCode::Cancelled, "cancelled");
        }
        std::vector<std::vector<std::byte>> contents;
        std::uint64_t batchBytes = 0;
        std::size_t last = first;
        while (last < sources.size() && contents.size() < c_batchFiles && batchBytes < c_batchBytes)
        {
            Result<std::vector<std::byte>> bytes = files.readFile(sources[last].virtualPath);
            if (!bytes)
            {
                return Unexpected<Error>{bytes.error()};
            }
            batchBytes += bytes->size();
            contents.push_back(std::move(*bytes));
            ++last;
        }
        std::vector<FileSystem::PreparedPackageFile> prepared(contents.size());
        std::vector<std::optional<Error>> failures(contents.size());
        const auto prepare = [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
        {
            for (std::uint32_t i = begin; i < end && !progress.cancelled; ++i)
            {
                const SourceFile& source = sources[first + i];
                const auto compression = std::ranges::find(c_storedExtensions, lowerExtension(source.packagePath)) !=
                                                 c_storedExtensions.end()
                                             ? FileSystem::PackageCompression::None
                                             : FileSystem::PackageCompression::Zstd;
                Result<FileSystem::PreparedPackageFile> file =
                    FileSystem::preparePackageFile(source.packagePath, contents[i], compression, desc.compressionLevel);
                if (file)
                {
                    prepared[i] = std::move(*file);
                }
                else
                {
                    failures[i] = file.error();
                }
                contents[i] = {}; // freed as soon as it's compressed
                ++progress.filesDone;
            }
        };
        const auto count = static_cast<std::uint32_t>(contents.size());
        if (jobs != nullptr)
        {
            jobs->wait(jobs->parallelFor(count, 1, prepare));
        }
        else
        {
            prepare(0, count, 0);
        }
        if (progress.cancelled)
        {
            return fail(ErrorCode::Cancelled, "cancelled"); // some of the batch was never compressed
        }
        for (std::size_t i = 0; i < prepared.size(); ++i)
        {
            if (failures[i])
            {
                return fail(failures[i]->code,
                            std::format("{}: {}", sources[first + i].virtualPath, failures[i]->message));
            }
            if (Result<void> added = writer->add(std::move(prepared[i])); !added)
            {
                return Unexpected<Error>{added.error()};
            }
        }
        first = last;
    }

    Result<FileSystem::PackageSummary> summary = writer->finish();
    if (!summary)
    {
        return Unexpected<Error>{summary.error()};
    }
    const GamePackageReport report{.files = summary->files,
                                   .compressedFiles = summary->compressedFiles,
                                   .size = summary->size,
                                   .storedSize = summary->storedSize,
                                   .packageSize = summary->packageSize,
                                   // Without the API's assembly, which every C# game has.
                                   .compiledScripts = scripts == 0 ? 0 : scripts - 1,
                                   .compiledShaders = plan.shaders};
    MEOW2_LOG_INFO(
        log, "Packed {} ({} files, {} compressed): {} bytes into {} ({:.0f} %)", manifest.name, report.files,
        report.compressedFiles, report.size, report.packageSize,
        report.size == 0 ? 100.0 : 100.0 * static_cast<double>(report.packageSize) / static_cast<double>(report.size));
    return report;
}

Result<GamePackageReport> packGame(FileSystem::FileSystem& files, const GamePackageDesc& desc, Jobs::JobSystem* jobs,
                                   Log::Logger& log)
{
    Result<PackagePlan> plan = planGamePackage(files, desc);
    if (!plan)
    {
        return Unexpected<Error>{plan.error()};
    }
    PackageProgress progress;
    return writeGamePackage(files, *plan, jobs, log, progress);
}
} // namespace Meow2::Packaging
