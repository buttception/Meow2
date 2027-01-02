/// @file
/// @brief The project file (ProjectFile.h).

#include "Meow2/Packaging/ProjectFile.h"

#include "Meow2/Packaging/Installer.h"
#include "Meow2/Platform/FileSystem/Package.h"

#include <toml++/toml.h>

#include <format>
#include <utility>
#include <vector>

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

/// @brief Reads the [[actions]] tables.
Result<std::vector<Input::InputAction>> readActions(const toml::table& table)
{
    std::vector<Input::InputAction> actions;
    const toml::array* const list = table["actions"].as_array();
    if (list == nullptr)
    {
        return actions;
    }
    for (const toml::node& node : *list)
    {
        const toml::table* const entry = node.as_table();
        if (entry == nullptr)
        {
            return fail(ErrorCode::ParseError, "an input action isn't a table");
        }
        Input::InputAction action{.name = std::string{(*entry)["name"].value_or(std::string_view{})},
                                  .deadZone = (*entry)["deadZone"].value_or(Input::c_defaultDeadZone)};
        std::vector<std::string> names;
        if (const toml::array* const controls = (*entry)["controls"].as_array())
        {
            for (const toml::node& control : *controls)
            {
                names.emplace_back(control.value_or(std::string_view{}));
            }
        }
        Result<std::vector<Input::InputControl>> controls = Input::parseControls(names);
        if (!controls)
        {
            return fail(ErrorCode::ParseError,
                        std::format("the input action '{}': {}", action.name, controls.error().message));
        }
        action.controls = std::move(*controls);
        actions.push_back(std::move(action));
    }
    if (const Result<void> checked = Input::checkActions(actions); !checked)
    {
        return fail(ErrorCode::ParseError, std::format("the project's input actions: {}", checked.error().message));
    }
    return actions;
}

/// @brief Reads the [[collisionLayers]] tables.
Result<std::vector<Physics::CollisionLayerDesc>> readLayers(const toml::table& table)
{
    std::vector<Physics::CollisionLayerDesc> layers;
    const toml::array* const list = table["collisionLayers"].as_array();
    if (list == nullptr)
    {
        return layers;
    }
    for (const toml::node& node : *list)
    {
        const toml::table* const entry = node.as_table();
        if (entry == nullptr)
        {
            return fail(ErrorCode::ParseError, "a collision layer isn't a table");
        }
        Physics::CollisionLayerDesc layer{.name = std::string{(*entry)["name"].value_or(std::string_view{})}};
        if (const toml::array* const ignores = (*entry)["ignores"].as_array())
        {
            for (const toml::node& ignored : *ignores)
            {
                layer.ignores.emplace_back(ignored.value_or(std::string_view{}));
            }
        }
        layers.push_back(std::move(layer));
    }
    if (const Result<Physics::CollisionLayers> checked = Physics::CollisionLayers::create(layers); !checked)
    {
        return fail(ErrorCode::ParseError, std::format("the project's collision layers: {}", checked.error().message));
    }
    return layers;
}

/// @brief One collision layer as a table.
std::string layerText(const Physics::CollisionLayerDesc& layer)
{
    std::string ignores;
    for (const std::string& name : layer.ignores)
    {
        ignores += std::format("{}{}", ignores.empty() ? "" : ", ", tomlQuoted(name));
    }
    return std::format("\n[[collisionLayers]]\nname = {}\nignores = [{}]\n", tomlQuoted(layer.name), ignores);
}

/// @brief One action as a table.
std::string actionText(const Input::InputAction& action)
{
    std::string controls;
    for (const std::string& name : Input::controlNames(action.controls))
    {
        controls += std::format("{}{}", controls.empty() ? "" : ", ", tomlQuoted(name));
    }
    std::string text = std::format("\n[[actions]]\nname = {}\n", tomlQuoted(action.name));
    if (action.deadZone != Input::c_defaultDeadZone)
    {
        // Always with a point: TOML would read "0" as a whole number, which isn't a float to every reader.
        text += std::format("deadZone = {}{}\n", action.deadZone, action.deadZone == 0.0F ? ".0" : "");
    }
    return text + std::format("controls = [{}]\n", controls);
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
                        .loadingScene = std::string{table["loadingScene"].value_or(std::string_view{})},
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
    for (const auto& [what, scene] : {std::pair<std::string_view, const std::string&>{"start", project.startScene},
                                      std::pair<std::string_view, const std::string&>{"loading", project.loadingScene}})
    {
        if (!scene.empty() && !FileSystem::isValidPackagePath(scene))
        {
            return fail(ErrorCode::ParseError,
                        std::format("the {} scene '{}' isn't a path inside the project (relative, "
                                    "'/' between folders, no '..')",
                                    what, scene));
        }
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
    Result<std::vector<Input::InputAction>> actions = readActions(table);
    if (!actions)
    {
        return Unexpected<Error>{actions.error()};
    }
    project.actions = std::move(*actions);
    Result<std::vector<Physics::CollisionLayerDesc>> layers = readLayers(table);
    if (!layers)
    {
        return Unexpected<Error>{layers.error()};
    }
    project.collisionLayers = std::move(*layers);
    return project;
}

std::string writeProjectFile(const ProjectFile& project)
{
    std::string text = "# Meow2 project: Assets/ holds what's imported, Scenes/ the scenes.\n";
    const int version = !project.collisionLayers.empty() ? 3 : !project.actions.empty() ? 2 : 1;
    text += std::format("format = \"meow2-project\"\nversion = {}\nname = {}\n", version, tomlQuoted(project.name));
    if (project.scriptLanguage)
    {
        text += "# Every script of the project is in this language; it can't be changed.\n";
        text += std::format("scriptLanguage = {}\n", tomlQuoted(Scripting::scriptLanguageId(*project.scriptLanguage)));
    }
    if (!project.startScene.empty())
    {
        text += std::format("startScene = {}\n", tomlQuoted(project.startScene));
    }
    if (!project.loadingScene.empty())
    {
        text += "# Shown while another scene loads, unless a script names one itself.\n";
        text += std::format("loadingScene = {}\n", tomlQuoted(project.loadingScene));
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
    if (!project.actions.empty())
    {
        text += "\n# What scripts ask for by name, and the controls the game comes with; players may choose others.\n";
        for (const Input::InputAction& action : project.actions)
        {
            text += actionText(action);
        }
    }
    if (!project.collisionLayers.empty())
    {
        text += "\n# What can collide with what: a layer passes through those it ignores (either one may say so).\n";
        for (const Physics::CollisionLayerDesc& layer : project.collisionLayers)
        {
            text += layerText(layer);
        }
    }
    return text;
}
} // namespace Meow2::Packaging
