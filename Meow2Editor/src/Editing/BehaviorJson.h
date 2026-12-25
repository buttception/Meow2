/// @file
/// @brief Behaviour trees as JSON, for the `behaviorTree.*` commands (BehaviorCommands.cpp).

#pragma once

#include <Meow2/Ai/BehaviorTree.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <string>

namespace Meow2::Editor
{
/// @brief A behaviour tree and the file it's in. Plain data.
struct BehaviorTreeFile
{
    std::string source;    ///< Its virtual path.
    Ai::BehaviorTree tree; ///< What the file says.
};

/// @brief What keeps a tree from running, for commands' `problems`.
/// @param tree The tree.
/// @return A list of {node, message}; node 0 is the whole tree.
[[nodiscard]] QJsonArray behaviorProblemsJson(const Ai::BehaviorTree& tree);

/// @brief A blackboard or argument value as JSON.
/// @param value The value.
/// @return A bool, number, text or list of numbers; null for nothing and for entities (which only a playing scene can
///         name: PlayMode).
[[nodiscard]] QJsonValue behaviorValueJson(const Ai::Value& value);

/// @brief A node as `behaviorTree.set` takes it: only the fields its kind uses.
/// @param node     The node.
/// @param treePath A sub-tree's project path, for people; "" for other kinds.
/// @return The JSON.
[[nodiscard]] QJsonObject behaviorNodeJson(const Ai::BehaviorNode& node, const QString& treePath);
} // namespace Meow2::Editor
