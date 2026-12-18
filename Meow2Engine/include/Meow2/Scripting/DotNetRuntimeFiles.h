#pragma once

/// @file
/// @brief Finding a .NET runtime on disk: the one beside a game first, else the one installed on the PC.
///
/// DotNetLibrary starts what findDotNetRuntime() finds, and the game exporter copies it beside a C# game
/// (Packaging/GameExporter.h), so both always agree on which runtime that is.

#include "Meow2/Core/Result.h"

#include <filesystem>
#include <string>

namespace Meow2::Scripting
{
/// @brief The .NET major version C# scripts run on (the managed host's target framework).
inline constexpr int c_dotNetMajorVersion = 10;

/// @brief A .NET runtime's parts on disk. Plain data.
struct DotNetRuntimeFiles
{
    std::filesystem::path root{};      ///< Its folder, e.g. `C:/Program Files/dotnet`; the other paths are under it.
    std::filesystem::path hostFxr{};   ///< The library that starts it: `host/fxr/<version>/hostfxr.dll`.
    std::filesystem::path framework{}; ///< Its base library: `shared/Microsoft.NETCore.App/<version>/`.
    std::string version{};             ///< The framework's version, e.g. `10.0.15`.
};

/// @brief The runtime in one folder laid out like a .NET install: its newest hostfxr and its newest framework of
///        c_dotNetMajorVersion.
/// @param root The folder.
/// @return Its parts, or ErrorCode::NotFound when either is missing.
/// @par Thread safety
/// Any thread: it only reads folders.
[[nodiscard]] Result<DotNetRuntimeFiles> dotNetRuntimeIn(const std::filesystem::path& root);

/// @brief The runtime C# scripts start with.
///
/// Looked for in @p hostFolder first (an exported game carries its own there, so it never depends on what the PC has),
/// then `DOTNET_ROOT`, the `dotnet` on the PATH, and the default install folders. A folder without the right major
/// version is passed over.
/// @param hostFolder The managed host's folder (DotNetLibrary::defaultFolder()); empty: only installed ones.
/// @return Its parts, or ErrorCode::NotFound saying what to install.
/// @par Thread safety
/// Any thread: it only reads folders and environment variables.
[[nodiscard]] Result<DotNetRuntimeFiles> findDotNetRuntime(const std::filesystem::path& hostFolder);
} // namespace Meow2::Scripting
