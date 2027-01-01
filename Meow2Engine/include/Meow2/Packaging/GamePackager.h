/// @file
/// @brief Packing a project into one game package (`.m2pak`): the cooker of M13 (owner decisions 2026-12-13).
///
/// @code
/// Meow2::Packaging::GamePackageDesc desc{.projectFolder = "myproject", .projectFile = "MyGame.m2project",
///                                       .cookedFolder = "cooked", .output = buildFolder / "MyGame.m2pak"};
/// Meow2::Result<Meow2::Packaging::GamePackageReport> report = Meow2::Packaging::packGame(files, desc, &jobs, log);
/// @endcode
/// @see docs/wiki/Packaging.md, techstack.md §15

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Platform/FileSystem/PackageWriter.h"
#include "Meow2/Scripting/ScriptScene.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Meow2::FileSystem
{
class FileSystem;
} // namespace Meow2::FileSystem

namespace Meow2::Scripting
{
class DotNetLibrary;
} // namespace Meow2::Scripting

namespace Meow2::Assets
{
class ShaderCooker;
} // namespace Meow2::Assets

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Log
{
class Logger;
} // namespace Meow2::Log

namespace Meow2::Packaging
{
/// @brief Where a game package keeps its manifest.
inline constexpr std::string_view c_packageManifestPath = "package.toml";
/// @brief The package folder holding the project's files (its project file, `Assets/` and `Scenes/`).
inline constexpr std::string_view c_packageProjectFolder = "project";
/// @brief The package folder holding the engine's cooked shaders.
inline constexpr std::string_view c_packageCookedFolder = "cooked";
/// @brief The package folder holding C# scripts compiled when the game was packed: `<script AssetId>.dll` per script
///        and c_packageApiAssembly.
inline constexpr std::string_view c_packageScriptsFolder = "cooked/scripts";
/// @brief The generated C# API's assembly in c_packageScriptsFolder (the API the scripts were compiled against).
inline constexpr std::string_view c_packageApiAssembly = "Meow2.Api.dll";
/// @brief The mount a game's project folder is mounted at when it runs (openGame()); C# scripts are compiled with
///        their paths under it, so errors and stack traces name the files as the game knows them.
inline constexpr std::string_view c_gameMount = "game";
/// @brief The mount a game's cooked folder (shaders, compiled scripts) is mounted at when it runs.
inline constexpr std::string_view c_gameCookedMount = "cooked";
/// @brief The manifest format this engine writes, and the newest it reads.
inline constexpr std::int64_t c_packageManifestVersion = 1;

/// @brief A game package's manifest (`package.toml`): what the game is and where to start, read first by the player.
///        Plain data.
struct PackageManifest
{
    std::string name{};                                                        ///< The game's name.
    std::string engineVersion{};                                               ///< The engine that packed it.
    Scripting::ScriptLanguage scriptLanguage = Scripting::ScriptLanguage::Lua; ///< Its scripts' language.
    std::string startScene{};  ///< The first scene, relative to the package's project folder.
    std::string projectFile{}; ///< The project file's name inside the project folder.

    friend bool operator==(const PackageManifest&, const PackageManifest&) = default; ///< Field by field.
};

/// @brief Reads a package manifest.
/// @param text The manifest's text (TOML).
/// @return The manifest; ParseError when it isn't one, is from a newer engine, or misses a key.
[[nodiscard]] Result<PackageManifest> parsePackageManifest(std::string_view text);

/// @brief Writes a package manifest.
/// @param manifest The manifest.
/// @return Its text; parsePackageManifest() reads it back as `manifest`.
[[nodiscard]] std::string writePackageManifest(const PackageManifest& manifest);

/// @brief What to pack. Plain data.
struct GamePackageDesc
{
    std::string projectFolder{};    ///< The project folder, as a virtual path (its mount, or a folder under one).
    std::string projectFile{};      ///< The project file's name in it (`<name>.m2project`).
    std::string cookedFolder{};     ///< The engine's cooked shaders, as a virtual folder; empty: none.
    std::filesystem::path output{}; ///< The package to write; its folder is made if missing. Replaced when it exists.
    int compressionLevel = FileSystem::c_defaultPackageCompressionLevel; ///< zstd's level, 1 to 22.
    /// @brief Compiles a C# project's scripts (started if needed); null: a C# project can't be packed. Lua projects
    ///        don't use it.
    Scripting::DotNetLibrary* dotnet = nullptr;
    std::string gameName{}; ///< The game's name in the manifest (its window title); empty: the project's.
    /// @brief Compiles the project's compute shaders (`.m2compute`), into Assets::c_projectCacheMount, which must be
    ///        mounted and writable. Null: a project with any can't be packed; others don't use it.
    Assets::ShaderCooker* shaders = nullptr;
};

/// @brief What a package holds. Plain data.
struct GamePackageReport
{
    std::size_t files = 0;           ///< Files packed (the manifest included).
    std::size_t compressedFiles = 0; ///< Of them, stored compressed.
    std::uint64_t size = 0;          ///< Their bytes.
    std::uint64_t storedSize = 0;    ///< Their bytes in the package.
    std::uint64_t packageSize = 0;   ///< The package file's size.
    std::size_t compiledScripts = 0; ///< C# scripts compiled into assemblies (their sources left out).
    std::size_t compiledShaders = 0; ///< Compute shaders compiled (their HLSL left out).
};

/// @brief Packs a project into one game package.
///
/// - **What goes in:** `package.toml` (PackageManifest); under `project/` the project file and everything in the
///   project's `Assets/` and `Scenes/` folders (not `Previews/`, `Builds/` or anything else beside them, not files
///   whose names start with `.` or end in `.tmp`); under `cooked/` the cooked shaders.
/// - **C# scripts** are compiled here (`desc.dotnet`), each to its own assembly with its line numbers embedded, under
///   c_packageScriptsFolder with the generated API's assembly; their `.cs` sources stay out of the package (their
///   `.meta` files go in, so the game knows them). A game then runs them without compiling, and without Roslyn.
/// - **Compute shaders** (`.m2compute`) are compiled here too (`desc.shaders`) and stored beside the engine's cooked
///   shaders; the project's `.hlsl` and `.hlsli` files stay out of the package.
/// - **Compression:** every file is compressed with zstd at `compressionLevel`, on the job system in parallel, except
///   formats that are compressed already (PNG, JPEG, OGG, MP3, FLAC), which are stored; a file that doesn't shrink is
///   stored too.
/// - **Refused** (nothing written): a project file that can't be read, no script language, no start scene or one not
///   in the project's `Assets/` or `Scenes/`, scripts in the other language (all of them listed), C# scripts that
///   don't compile (every error, as `path:line: error CSxxxx: message`), a C# project with no `desc.dotnet`, compute
///   shaders that don't compile (every error, with file and line), or some with no `desc.shaders`.
/// @param files Reads the project and the cooked shaders.
/// @param desc  What to pack.
/// @param jobs  Compresses files in parallel; null compresses on the calling thread.
/// @param log   Receives what was packed.
/// @return What the package holds; the reason it was refused; a read, compression or write error.
/// @par Thread safety
/// Call from one thread; it waits for its own jobs. The files must not change while they're packed.
[[nodiscard]] Result<GamePackageReport> packGame(FileSystem::FileSystem& files, const GamePackageDesc& desc,
                                                 Jobs::JobSystem* jobs, Log::Logger& log);
} // namespace Meow2::Packaging
