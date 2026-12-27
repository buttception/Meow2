#pragma once

/// @file
/// @brief Facts about the running process and the system it runs on (its executable's location, the fonts and
///        saved games folders, environment variables).
/// @par Thread safety
/// Thread-safe: the functions only read process state.

#include <filesystem>
#include <optional>
#include <string_view>

namespace Meow2
{
/// @brief Full path of the running executable, e.g. `F:/Meow2/build/vs2022/bin/Debug/Meow2Renderer.exe`.
///
/// Windows uses `GetModuleFileNameW`; Linux and Android read the `/proc/self/exe` link.
/// @return The absolute path, or an empty path if it can't be determined.
[[nodiscard]] std::filesystem::path executablePath();

/// @brief The folder the operating system keeps its fonts in, for apps that use a system font (Consolas).
///
/// Windows asks for the Windows folder (`GetWindowsDirectoryW`) and adds `Fonts`; Linux returns `/usr/share/fonts`,
/// whose fonts sit in subfolders.
/// @return The folder, or an empty path if it can't be determined.
[[nodiscard]] std::filesystem::path systemFontDirectory();

/// @brief The folder the player's saved games go in; each game makes its own folder there.
///
/// Windows' "Saved Games" (`SHGetKnownFolderPath`), wherever the player moved it; Linux `$XDG_DATA_HOME`, or
/// `~/.local/share`.
/// @return The folder, which may not exist yet; an empty path if it can't be determined.
[[nodiscard]] std::filesystem::path savedGamesDirectory();

/// @brief An environment variable, in the platform's own characters (wide on Windows), so paths in it keep every
///        character.
///
/// Windows uses `GetEnvironmentVariableW`; Linux and Android `getenv` (fine while nothing sets variables at the same
/// time, which the engine never does).
/// @param name The variable's name (ASCII), e.g. `PATH`.
/// @return Its value, or nothing when it isn't set.
[[nodiscard]] std::optional<std::filesystem::path::string_type> environmentVariable(std::string_view name);
} // namespace Meow2
