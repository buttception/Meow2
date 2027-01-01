#pragma once

/// @file
/// @brief Packing in two halves (private to Packaging): a plan made on the main thread (the project checked, C#
///        compiled), then the package written from it on any thread. packGame() runs both; GameExport runs the second
///        on its own thread.

#include "Meow2/Packaging/GamePackager.h"
#include "Meow2/Packaging/ProjectFile.h"

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace Meow2::Packaging
{
/// @brief A file to pack: where it's read from and where it goes in the package. Plain data.
struct SourceFile
{
    std::string virtualPath{}; ///< Read from here.
    std::string packagePath{}; ///< Stored under this path.
};

/// @brief A file made while packing (a compiled script), stored as it is given. Plain data.
struct MadeFile
{
    std::string packagePath{};      ///< Stored under this path.
    std::vector<std::byte> bytes{}; ///< Its contents.
};

/// @brief Everything a package will hold, checked, before any of it is written. Plain data.
struct PackagePlan
{
    GamePackageDesc desc{};            ///< What was asked for.
    ProjectFile project{};             ///< What the project file says.
    std::string projectText{};         ///< The project file, packed as it is.
    std::vector<SourceFile> sources{}; ///< Files read while writing.
    std::vector<MadeFile> made{};      ///< Compiled scripts (the API's assembly first), then compute shaders.
    std::size_t shaders = 0;           ///< How many of `made`, at its end, are compute shaders.
};

/// @brief Counters shared with whoever watches the writing. Not copyable: both sides point at it.
/// @par Thread safety
/// Thread-safe: atomics.
struct PackageProgress
{
    std::atomic<std::size_t> filesDone{0}; ///< Files compressed (or copied) so far.
    std::atomic<bool> cancelled{false};    ///< Set to stop at the next file.
};

/// @brief Checks the project and compiles its C# scripts; writes nothing. GamePackager.h's packGame() says what's
///        refused. The main thread (the .NET host's).
/// @param files Reads the project.
/// @param desc  What to pack.
/// @return The plan, or why the project can't be packed.
[[nodiscard]] Result<PackagePlan> planGamePackage(FileSystem::FileSystem& files, const GamePackageDesc& desc);

/// @brief Writes a planned package. Any thread, the one `jobs` belongs to.
/// @param files    Reads the project and the cooked shaders.
/// @param plan     What to write.
/// @param jobs     Compresses files in parallel; null compresses on the calling thread.
/// @param log      Receives what was packed.
/// @param progress Counts the files and can cancel: then nothing is left behind and the error says so.
/// @return What the package holds, or a read, compression or write error.
[[nodiscard]] Result<GamePackageReport> writeGamePackage(FileSystem::FileSystem& files, const PackagePlan& plan,
                                                         Jobs::JobSystem* jobs, Log::Logger& log,
                                                         PackageProgress& progress);
} // namespace Meow2::Packaging
