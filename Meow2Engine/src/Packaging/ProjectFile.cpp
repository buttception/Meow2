/// @file
/// @brief The project file (ProjectFile.h).

#include "Meow2/Packaging/ProjectFile.h"

#include "Meow2/Packaging/Installer.h"
#include "Meow2/Platform/FileSystem/Package.h"

#include <toml++/toml.h>

#include <format>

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
                        .startScene = std::string{table["startScene"].value_or(std::string_view{})},
                        .gameVersion = std::string{table["gameVersion"].value_or(std::string_view{})},
                        .publisher = std::string{table["publisher"].value_or(std::string_view{})}};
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
        return fail(ErrorCode::ParseError,
                    std::format("the start scene '{}' isn't a path inside the project (relative, "
                                "'/' between folders, no '..')",
                                project.startScene));
    }
    if (!project.gameVersion.empty())
    {
        if (const Result<void> checked = checkGameVersion(project.gameVersion); !checked)
        {
            return fail(ErrorCode::ParseError, checked.error().message);
        }
    }
    if (const Result<void> checked = checkPublisher(project.publisher); !checked)
    {
        return fail(ErrorCode::ParseError, checked.error().message);
    }
    if (const std::optional<std::string_view> id = table["gameId"].value<std::string_view>())
    {
        const Result<Uuid> uuid = Uuid::parse(*id);
        const Result<GameId> gameId = uuid ? GameId::fromUuid(*uuid) : Unexpected<Error>{uuid.error()};
        if (!gameId)
        {
            return fail(ErrorCode::ParseError, std::format("the project's gameId: {}", gameId.error().message));
        }
        project.gameId = *gameId;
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
    if (!project.gameVersion.empty())
    {
        text += std::format("gameVersion = {}\n", tomlQuoted(project.gameVersion));
    }
    if (!project.publisher.empty())
    {
        text += std::format("publisher = {}\n", tomlQuoted(project.publisher));
    }
    if (project.gameId.isValid())
    {
        text += "# Tells Windows that a newer installer updates this game; don't change it once the game is out.\n";
        text += std::format("gameId = \"{}\"\n", project.gameId.uuid());
    }
    return text;
}
} // namespace Meow2::Packaging
