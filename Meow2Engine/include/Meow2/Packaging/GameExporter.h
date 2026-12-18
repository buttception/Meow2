#pragma once

/// @file
/// @brief Exporting a project as a game folder that runs on its own: the player renamed to the game, its package, and
///        everything they need to start.
///
/// @code
/// Meow2::Result<std::unique_ptr<Meow2::Packaging::GameExport>> started =
///     Meow2::Packaging::GameExport::start(files, desc, log);
/// // each frame: (*started)->progress(); when finished(): (*started)->wait()
/// @endcode
/// @see docs/wiki/Packaging.md, techstack.md §15

#include "Meow2/Core/Log/Logger.h"
#include "Meow2/Core/Result.h"
#include "Meow2/Packaging/GamePackager.h"
#include "Meow2/Packaging/Installer.h"
#include "Meow2/Packaging/PlayerBuild.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Meow2::Packaging
{
/// @brief Whether a name can be a game's: it names the folder, the executable and the package.
/// @param name The name (UTF-8).
/// @return Nothing, or InvalidArgument saying what's wrong: empty, too long, a character files can't have
///         (`< > : " / \ | ? *`), a dot or space at either end, or a name Windows keeps for devices (`CON`, `NUL`, …).
[[nodiscard]] Result<void> checkGameName(std::string_view name);

/// @brief What to export. Plain data.
struct GameExportDesc
{
    /// @brief What to pack, as for packGame(); `output` and `gameName` are set by the export.
    GamePackageDesc package{};
    std::filesystem::path projectRoot{}; ///< The project folder on disk: the game can't go over it or its assets.
    std::string name{};                  ///< The game's name (checkGameName()): its window title and its executable.
    std::filesystem::path folder{};      ///< The game folder to make, e.g. `Builds/Cat Game`; its parents are made.
    PlayerChoice player{};               ///< The player to ship (findPlayer()).
    std::uint32_t threadCount = 0;       ///< Threads to compress with; 0: half the PC's, so the editor stays smooth.
    /// @brief Set: also build a Windows installer, `<name> <version>.msi` beside the folder (Installer.h).
    std::optional<InstallerDetails> installer{};
};

/// @brief What an export is doing.
enum class GameExportStage : std::uint8_t
{
    Packing,   ///< Compressing the project's files into the package.
    Copying,   ///< Copying the player, its DLLs and .NET.
    Installer, ///< Building the installer.
    Finished,  ///< Done; wait() has the report.
    Failed     ///< Stopped by an error or cancel(); wait() has it.
};

/// @brief How far an export is. Plain data.
struct GameExportProgress
{
    GameExportStage stage = GameExportStage::Packing; ///< What it's doing.
    std::size_t filesDone = 0;                        ///< Project files packed.
    std::size_t files = 0;                            ///< Project files to pack.
};

/// @brief What an export made. Plain data.
struct GameExportReport
{
    std::filesystem::path folder{};     ///< The game folder.
    std::filesystem::path executable{}; ///< The game's executable in it.
    GamePackageReport package{};        ///< What its package holds.
    std::uint64_t size = 0;             ///< Bytes of everything the export wrote.
    std::string dotnetVersion{};        ///< The .NET runtime shipped with it; empty for a Lua game.
    std::string warning{};              ///< PlayerChoice::warning: why it isn't one to give away yet; empty: it is.
    std::filesystem::path installer{};  ///< The `.msi`; empty when none was asked for.
};

/// @brief One export, running on a thread of its own.
///
/// - **What the folder holds:** `<name>.exe` (the player), `<name>.m2pak`, `fonts/` (the UI font), `D3D12/` (the
///   D3D12 runtime), the C++ runtime's DLLs when the player came with them (next to it, or in `redist/`), and for a C#
///   game `dotnet/`: the managed host and the .NET runtime, without the C# compiler (scripts are compiled here).
/// - **All or nothing:** it's built in a staging folder beside the target, which takes the target's place only when
///   everything worked. A folder exported before is replaced, keeping what the game wrote there (settings, logs); any
///   other folder that isn't empty is refused. An installer is built before that, from the staging folder, so it
///   holds the game and nothing a game wrote.
/// @par Thread safety
/// start(), wait() and the destructor belong to one thread (the main thread: start() compiles C#, which is the .NET
/// host's thread). progress(), finished() and cancel() may be called from any thread.
/// @par Lifetime
/// The FileSystem and the Logger must outlive it, and the project's mounts must stay. The project's files must not
/// change while it runs.
class GameExport
{
public:
    /// @brief The export's state, defined in the source file.
    struct Impl;

    /// @brief Checks everything, compiles the C# scripts, then starts writing in the background.
    /// @param files Reads the project and the cooked shaders.
    /// @param desc  What to export.
    /// @param log   Receives what happened.
    /// @return The running export. Refused, with nothing written: what packGame() refuses, a bad name, a target
    ///         folder that isn't an earlier export, or overlaps the project's files or the player's folder, a missing
    ///         player or UI font, a C# game without a .NET runtime to ship; for an installer,
    ///         bad details or no WiX.
    [[nodiscard]] static Result<std::unique_ptr<GameExport>> start(FileSystem::FileSystem& files,
                                                                   const GameExportDesc& desc, Log::Logger& log);

    /// @brief Takes a running export's state; only start() can make one.
    /// @param impl The state.
    explicit GameExport(std::unique_ptr<Impl> impl);

    /// @brief Cancels it if it's still running, and waits for its thread.
    ~GameExport();

    GameExport(const GameExport&) = delete;            ///< Not copyable: owns a thread.
    GameExport& operator=(const GameExport&) = delete; ///< Not copyable: owns a thread.

    /// @brief How far it is.
    /// @return A snapshot.
    [[nodiscard]] GameExportProgress progress() const;

    /// @brief Whether it has ended, one way or the other: wait() then returns at once.
    /// @return True once it finished or failed.
    [[nodiscard]] bool finished() const;

    /// @brief Asks it to stop: it ends soon after with ErrorCode::Cancelled and leaves nothing behind. Too late once
    ///        the new folder is taking the old one's place.
    void cancel();

    /// @brief Waits until it has ended.
    /// @return What it made, or why it stopped (Cancelled after cancel()). Valid as long as this object.
    [[nodiscard]] const Result<GameExportReport>& wait();

private:
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Packaging
