#pragma once

/// @file
/// @brief Behaviour trees: a `.m2tree` file saying how a character decides what to do.
/// @see docs/wiki/BehaviorTrees.md

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Ai
{
/// @brief A behaviour tree file's extension.
inline constexpr std::string_view c_behaviorTreeExtension = ".m2tree";

/// @brief Whether a path is a behaviour tree's (by its extension, any case).
/// @param path A file path.
/// @return True for `.m2tree`.
[[nodiscard]] bool isBehaviorTreePath(std::string_view path) noexcept;

/// @brief A value on a blackboard or in a node, the same type scripts pass: true or false, a number, text, a list of
///        numbers (a vector) or an entity.
using Value = Scripting::ScriptValue;

/// @brief What a node does.
enum class NodeKind : std::uint8_t
{
    Selector,  ///< Tries its children in order until one doesn't fail: "the most important thing I can do now".
    Sequence,  ///< Runs its children in order until one doesn't succeed: "first this, then that".
    Parallel,  ///< Runs its children at once; fails when one fails (see BehaviorNode::untilFirst for when it ends).
    Invert,    ///< Turns its child's success into failure and back.
    Succeed,   ///< Runs its child and always succeeds.
    Repeat,    ///< Runs its child again and again: `count` times, or forever at 0; fails when the child fails.
    Cooldown,  ///< Fails for `seconds` after its child last ended.
    TimeLimit, ///< Interrupts its child and fails when it runs longer than `seconds`.
    Condition, ///< Succeeds or fails at once: compares a blackboard key, or asks a script `function`.
    Action,    ///< Calls a script `function` every step until it says it's done.
    Wait,      ///< Runs for `seconds`, give or take `variation`, then succeeds.
    SetValue,  ///< Writes `value` to the blackboard's `key` and succeeds.
    Subtree    ///< Runs another behaviour tree in its place.
};

/// @brief NodeKind's names in files and commands, by value.
inline constexpr std::array<std::string_view, 13> c_nodeKindNames{
    "selector",  "sequence",  "parallel", "invert", "succeed",  "repeat", "cooldown",
    "timeLimit", "condition", "action",   "wait",   "setValue", "subtree"};

/// @brief A node kind's name (c_nodeKindNames).
/// @param kind The kind.
/// @return Its name.
[[nodiscard]] std::string_view nodeKindName(NodeKind kind) noexcept;

/// @brief The node kind of a name (c_nodeKindNames).
/// @param name The name.
/// @return The kind; ErrorCode::InvalidArgument for an unknown name.
[[nodiscard]] Result<NodeKind> nodeKindFromName(std::string_view name);

/// @brief How a condition compares a blackboard key with its value.
enum class Comparison : std::uint8_t
{
    IsSet,        ///< True, not 0, not empty, or an entity that still exists.
    NotSet,       ///< The opposite of IsSet.
    Equal,        ///< The same value.
    NotEqual,     ///< Another value.
    Less,         ///< A smaller number.
    LessEqual,    ///< A smaller number, or the same.
    Greater,      ///< A larger number.
    GreaterEqual, ///< A larger number, or the same.
};

/// @brief Comparison's names in files and commands, by value.
inline constexpr std::array<std::string_view, 8> c_comparisonNames{"isSet", "notSet", "==", "!=", "<", "<=", ">", ">="};

/// @brief What a blackboard key holds.
enum class KeyType : std::uint8_t
{
    Bool,   ///< True or false.
    Number, ///< A number.
    Text,   ///< Text.
    Vector, ///< A list of numbers: a position, a direction, a colour.
    Entity  ///< An entity, or none.
};

/// @brief KeyType's names in files and commands, by value.
inline constexpr std::array<std::string_view, 5> c_keyTypeNames{"bool", "number", "text", "vector", "entity"};

/// @brief One value a tree's characters remember. Plain data.
struct BlackboardKey
{
    std::string name;             ///< Its name: a letter, then letters, digits or `_`.
    KeyType type = KeyType::Bool; ///< What it holds.
    Value value = Value{false};   ///< What it starts with. An entity starts as none (files can't name one).

    /// @brief Keys are equal when every field is.
    friend bool operator==(const BlackboardKey&, const BlackboardKey&) = default;
};

/// @brief One node of a tree. Plain data: only the fields its kind uses mean anything (and are saved).
///
/// `arguments` and `value` may name a blackboard key as the text `"$key"`: its value is used when the node runs.
struct BehaviorNode
{
    std::int32_t id = 0;                       ///< Its number in the file, 1 or more, unique.
    NodeKind kind = NodeKind::Selector;        ///< What it does.
    std::vector<std::int32_t> children{};      ///< The nodes under it by ID, most important first.
    std::string function{};                    ///< Action, Condition: a function of the entity's scripts.
    Scripting::ScriptRecord arguments{};       ///< Action, Condition: what the function is given, by name.
    std::string key{};                         ///< Condition (without a function), SetValue: the blackboard key.
    Comparison compare = Comparison::IsSet;    ///< Condition: how `key` is compared.
    Value value{};                             ///< Condition: what `key` is compared with. SetValue: what's written.
    bool once = false;                         ///< Condition: checked only when reached, so it never interrupts.
    bool untilFirst = false;                   ///< Parallel: ends with its first child, interrupting the others. Off:
                                               ///< ends when all have succeeded.
    float seconds = 1.0F;                      ///< Wait, Cooldown, TimeLimit: how long.
    float variation = 0.0F;                    ///< Wait: up to this much shorter or longer, at random.
    std::int32_t count = 0;                    ///< Repeat: how often; 0: forever.
    AssetId tree{};                            ///< Subtree: which.
    std::string comment{};                     ///< For people.
    std::array<float, 2> position{0.0F, 0.0F}; ///< Where the graph editor shows it.

    /// @brief Nodes are equal when every field is.
    friend bool operator==(const BehaviorNode&, const BehaviorNode&) = default;
};

/// @brief A behaviour tree: the contents of a `.m2tree` file. Plain data.
///
/// The nodes are a flat list that name their children by ID, so a node may have several parents (each place it's used
/// runs on its own), and a node under no parent is kept but doesn't run.
///
/// ```toml
/// format = "meow2.behaviortree"
/// version = 1
/// root = 1
///
/// [[key]]
/// name = "enemy"
/// type = "entity"
///
/// [[node]]
/// id = 1
/// kind = "selector"
/// children = [2, 4]
/// ```
struct BehaviorTree
{
    std::int32_t root = 0;             ///< The node it starts at; 0: none yet.
    std::vector<BlackboardKey> keys{}; ///< What its characters remember.
    std::vector<BehaviorNode> nodes{}; ///< Every node.

    /// @brief Trees are equal when every field is.
    friend bool operator==(const BehaviorTree&, const BehaviorTree&) = default;
};

/// @brief A tree's node by ID.
/// @param tree The tree.
/// @param id   The ID.
/// @return The node, or null.
[[nodiscard]] const BehaviorNode* findNode(const BehaviorTree& tree, std::int32_t id) noexcept;

/// @brief A tree's blackboard key by name.
/// @param tree The tree.
/// @param name The name.
/// @return The key, or null.
[[nodiscard]] const BlackboardKey* findKey(const BehaviorTree& tree, std::string_view name) noexcept;

/// @brief What a key of a type holds before anything is written: false, 0, "", an empty list, no entity.
/// @param type The type.
/// @return The value.
[[nodiscard]] Value emptyValue(KeyType type);

/// @brief A value as a key of a type holds it: whole numbers become numbers, nothing the type's empty value.
/// @param value The value.
/// @param type  The key's type.
/// @return The value; ErrorCode::InvalidArgument when it's of another type.
[[nodiscard]] Result<Value> valueAs(const Value& value, KeyType type);

/// @brief The key a node's value names, for a text such as `"$enemy"`.
/// @param value The value.
/// @return The key's name, or "" when the value stands for itself.
[[nodiscard]] std::string_view referencedKey(const Value& value) noexcept;

/// @brief Reads a tree from a file's text. Only what it says is checked, not whether it can run
///        (checkBehaviorTree()), so a half-finished tree can be saved and opened.
/// @param text The TOML text.
/// @param path For messages.
/// @return The tree; ErrorCode::ParseError for bad TOML, another format or a newer version; ErrorCode::InvalidArgument
///         for an unknown kind, type or comparison, a missing or repeated ID, or a field of the wrong type.
[[nodiscard]] Result<BehaviorTree> parseBehaviorTree(std::string_view text, std::string_view path);

/// @brief A tree's file text, deterministic (the same tree always gives the same text, for clean diffs).
/// @param tree The tree.
/// @return The TOML text.
[[nodiscard]] std::string behaviorTreeText(const BehaviorTree& tree);

/// @brief Something that keeps a tree from running. Plain data.
struct TreeProblem
{
    std::int32_t node = 0; ///< The node at fault; 0: the tree or a key.
    std::string message;   ///< What's wrong, e.g. "invert needs one child, it has 2".

    /// @brief Problems are equal when their node and message are.
    friend bool operator==(const TreeProblem&, const TreeProblem&) = default;
};

/// @brief What keeps a tree from running: no root, children that don't exist or don't fit their parent, a node under
///        itself, unknown keys, comparisons and values that don't fit a key, missing functions and trees. Nodes the
///        root doesn't reach are not checked.
///
/// Sub-trees are only checked for being named; compileBehaviorTree() (BehaviorRunner.h) follows them.
/// @param tree The tree.
/// @return One entry per problem; empty: it can run.
[[nodiscard]] std::vector<TreeProblem> checkBehaviorTree(const BehaviorTree& tree);
} // namespace Meow2::Ai
