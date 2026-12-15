#pragma once

/// @file
/// @brief DotNetLibrary: owns the .NET runtime the process hosts for C# scripts.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

namespace Meow2::Scripting
{
class DotNetRuntime;

/// @brief Whether this build runs C# scripts at all (`MEOW2_SCRIPTING_DOTNET`).
/// @return False: DotNetLibrary::start() then fails with ErrorCode::Unsupported.
[[nodiscard]] bool dotNetAvailable() noexcept;

/// @brief Starts the .NET runtime in this process for C# scripts, and keeps the host that compiles them.
///
/// .NET is hosted through `hostfxr` (found by findDotNetRuntime(): a runtime inside @p folder, as in an exported
/// game, else the PC's), with the managed host `Meow2.Scripting.dll` from @p folder: it generates the C# bindings of
/// scriptApi() and compiles scripts with Roslyn. A runtime can only be loaded once per process and never unloaded, so
/// this class is the one owner of that state (techstack.md §18, "third-party libraries with process-global state"),
/// created by the composition root and passed to ScriptScene and describeScript().
///
/// - **Packed games** (M13): a game packed with packGame() carries its scripts compiled, and the API's bindings as an
///   assembly; given that assembly (`packedApi`), the host loads it instead of generating and compiling it, and
///   ScriptScene loads the scripts' assemblies (ScriptSource::image): nothing is compiled and Roslyn is never loaded.
///   compile() and apiImage() are what the packer uses to make them.
/// - **Lazy:** nothing is loaded until start() (the first C# script), so apps and scenes without C# pay nothing.
/// - **Memory:** the runtime's garbage-collected heap is its own; it isn't counted under a MemTag.
/// - Several may exist one after another (tests): each starts its own host in the one runtime.
/// @par Thread safety
/// Not thread-safe: the main thread.
/// @par Lifetime
/// Must outlive every ScriptScene using it. The Logger must outlive it.
class DotNetLibrary
{
public:
    /// @brief Remembers where the managed host is; loads nothing yet.
    /// @param log    Receives what happens when it starts.
    /// @param folder    The folder with `Meow2.Scripting.dll` and its `runtimeconfig.json` (defaultFolder()).
    /// @param packedApi The API's bindings compiled when a game was packed (apiImage() of the packer's library);
    ///                  empty: generated and compiled at start(). An assembly from another engine version (another
    ///                  API) makes start() fail.
    DotNetLibrary(Log::Logger& log, std::filesystem::path folder, std::vector<std::byte> packedApi = {});

    /// @brief Frees the host (the runtime itself stays loaded until the process ends).
    ~DotNetLibrary();

    DotNetLibrary(const DotNetLibrary&) = delete;            ///< Not copyable: owns the host.
    DotNetLibrary& operator=(const DotNetLibrary&) = delete; ///< Not copyable.

    /// @brief Starts the runtime and the host, the first time; later calls give the same result.
    /// @return Nothing, or why C# scripts can't run (Unsupported in a build without .NET; NotFound without a .NET
    ///         runtime or the managed host; the host's own error).
    Result<void> start();

    /// @brief Compiles a script to an assembly without running it, for a packed game; starts the host if needed.
    /// @param script The script asset (its assembly is named after it).
    /// @param path   The path the game will know it by (kept in the assembly, so errors say `path:line`).
    /// @param text   Its source.
    /// @return The assembly (with its debug information embedded), or the compile errors as `path:line: error
    ///         CSxxxx: message` lines; why the host can't start.
    [[nodiscard]] Result<std::vector<std::byte>> compile(AssetId script, std::string_view path, std::string_view text);

    /// @brief The API's bindings as an assembly, for a packed game (`packedApi`); starts the host if needed.
    /// @return The assembly, or why the host can't start.
    [[nodiscard]] Result<std::vector<std::byte>> apiImage();

    /// @brief Whether Roslyn (the C# compiler) is loaded in this process: never, for a packed game's scripts.
    /// @return False before start() too.
    [[nodiscard]] bool compilerLoaded() const;

    /// @brief The .NET folder the runtime was started from: the game's own `dotnet/`, or the PC's install.
    /// @return The folder; empty until start() succeeded.
    [[nodiscard]] const std::filesystem::path& runtimeFolder() const;

    /// @brief Where the managed host is next to the running executable: `<exe folder>/dotnet`.
    /// @return The folder.
    [[nodiscard]] static std::filesystem::path defaultFolder();

private:
    friend class DotNetRuntime;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Scripting
