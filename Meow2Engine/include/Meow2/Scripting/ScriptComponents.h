#pragma once

/// @file
/// @brief The Script component: which scripts run on an entity.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <string_view>
#include <vector>

namespace Meow2::Scripting
{
/// @brief The extension of Lua scripts.
inline constexpr std::string_view c_luaExtension = ".lua";

/// @brief The scripts that run on an entity while the game plays (ScriptScene). Plain data.
///
/// Each entry is a script asset (a `.lua` file with its `.meta`); every entity gets its own instance of each, with its
/// own state, so one script can drive many entities. They run in list order. An empty entry is skipped.
struct Script
{
    std::vector<AssetId> scripts{}; ///< The script assets, in the order they run.
};

/// @brief Registers Script with a component registry, for scene files, the inspector and MCP.
/// @param registry The registry.
void registerScriptComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Scripting
