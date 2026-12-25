#pragma once

/// @file
/// @brief Edits of a behaviour tree, node by node: what the `behaviorTree.*` editing commands do to the tree they read.
///
/// The graph reads **right to left** (as the tool shown for *The Division* does): the root at the right, children to
/// the left of their parent, the most important on top. So where a node is among its siblings is also when it's tried.
/// Every function is a plain function on the tree: no files, no widgets, no state.

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>

namespace Meow2::Editor
{
/// @brief How far a child's column is to the left of its parent's, in graph units (pixels at 100 % zoom).
inline constexpr float c_behaviorColumn = 260.0F;

/// @brief How far apart the rows of arranged nodes are, in graph units; more than a node is high.
inline constexpr float c_behaviorRow = 80.0F;

/// @brief New places by node ID: each node's top left corner in the graph, x to the right and y down.
using BehaviorPositions = std::map<std::int32_t, std::array<float, 2>>;

/// @brief How many children a kind of node takes.
/// @param kind The kind.
/// @return 0 (conditions, actions and the like), 1 (invert, repeat, ...) or SIZE_MAX (selector, sequence, parallel).
[[nodiscard]] std::size_t behaviorChildLimit(Ai::NodeKind kind) noexcept;

/// @brief Gives nodes without a place one, so every node can be seen: trees written by hand or by an agent have none.
///
/// A node at exactly (0, 0) has none, but for the root. When no node has a place the whole tree is arranged; otherwise
/// each one goes to the left of its parent, under what is there already.
/// @param tree The tree; only positions change.
void placeBehaviorNodes(Ai::BehaviorTree& tree);

/// @brief Arranges the whole tree: the root at (0, 0), every node left of all its parents, siblings in their order from
///        top to bottom, no two overlapping. Nodes the root doesn't reach go below. The same tree is always arranged
///        the same way.
/// @param tree The tree; only positions change.
void arrangeBehaviorNodes(Ai::BehaviorTree& tree);

/// @brief Moves nodes, and puts one that was moved above or below a sibling before or after it in their parents'
///        children. Moves that pass no sibling change no order.
/// @param tree      The tree; every node should have a place (placeBehaviorNodes()).
/// @param positions The new places.
/// @return Nothing; ErrorCode::NotFound when a node doesn't exist (nothing changed).
[[nodiscard]] Result<void> moveBehaviorNodes(Ai::BehaviorTree& tree, const BehaviorPositions& positions);

/// @brief Adds a node with the next free ID. The first node of a tree without a root becomes its root.
/// @param tree The tree.
/// @param node The node; its ID is replaced.
/// @return Its ID.
std::int32_t addBehaviorNode(Ai::BehaviorTree& tree, Ai::BehaviorNode node);

/// @brief Puts a node under another one, or gives a child it already is another place.
/// @param tree   The tree.
/// @param parent The parent's ID.
/// @param child  The child's ID; it may have other parents too, and keeps them.
/// @param index  Its place among the children, 0 the most important; empty: by its height in the graph.
/// @return Nothing; ErrorCode::NotFound when either doesn't exist, ErrorCode::InvalidArgument when the parent can't
///         have it: a kind without children, a decorator that has its child, a node that would be under itself.
[[nodiscard]] Result<void> connectBehaviorNodes(Ai::BehaviorTree& tree, std::int32_t parent, std::int32_t child,
                                                std::optional<std::size_t> index = std::nullopt);

/// @brief Takes a node from under another one. It stays in the tree, and doesn't run if that was its only place.
/// @param tree   The tree.
/// @param parent The parent's ID.
/// @param child  The child's ID.
/// @return Nothing; ErrorCode::NotFound when the parent doesn't exist or has no such child.
[[nodiscard]] Result<void> disconnectBehaviorNodes(Ai::BehaviorTree& tree, std::int32_t parent, std::int32_t child);

/// @brief Removes nodes, also from their parents' children. Their own children stay, under no parent. Without its root
///        a tree has none.
/// @param tree  The tree.
/// @param nodes The IDs.
/// @return Nothing; ErrorCode::NotFound when one doesn't exist (nothing changed).
[[nodiscard]] Result<void> removeBehaviorNodes(Ai::BehaviorTree& tree, std::span<const std::int32_t> nodes);

/// @brief Makes a node the one the tree starts at.
/// @param tree The tree.
/// @param node The node's ID.
/// @return Nothing; ErrorCode::NotFound when it doesn't exist.
[[nodiscard]] Result<void> setBehaviorRoot(Ai::BehaviorTree& tree, std::int32_t node);

/// @brief Renames a blackboard key everywhere: nodes that name it, and `"$key"` in values and arguments.
/// @param tree The tree.
/// @param from The key's name.
/// @param to   Its new name.
/// @return Nothing; ErrorCode::NotFound without such a key, ErrorCode::AlreadyExists when the new name is taken.
[[nodiscard]] Result<void> renameBehaviorKey(Ai::BehaviorTree& tree, std::string_view from, std::string_view to);
} // namespace Meow2::Editor
