#pragma once

/// @file
/// @brief Which Meow2Player to export a game with: reading what a player executable is, and finding the best one.

#include "Meow2/Core/Result.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace Meow2::Packaging
{
/// @brief The player's file name in a build folder and in the release zip (`Meow2Player.exe` on Windows).
/// @return The file name.
[[nodiscard]] std::filesystem::path playerFileName();

/// @brief A text compiled into Meow2Player that says which build it is, found again by readPlayerBuild().
///
/// Meow2Player prints it at start, so the linker keeps it in the executable.
/// @return `[meow2-player|<configuration>|<engine version with its commit>]`; a string literal.
[[nodiscard]] const char* playerBuildMarker();

/// @brief A player executable and what it was built as. Plain data.
struct PlayerBuild
{
    std::filesystem::path executable{}; ///< The executable.
    std::string configuration{};        ///< `Debug`, `RelWithDebInfo` or `Release`.
    std::string version{};              ///< The engine's version with its commit, as getVersionString().
};

/// @brief Reads what a player executable was built as, from its marker, without running it.
/// @param executable The file.
/// @return Its build, NotFound when the file is missing, or ParseError when it has no marker (not a Meow2Player, or
///         one older than this engine).
[[nodiscard]] Result<PlayerBuild> readPlayerBuild(const std::filesystem::path& executable);

/// @brief A player to export with. Plain data.
struct PlayerChoice
{
    PlayerBuild build{};   ///< The player.
    std::string warning{}; ///< Why it isn't a good one to give away (a Debug build, another version); empty: it is.
};

/// @brief Picks the player to export a game with.
///
/// Looks next to the running app and, in a source tree, in the other configurations' build folders beside it
/// (`build/<preset>/bin/`, or `bin/<Configuration>/`). Of the players built from the same engine version the most
/// optimised wins: Release, RelWithDebInfo, Debug. Without one, the player next to the app is taken, with a warning.
/// @param appFolder The running app's folder.
/// @param version   The engine version the game is packed with, as getVersionString().
/// @return The player, or NotFound when there's none at all.
/// @par Thread safety
/// Any thread: it only reads files.
[[nodiscard]] Result<PlayerChoice> findPlayer(const std::filesystem::path& appFolder, std::string_view version);
} // namespace Meow2::Packaging
