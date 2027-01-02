#pragma once

/// @file
/// @brief Opening a game package (`.m2pak`) to run it: what Meow2Player does with the package packGame() wrote.
///
/// @code
/// Meow2::Result<Meow2::Packaging::OpenedGame> game = Meow2::Packaging::openGame(files, "Cat.m2pak", log);
/// world.openScene(game->startScene, ...);   // "game/Scenes/Main.m2scene"
/// @endcode
/// @see docs/wiki/Packaging.md, techstack.md §15

#include "Meow2/Core/Log/Logger.h"
#include "Meow2/Core/Result.h"
#include "Meow2/Packaging/GamePackager.h"
#include "Meow2/Physics/CollisionLayers.h"
#include "Meow2/Platform/Input/InputActions.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Meow2::FileSystem
{
class FileSystem;
class Package;
} // namespace Meow2::FileSystem

namespace Meow2::Packaging
{
/// @brief A game package opened and mounted for running (openGame()). Plain data.
struct OpenedGame
{
    PackageManifest manifest{};                           ///< What the game is.
    std::shared_ptr<const FileSystem::Package> package{}; ///< The package, held by its mounts too.
    std::string startScene{};                             ///< The start scene's virtual path (under c_gameMount).
    /// @brief Where its compiled C# scripts are, as a virtual folder (GameSessionDeps::compiledScripts); empty for a
    ///        Lua game.
    std::string compiledScripts{};
    /// @brief The C# API's assembly the scripts were compiled against (DotNetLibrary's `packedApi`); empty for a Lua
    ///        game.
    std::vector<std::byte> apiImage{};
    /// @brief The game's named input actions, from its project file (GameSessionDeps::actions).
    std::vector<Input::InputAction> actions{};
    /// @brief The game's collision layers, from its project file (GameSessionDeps::collisionLayers).
    std::vector<Physics::CollisionLayerDesc> collisionLayers{};
    /// @brief The scene shown while others load, relative to the project, from its project file; empty for none
    ///        (GameRunDeps::loadingScene).
    std::string loadingScene{};
};

/// @brief Opens a game package and mounts it: its project folder at c_gameMount (read-only), its cooked folder at
///        c_gameCookedMount when it has one.
///
/// Checked before anything is mounted: the package itself (Package::open() checks every offset, size and path), its
/// manifest (format and version), that the project file and the start scene are in it, that this build runs its
/// script language, and for C# that the compiled scripts' API assembly is there. A game packed by another engine
/// version is logged; its C# scripts are refused when the .NET host starts if the API changed.
/// @param files   Where it's mounted. c_gameMount and c_gameCookedMount must be free.
/// @param path    The package file.
/// @param log     Receives what was opened.
/// @return The opened game; NotFound for a missing file or a part missing from it; ParseError for a damaged package
///         or manifest; Unsupported for a script language this build doesn't run.
/// @par Thread safety
/// As FileSystem::mountPackage(): any thread, but the mounts are visible to every user of @p files.
[[nodiscard]] Result<OpenedGame> openGame(FileSystem::FileSystem& files, const std::filesystem::path& path,
                                          Log::Logger& log);

/// @brief The one game package in a folder (the Player looks next to itself).
/// @param folder The folder.
/// @return The package's path; NotFound with none, InvalidArgument with several (which one is the game?).
[[nodiscard]] Result<std::filesystem::path> findGamePackage(const std::filesystem::path& folder);
} // namespace Meow2::Packaging
