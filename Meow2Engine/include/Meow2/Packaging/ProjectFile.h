/// @file
/// @brief The project file (`<name>.m2project`): what a project is called, its one script language and the scene a
///        game starts in; read by the editor and the packager, and shipped inside the game's package.
/// @see docs/wiki/Packaging.md

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Scripting/ScriptScene.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Meow2::Packaging
{
/// @brief A project file's extension.
inline constexpr std::string_view c_projectExtension = ".m2project";

/// @brief The project file format this engine writes, and the newest it reads.
inline constexpr std::int64_t c_projectFileVersion = 1;

/// @brief A project's settings. Plain data.
struct ProjectFile
{
    std::string name{}; ///< What the project is called (also the game's name).
    /// @brief The language every script of the project is written in, chosen once and never changed (owner decision
    ///        2026-12-13). Unset in projects made before the choice existed: the editor asks once when they're opened.
    std::optional<Scripting::ScriptLanguage> scriptLanguage = std::nullopt;
    std::string startScene{}; ///< The scene the game starts in, relative to the project folder; empty until chosen.

    friend bool operator==(const ProjectFile&, const ProjectFile&) = default; ///< Field by field.
};

/// @brief Reads a project file.
/// @param text The file's text (TOML).
/// @return The settings; ParseError when it isn't TOML or a Meow2 project file, comes from a newer engine
///         (`version`), names an unknown script language, or has a start scene that isn't a relative path.
[[nodiscard]] Result<ProjectFile> parseProjectFile(std::string_view text);

/// @brief Writes a project file, with a comment saying what it is and keys in a fixed order (so it diffs well).
/// @param project The settings.
/// @return The file's text; parseProjectFile() reads it back as `project`.
[[nodiscard]] std::string writeProjectFile(const ProjectFile& project);
} // namespace Meow2::Packaging
