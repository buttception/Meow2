/// @file
/// @brief The component that gives an entity a behaviour tree.
/// @see docs/wiki/BehaviorTrees.md

#pragma once

#include <Meow2/Core/Id/Uuid.h>

#include <string>
#include <vector>

namespace Meow2::Scene
{
class ComponentRegistry;
} // namespace Meow2::Scene

namespace Meow2::Ai
{
/// @brief Runs a behaviour tree on its entity while the game plays (AiScene). Plain data.
///
/// The tree's actions and conditions are functions of the entity's own scripts, so it usually has a Script too. The
/// component is named "BehaviorTree" in files, the Inspector and scripts.
struct BehaviorTreeComponent
{
    AssetId tree{};      ///< The `.m2tree` asset; invalid: nothing runs. Changing it while playing starts the new one.
    bool enabled = true; ///< Off: what runs is interrupted, and nothing starts until it's on again.
    /// @brief What this entity's blackboard starts with, over the tree's defaults: `key=value`, one per key. Vectors
    ///        are numbers separated by commas, entities their ID.
    std::vector<std::string> values{};
};

/// @brief Registers the component with a component registry, for scene files, the inspector and MCP.
/// @param registry The registry.
void registerAiComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Ai
