/// @file
/// @brief The project file (ProjectFile.h).

#include "Meow2/Packaging/ProjectFile.h"

#include "Meow2/Platform/FileSystem/Package.h"

#include <format>

#include <toml++/toml.h>

namespace Meow2::Packaging
{
namespace
{
/// @brief A TOML basic string: quotes, backslashes and control characters escaped; other UTF-8 kept as it is.
std::string tomlQuoted(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        switch (c)
        {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
                {
                    out += std::format("\\u{:04X}", static_cast<unsigned char>(c));
                }
                else
                {
                    out += c;
                }
        }
    }
    return out + '"';
}
} // namespace

Result<ProjectFile> parseProjectFile(std::string_view text)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("not a project file: {}", parsed.error().description()));
    }
    const toml::table& table = parsed.table();
    if (table["format"].value<std::string_view>() != "meow2-project")
    {
        return fail(ErrorCode::ParseError, "not a Meow2 project file (format isn't \"meow2-project\")");
    }
    const std::int64_t version = table["version"].value_or(std::int64_t{0});
    if (version < 1)
    {
        return fail(ErrorCode::ParseError, "the project file has no version");
    }
    if (version > c_projectFileVersion)
    {
        return fail(ErrorCode::ParseError,
                    std::format("the project file is version {}, from a newer engine (this one reads {})", version,
                                c_projectFileVersion));
    }
    ProjectFile project{.name = std::string{table["name"].value_or(std::string_view{})},
                        .startScene = std::string{table["startScene"].value_or(std::string_view{})}};
    if (const std::optional<std::string_view> language = table["scriptLanguage"].value<std::string_view>())
    {
        project.scriptLanguage = Scripting::scriptLanguageFromId(*language);
        if (!project.scriptLanguage)
        {
            return fail(ErrorCode::ParseError,
                        std::format("the project's script language '{}' isn't one of lua, csharp", *language));
        }
    }
    // The start scene is found in the project folder or the game's package, so it's a relative path with '/'.
    if (!project.startScene.empty() && !FileSystem::isValidPackagePath(project.startScene))
    {
        return fail(ErrorCode::ParseError, std::format("the start scene '{}' isn't a path inside the project (relative, "
                                                       "'/' between folders, no '..')",
                                                       project.startScene));
    }
    return project;
}

std::string writeProjectFile(const ProjectFile& project)
{
    std::string text = "# Meow2 project: Assets/ holds what's imported, Scenes/ the scenes.\n";
    text += std::format("format = \"meow2-project\"\nversion = {}\nname = {}\n", c_projectFileVersion,
                        tomlQuoted(project.name));
    if (project.scriptLanguage)
    {
        text += "# Every script of the project is in this language; it can't be changed.\n";
        text += std::format("scriptLanguage = {}\n", tomlQuoted(Scripting::scriptLanguageId(*project.scriptLanguage)));
    }
    if (!project.startScene.empty())
    {
        text += std::format("startScene = {}\n", tomlQuoted(project.startScene));
    }
    return text;
}
} // namespace Meow2::Packaging
