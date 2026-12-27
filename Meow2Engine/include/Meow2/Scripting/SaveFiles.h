#pragma once

/// @file
/// @brief SaveFiles: a game's saved games, named records of values in the player's folder (scripts' `save.*`).

#include <Meow2/Core/Result.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Scripting
{
/// @brief The layout a `.m2save` is written in; files of a higher one are refused (ErrorCode::Unsupported).
inline constexpr std::int64_t c_saveFormat = 1;

/// @brief A saved game. Plain data.
struct SaveFile
{
    std::int64_t version = 1; ///< The game's own version of what's in it, for games that change what they save.
    ScriptRecord values;      ///< The values, sorted by name.
};

/// @brief A saved game as the text of a `.m2save` file (TOML).
/// @param save The values: flags, numbers, texts, lists and records, in records at most 32 deep.
/// @return The text; ErrorCode::InvalidArgument for a value that can't be saved (an entity, a text that isn't UTF-8),
///         naming its field.
[[nodiscard]] Result<std::string> writeSaveText(const SaveFile& save);

/// @brief Reads what writeSaveText() wrote.
/// @param text The file's text.
/// @return The saved game; ErrorCode::ParseError when it's damaged, ErrorCode::Unsupported when a newer engine wrote
///         it. Fields that held nothing aren't there, and records come back sorted by name.
[[nodiscard]] Result<SaveFile> parseSaveText(std::string_view text);

/// @brief Reads and writes the saved games in one folder: `<name>.m2save`, one file each.
///
/// - **Written whole:** a save replaces the old one only once it's completely written (FileSystem::writeFile()), so a
///   crash or a full disk leaves the old one.
/// - **The folder** is made by the first write(), so a game that saves nothing leaves nothing behind.
/// - **Names** follow Text::checkFileName(), so a script can't reach any other folder. On Windows "Slot1" and "slot1"
///   are the same save.
/// @par Thread safety
/// Not thread-safe: one thread at a time (the main thread, where scripts run).
/// @par Lifetime
/// The FileSystem must outlive it. It mounts the folder as c_mount, so a FileSystem has at most one at a time.
class SaveFiles
{
public:
    /// @brief The mount the folder gets once it exists.
    static constexpr std::string_view c_mount = "saves";

    /// @brief Saved games in a folder; nothing is read or made yet.
    /// @param files  The file system to reach it through.
    /// @param folder The native folder; it needn't exist.
    SaveFiles(FileSystem::FileSystem& files, std::filesystem::path folder);

    /// @brief Unmounts the folder.
    ~SaveFiles();

    SaveFiles(const SaveFiles&) = delete;            ///< Not copyable: owns a mount.
    SaveFiles& operator=(const SaveFiles&) = delete; ///< Not copyable.

    /// @brief Writes a saved game, replacing the one of that name.
    /// @param name The save's name.
    /// @param save What to save.
    /// @return Nothing, or why not: a bad name or value (ErrorCode::InvalidArgument), or the folder can't be written.
    [[nodiscard]] Result<void> write(std::string_view name, const SaveFile& save);

    /// @brief Reads a saved game.
    /// @param name The save's name.
    /// @return It, or nothing when there's none; an error for a bad name or as parseSaveText().
    [[nodiscard]] Result<std::optional<SaveFile>> read(std::string_view name);

    /// @brief Whether there's a saved game of a name (it may still be damaged).
    /// @param name The save's name.
    /// @return True if its file is there; an error for a bad name.
    [[nodiscard]] Result<bool> exists(std::string_view name);

    /// @brief Deletes a saved game for good.
    /// @param name The save's name.
    /// @return Whether there was one; an error for a bad name or when it can't be deleted.
    [[nodiscard]] Result<bool> remove(std::string_view name);

    /// @brief The names of the saved games.
    /// @return Sorted; empty without any.
    [[nodiscard]] Result<std::vector<std::string>> list();

    /// @brief Where they are.
    /// @return The native folder.
    [[nodiscard]] const std::filesystem::path& folder() const
    {
        return m_folder;
    }

private:
    /// @brief Mounts the folder if it exists.
    /// @return Whether it does.
    Result<bool> mount();

    /// @brief A save's virtual path, its name checked.
    static Result<std::string> pathOf(std::string_view name);

    FileSystem::FileSystem& m_files;
    std::filesystem::path m_folder;
    bool m_mounted = false; ///< Whether c_mount is ours.
};
} // namespace Meow2::Scripting
