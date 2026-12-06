/// @file
/// @brief The Script component's registration (ScriptComponents.h).

#include <Meow2/Scripting/ScriptComponents.h>

namespace Meow2::Scripting
{
std::optional<PropertyOverride> splitProperty(std::string_view entry)
{
    const std::size_t equals = entry.find('=');
    if (equals == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::string_view name = entry.substr(0, equals);
    const std::size_t first = name.find_first_not_of(" \t");
    if (first == std::string_view::npos)
    {
        return std::nullopt;
    }
    name = name.substr(first, name.find_last_not_of(" \t") - first + 1);
    return PropertyOverride{.name = std::string{name}, .value = std::string{entry.substr(equals + 1)}};
}

void registerScriptComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    Scene::ComponentDesc script =
        component<Script>("Script", 2,
                          {field<Script>("scripts", [](Script& c) -> auto& { return c.scripts; }),
                           field<Script>("properties", [](Script& c) -> auto& { return c.properties; })});
    // Version 2 added the property values. An older build runs the scripts with their defaults.
    script.migrations.push_back(
        {.from = 1,
         .up = [](Scene::FieldTable& table) { table.emplace("properties", std::vector<std::string>{}); },
         .down =
             [](Scene::FieldTable& table)
         {
             table.erase("properties");
         }});
    registry.add(std::move(script));
}
} // namespace Meow2::Scripting
