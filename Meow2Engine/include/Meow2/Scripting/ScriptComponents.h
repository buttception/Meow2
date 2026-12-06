#pragma once

/// @file
/// @brief The Script component: which scripts run on an entity, and the property values its instances start with.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Scripting
{
/// @brief The extension of Lua scripts.
inline constexpr std::string_view c_luaExtension = ".lua";

/// @brief The extension of C# scripts.
inline constexpr std::string_view c_csExtension = ".cs";

/// @brief The scripts that run on an entity while the game plays (ScriptScene). Plain data.
///
/// Each entry is a script asset (a `.lua` or `.cs` file with its `.meta`); every entity gets its own instance of each,
/// with its own state, so one script can drive many entities. They run in list order. An empty entry is skipped.
///
/// A script's top-level values (`speed = 90` in the table it returns; a C# class's public fields) are its
/// **properties**: every instance starts with them. `properties` overrides them for this entity's instances, as
/// `name=value` texts read by the default's kind (parsePropertyValue()), e.g. `speed=120`, `label=Hello`,
/// `tint=1, 0, 0`. A name is applied to every listed script that has a property of that name.
struct Script
{
    std::vector<AssetId> scripts{};        ///< The script assets, in the order they run.
    std::vector<std::string> properties{}; ///< Property values for this entity: `name=value`, one per name.
};

/// @brief One entry of Script::properties, split. Plain data.
struct PropertyOverride
{
    std::string name;  ///< The property's name.
    std::string value; ///< Its value as text (parsePropertyValue()).
};

/// @brief Splits a `name=value` entry at its first `=`; spaces around the name don't count.
/// @param entry The entry.
/// @return Its name and value, or nothing when it has no `=` or no name.
[[nodiscard]] std::optional<PropertyOverride> splitProperty(std::string_view entry);

/// @brief Registers Script with a component registry, for scene files, the inspector and MCP.
///
/// Version 2 added `properties` (version 1 files read with none).
/// @param registry The registry.
void registerScriptComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Scripting
