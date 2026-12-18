#pragma once

/// @file
/// @brief The Windows installer (`.msi`) of an exported game, built with the WiX Toolset.
///
/// GameExport makes one when GameExportDesc::installer is set; these are its pieces. WiX isn't part of the engine:
/// whoever exports an installer has it on their PC (`dotnet tool install --global wix`) and has accepted its licence.
/// @see docs/wiki/Packaging.md, techstack.md §15

#include "Meow2/Core/Id/Uuid.h"
#include "Meow2/Core/Result.h"

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>

namespace Meow2::Packaging
{
/// @brief The version a game has until it's given one.
inline constexpr std::string_view c_defaultGameVersion = "1.0.0";

/// @brief What an installer says about the game. Plain data.
struct InstallerDetails
{
    std::string version{c_defaultGameVersion}; ///< The game's version (checkGameVersion()).
    std::string publisher{};                   ///< Who made it, as Windows lists it; empty: the game's name.
    /// @brief Which game it is, the same for every version of it: how Windows knows that a newer installer replaces the
    ///        installed game (an MSI's *upgrade code*), and that another game of the same name isn't it.
    GameId id{};
};

/// @brief Whether a version can be a game's: three numbers, as Windows Installer compares them.
/// @param version The version, e.g. `1.2.0`.
/// @return Nothing, or InvalidArgument: not `major.minor.patch`, or past 255, 255 and 65535.
[[nodiscard]] Result<void> checkGameVersion(std::string_view version);

/// @brief Whether a publisher can be written into an installer.
/// @param publisher The name (UTF-8); empty is fine.
/// @return Nothing, or InvalidArgument: over 100 bytes, or control characters.
[[nodiscard]] Result<void> checkPublisher(std::string_view publisher);

/// @brief Looks for WiX: `wix` in the folders of `PATH`, then where .NET keeps a user's tools.
/// @return The program; NotFound, saying how to install it, or Unsupported off Windows.
[[nodiscard]] Result<std::filesystem::path> findInstallerTool();

/// @brief The WiX source of a game's installer.
///
/// It installs for the current user into `%LocalAppData%\Programs\<game>`, which needs no administrator and lets the
/// game write its settings and logs beside itself, with shortcuts in the Start menu and on the desktop. Installing
/// again replaces the installed version; an older one is refused.
/// @param name       The game's name, as for checkGameName(): its executable in `gameFolder` has it too.
/// @param gameFolder The exported game; everything in it is installed.
/// @param details    The version, publisher and ID.
/// @return The source (UTF-8 XML).
[[nodiscard]] std::string installerSource(std::string_view name, const std::filesystem::path& gameFolder,
                                          const InstallerDetails& details);

/// @brief What buildInstaller() works with. Plain data.
struct InstallerBuildDesc
{
    std::filesystem::path tool{};       ///< WiX (findInstallerTool()).
    std::string name{};                 ///< The game's name.
    std::filesystem::path gameFolder{}; ///< The exported game.
    InstallerDetails details{};         ///< The version, publisher and ID.
    std::filesystem::path workFolder{}; ///< For the source and WiX's temporary files; made here, removed by the caller.
    std::filesystem::path output{};     ///< The `.msi` to write.
};

/// @brief Builds an installer. Takes seconds to minutes; not for the main thread.
/// @param desc      What to build.
/// @param cancelled Set to true (from any thread) to stop it.
/// @return Nothing; Cancelled, Unsupported when the game is over the 2 GB an installer can hold, or IoError with what
///         WiX said (e.g. that its licence hasn't been accepted).
[[nodiscard]] Result<void> buildInstaller(const InstallerBuildDesc& desc, const std::atomic<bool>& cancelled);
} // namespace Meow2::Packaging
