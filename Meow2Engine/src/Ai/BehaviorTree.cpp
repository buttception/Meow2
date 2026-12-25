/// @file
/// @brief Behaviour tree files and their checks (BehaviorTree.h).

#include <Meow2/Ai/BehaviorTree.h>

#include <toml++/toml.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace Meow2::Ai
{
namespace
{
/// @brief The `format` key's value in every behaviour tree file.
constexpr std::string_view c_format = "meow2.behaviortree";
/// @brief The file version this build writes (and the newest it reads).
constexpr std::int64_t c_version = 1;

/// @brief The index of a name in a table of names, or nothing.
template <std::size_t Count>
std::optional<std::size_t> indexOf(const std::array<std::string_view, Count>& names, std::string_view name)
{
    const auto found = std::ranges::find(names, name);
    return found == names.end() ? std::nullopt : std::optional{static_cast<std::size_t>(found - names.begin())};
}

/// @brief A table of names as a list for messages.
template <std::size_t Count>
std::string listed(const std::array<std::string_view, Count>& names)
{
    std::string text;
    for (const std::string_view name : names)
    {
        text += text.empty() ? "" : ", ";
        text += name;
    }
    return text;
}

/// @brief Whether a name is a letter, then letters, digits or `_` (what scripts can call and `$name` can name).
bool isIdentifier(std::string_view name)
{
    const auto letter = [](char c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    return !name.empty() && letter(name.front()) &&
           std::ranges::all_of(name, [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}

/// @brief A TOML basic string: quotes, backslashes and control characters escaped; other UTF-8 kept as it is.
std::string quoted(std::string_view text)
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
                if (const auto byte = static_cast<unsigned char>(c); byte < 0x20 || byte == 0x7F)
                {
                    out += std::format("\\u{:04X}", static_cast<unsigned>(byte));
                }
                else
                {
                    out += c;
                }
        }
    }
    return out + "\"";
}

/// @brief A value as TOML; numbers as the shortest text that reads back the same.
std::string valueText(const Value& value)
{
    return std::visit(
        []<class T>(const T& held) -> std::string
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                return held ? "true" : "false";
            }
            else if constexpr (std::is_same_v<T, std::int64_t> || std::is_same_v<T, double>)
            {
                return std::format("{}", held);
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                return quoted(held);
            }
            else if constexpr (std::is_same_v<T, std::vector<double>>)
            {
                std::string text = "[";
                for (const double number : held)
                {
                    text += std::format("{}{}", text.size() == 1 ? "" : ", ", number);
                }
                return text + "]";
            }
            else
            {
                return {}; // nothing, and kinds a tree never holds
            }
        },
        value);
}

/// @brief A TOML value as a node's or key's value: true/false, a finite number, text or a list of numbers.
std::optional<Value> readValue(const toml::node& node)
{
    if (const auto flag = node.value_exact<bool>())
    {
        return Value{*flag};
    }
    if (node.is_number())
    {
        const double number = node.value<double>().value_or(0.0);
        return std::isfinite(number) ? std::optional{Value{number}} : std::nullopt;
    }
    if (auto text = node.value_exact<std::string>())
    {
        return Value{std::move(*text)};
    }
    if (const toml::array* list = node.as_array())
    {
        std::vector<double> numbers;
        for (const toml::node& entry : *list)
        {
            const std::optional<double> number = entry.is_number() ? entry.value<double>() : std::nullopt;
            if (!number || !std::isfinite(*number))
            {
                return std::nullopt;
            }
            numbers.push_back(*number);
        }
        return Value{std::move(numbers)};
    }
    return std::nullopt;
}

/// @brief Reads one table of a tree file (a key or a node), collecting the first thing that's wrong.
class TableReader
{
public:
    /// @brief Reads `table`; `where` names it in messages (`Guard.m2tree: node 3`).
    TableReader(const toml::table& table, std::string where)
        : m_table(table)
        , m_where(std::move(where))
    {
    }

    /// @brief Records a problem with a field, if it's the first.
    void refuse(std::string_view field, std::string_view expected)
    {
        if (!m_error)
        {
            m_error = Error{ErrorCode::InvalidArgument, std::format("{}: {} must be {}", m_where, field, expected)};
        }
    }

    /// @brief Text; `target` keeps its value when the field is absent.
    void read(std::string_view field, std::string& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            if (auto text = node->value_exact<std::string>())
            {
                target = std::move(*text);
                return;
            }
            refuse(field, "text");
        }
    }

    /// @brief True or false.
    void read(std::string_view field, bool& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            if (const auto flag = node->value_exact<bool>())
            {
                target = *flag;
                return;
            }
            refuse(field, "true or false");
        }
    }

    /// @brief A number, 0 or more.
    void read(std::string_view field, float& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            const std::optional<double> number = node->is_number() ? node->value<double>() : std::nullopt;
            if (number && *number >= 0.0 && *number <= static_cast<double>(std::numeric_limits<float>::max()))
            {
                target = static_cast<float>(*number);
                return;
            }
            refuse(field, "a number, 0 or more");
        }
    }

    /// @brief A whole number, 0 or more.
    void read(std::string_view field, std::int32_t& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            const std::optional<std::int32_t> number = whole(*node);
            if (number)
            {
                target = *number;
                return;
            }
            refuse(field, "a whole number, 0 or more");
        }
    }

    /// @brief A list of whole numbers.
    void read(std::string_view field, std::vector<std::int32_t>& target)
    {
        const toml::node* node = m_table.get(field);
        if (node == nullptr)
        {
            return;
        }
        const toml::array* list = node->as_array();
        if (list == nullptr)
        {
            refuse(field, "a list of node IDs");
            return;
        }
        for (const toml::node& entry : *list)
        {
            const std::optional<std::int32_t> number = whole(entry);
            if (!number)
            {
                refuse(field, "a list of node IDs");
                return;
            }
            target.push_back(*number);
        }
    }

    /// @brief One name of a table of names, as its enum.
    template <class Enum, std::size_t Count>
    void readName(std::string_view field, const std::array<std::string_view, Count>& names, Enum& target, bool required)
    {
        const toml::node* node = m_table.get(field);
        if (node == nullptr)
        {
            if (required)
            {
                refuse(field, std::format("one of {}", listed(names)));
            }
            return;
        }
        const std::optional<std::string> name = node->value_exact<std::string>();
        if (const auto index = indexOf(names, name.value_or("")))
        {
            target = static_cast<Enum>(*index);
            return;
        }
        refuse(field, std::format("one of {}", listed(names)));
    }

    /// @brief A value.
    void read(std::string_view field, Value& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            if (std::optional<Value> value = readValue(*node))
            {
                target = std::move(*value);
                return;
            }
            refuse(field, "true, false, a number, text or a list of numbers");
        }
    }

    /// @brief Named values, sorted by name.
    void read(std::string_view field, Scripting::ScriptRecord& target)
    {
        const toml::node* node = m_table.get(field);
        if (node == nullptr)
        {
            return;
        }
        const toml::table* values = node->as_table();
        if (values == nullptr)
        {
            refuse(field, "named values, such as { speed = 2 }");
            return;
        }
        for (const auto& [name, entry] : *values)
        {
            std::optional<Value> value = readValue(entry);
            if (!value)
            {
                refuse(std::format("{}.{}", field, name.str()), "true, false, a number, text or a list of numbers");
                return;
            }
            target.fields.push_back({.name = std::string{name.str()}, .value = std::move(*value)});
        }
        std::ranges::sort(target.fields, {}, &Scripting::ScriptField::name);
    }

    /// @brief An asset ID.
    void read(std::string_view field, AssetId& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            const std::optional<std::string> text = node->value_exact<std::string>();
            const Result<Uuid> id = text ? Uuid::parse(*text) : Result<Uuid>{fail(ErrorCode::InvalidArgument)};
            if (id && id->kind() == IdKind::Asset)
            {
                target = AssetId{*id};
                return;
            }
            refuse(field, "an asset ID");
        }
    }

    /// @brief The graph editor's position.
    void read(std::string_view field, std::array<float, 2>& target)
    {
        if (const toml::node* node = m_table.get(field))
        {
            const std::optional<Value> value = readValue(*node);
            const auto* numbers = value ? std::get_if<std::vector<double>>(&*value) : nullptr;
            if (numbers != nullptr && numbers->size() == 2)
            {
                target = {static_cast<float>((*numbers)[0]), static_cast<float>((*numbers)[1])};
                return;
            }
            refuse(field, "two numbers");
        }
    }

    /// @brief The first problem, if any.
    [[nodiscard]] const std::optional<Error>& error() const
    {
        return m_error;
    }

private:
    /// @brief A whole number from 0 up, or nothing.
    static std::optional<std::int32_t> whole(const toml::node& node)
    {
        const std::optional<std::int64_t> number = node.value_exact<std::int64_t>();
        return number && *number >= 0 && *number <= std::numeric_limits<std::int32_t>::max()
                   ? std::optional{static_cast<std::int32_t>(*number)}
                   : std::nullopt;
    }

    const toml::table& m_table;
    std::string m_where;
    std::optional<Error> m_error;
};

/// @brief Whether a kind has a list of children (any number), one child, or none.
enum class ChildRule : std::uint8_t
{
    None, ///< A leaf.
    One,  ///< A decorator.
    Many  ///< A composite.
};

ChildRule childRuleOf(NodeKind kind)
{
    switch (kind)
    {
        case NodeKind::Selector:
        case NodeKind::Sequence:
        case NodeKind::Parallel:
            return ChildRule::Many;
        case NodeKind::Invert:
        case NodeKind::Succeed:
        case NodeKind::Repeat:
        case NodeKind::Cooldown:
        case NodeKind::TimeLimit:
            return ChildRule::One;
        case NodeKind::Condition:
        case NodeKind::Action:
        case NodeKind::Wait:
        case NodeKind::SetValue:
        case NodeKind::Subtree:
            break;
    }
    return ChildRule::None;
}

/// @brief Reads every `[[key]]`.
Result<void> readKeys(const toml::array& list, std::string_view path, BehaviorTree& tree)
{
    for (const toml::node& entry : list)
    {
        const toml::table* table = entry.as_table();
        if (table == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: every key must be a [[key]] table", path));
        }
        BlackboardKey key;
        TableReader reader{*table, std::format("{}: key \"{}\"", path, (*table)["name"].value_or(""))};
        reader.read("name", key.name);
        reader.readName("type", c_keyTypeNames, key.type, true);
        key.value = emptyValue(key.type);
        Value value;
        reader.read("value", value);
        if (!reader.error() && !isIdentifier(key.name))
        {
            reader.refuse("name", "a letter, then letters, digits or _");
        }
        if (!reader.error() && findKey(tree, key.name) != nullptr)
        {
            reader.refuse("name", "used once");
        }
        if (!reader.error())
        {
            Result<Value> typed = valueAs(value, key.type);
            if (typed)
            {
                key.value = std::move(*typed);
            }
            else
            {
                reader.refuse("value",
                              std::format("of its type, {}", c_keyTypeNames[static_cast<std::size_t>(key.type)]));
            }
        }
        if (reader.error())
        {
            return Unexpected<Error>{*reader.error()};
        }
        tree.keys.push_back(std::move(key));
    }
    return {};
}

/// @brief Reads every `[[node]]`.
Result<void> readNodes(const toml::array& list, std::string_view path, BehaviorTree& tree)
{
    std::set<std::int32_t> ids;
    for (const toml::node& entry : list)
    {
        const toml::table* table = entry.as_table();
        if (table == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: every node must be a [[node]] table", path));
        }
        BehaviorNode node;
        TableReader reader{*table, std::format("{}: node {}", path, (*table)["id"].value_or(std::int64_t{0}))};
        reader.read("id", node.id);
        reader.readName("kind", c_nodeKindNames, node.kind, true);
        reader.read("children", node.children);
        reader.read("function", node.function);
        reader.read("arguments", node.arguments);
        reader.read("key", node.key);
        reader.readName("compare", c_comparisonNames, node.compare, false);
        reader.read("value", node.value);
        reader.read("once", node.once);
        reader.read("untilFirst", node.untilFirst);
        reader.read("seconds", node.seconds);
        reader.read("variation", node.variation);
        reader.read("count", node.count);
        reader.read("tree", node.tree);
        reader.read("comment", node.comment);
        reader.read("position", node.position);
        if (!reader.error() && node.id < 1)
        {
            reader.refuse("id", "1 or more");
        }
        if (!reader.error() && !ids.insert(node.id).second)
        {
            reader.refuse("id", "used once");
        }
        if (reader.error())
        {
            return Unexpected<Error>{*reader.error()};
        }
        tree.nodes.push_back(std::move(node));
    }
    return {};
}

/// @brief Checks one tree's structure (checkBehaviorTree()).
class TreeChecker
{
public:
    /// @brief Checks `tree` into `problems`.
    TreeChecker(const BehaviorTree& tree, std::vector<TreeProblem>& problems)
        : m_tree(tree)
        , m_problems(problems)
    {
        for (const BehaviorNode& node : tree.nodes)
        {
            m_nodes.emplace(node.id, &node);
        }
    }

    /// @brief Checks everything the root reaches.
    void check()
    {
        if (m_tree.root == 0)
        {
            add(0, "it has no root node");
            return;
        }
        if (!m_nodes.contains(m_tree.root))
        {
            add(0, std::format("its root, node {}, doesn't exist", m_tree.root));
            return;
        }
        visit(m_tree.root);
    }

private:
    void add(std::int32_t node, std::string message)
    {
        m_problems.push_back({.node = node, .message = std::move(message)});
    }

    /// @brief Checks a node and what's under it, once however many parents it has. The walk keeps its own stack: a
    ///        hand-written file may nest deeper than the program's stack allows.
    void visit(std::int32_t root)
    {
        struct Step
        {
            const BehaviorNode* node;
            std::size_t next;
        };
        std::vector<Step> path;
        std::set<std::int32_t> open;
        std::set<std::int32_t> done;
        const auto enter = [&](std::int32_t id)
        {
            const BehaviorNode* node = m_nodes.at(id);
            checkNode(*node);
            open.insert(id);
            path.push_back({.node = node, .next = 0});
        };
        enter(root);
        while (!path.empty())
        {
            Step& step = path.back();
            if (step.next == step.node->children.size())
            {
                open.erase(step.node->id);
                done.insert(step.node->id);
                path.pop_back();
                continue;
            }
            const std::int32_t child = step.node->children[step.next++];
            if (!m_nodes.contains(child))
            {
                add(step.node->id, std::format("its child, node {}, doesn't exist", child));
            }
            else if (open.contains(child))
            {
                add(step.node->id, std::format("its child, node {}, is above it", child));
            }
            else if (!done.contains(child))
            {
                enter(child);
            }
        }
    }

    /// @brief Checks one node's own fields.
    void checkNode(const BehaviorNode& node)
    {
        const std::string_view kind = nodeKindName(node.kind);
        switch (childRuleOf(node.kind))
        {
            case ChildRule::None:
                if (!node.children.empty())
                {
                    add(node.id, std::format("{} can't have children", kind));
                }
                break;
            case ChildRule::One:
                if (node.children.size() != 1)
                {
                    add(node.id, std::format("{} needs one child, it has {}", kind, node.children.size()));
                }
                break;
            case ChildRule::Many:
                if (node.children.empty())
                {
                    add(node.id, std::format("{} has no children", kind));
                }
                break;
        }
        switch (node.kind)
        {
            case NodeKind::Action:
                checkFunction(node);
                break;
            case NodeKind::Condition:
                if (!node.function.empty())
                {
                    checkFunction(node);
                }
                else
                {
                    checkComparison(node);
                }
                break;
            case NodeKind::SetValue:
                if (const BlackboardKey* key = keyOf(node))
                {
                    checkValue(node, key->type);
                }
                break;
            case NodeKind::Subtree:
                if (!node.tree.isValid())
                {
                    add(node.id, "subtree names no tree");
                }
                break;
            default:
                break;
        }
    }

    /// @brief An action's or condition's function and arguments.
    void checkFunction(const BehaviorNode& node)
    {
        if (!isIdentifier(node.function))
        {
            add(node.id, node.function.empty() ? std::string{"action names no function"}
                                               : std::format("\"{}\" isn't a function's name", node.function));
        }
        for (const Scripting::ScriptField& argument : node.arguments.fields)
        {
            const std::string_view key = referencedKey(argument.value);
            if (!key.empty() && findKey(m_tree, key) == nullptr)
            {
                add(node.id, std::format("argument {}: there's no key \"{}\"", argument.name, key));
            }
        }
    }

    /// @brief The node's key, reported when it doesn't exist.
    const BlackboardKey* keyOf(const BehaviorNode& node)
    {
        const BlackboardKey* key = findKey(m_tree, node.key);
        if (key == nullptr)
        {
            add(node.id, node.key.empty() ? std::format("{} names no key", nodeKindName(node.kind))
                                          : std::format("there's no key \"{}\"", node.key));
        }
        return key;
    }

    /// @brief Whether the node's value (or the key it names) fits a type.
    void checkValue(const BehaviorNode& node, KeyType type)
    {
        const std::string_view name = c_keyTypeNames[static_cast<std::size_t>(type)];
        if (const std::string_view reference = referencedKey(node.value); !reference.empty())
        {
            const BlackboardKey* other = findKey(m_tree, reference);
            if (other == nullptr)
            {
                add(node.id, std::format("there's no key \"{}\"", reference));
            }
            else if (other->type != type)
            {
                add(node.id, std::format("key \"{}\" isn't a {}", reference, name));
            }
            return;
        }
        if (!valueAs(node.value, type))
        {
            add(node.id, std::format("its value isn't a {}, as key \"{}\" is", name, node.key));
        }
    }

    /// @brief A blackboard comparison.
    void checkComparison(const BehaviorNode& node)
    {
        const BlackboardKey* key = keyOf(node);
        if (key == nullptr || node.compare == Comparison::IsSet || node.compare == Comparison::NotSet)
        {
            return;
        }
        if (node.compare != Comparison::Equal && node.compare != Comparison::NotEqual && key->type != KeyType::Number)
        {
            add(node.id, std::format("{} compares numbers; key \"{}\" is a {}",
                                     c_comparisonNames[static_cast<std::size_t>(node.compare)], key->name,
                                     c_keyTypeNames[static_cast<std::size_t>(key->type)]));
            return;
        }
        checkValue(node, key->type);
    }

    const BehaviorTree& m_tree;
    std::vector<TreeProblem>& m_problems;
    std::unordered_map<std::int32_t, const BehaviorNode*> m_nodes;
};
} // namespace

bool isBehaviorTreePath(std::string_view path) noexcept
{
    const std::string_view extension = c_behaviorTreeExtension;
    return path.size() >= extension.size() &&
           std::ranges::equal(path.substr(path.size() - extension.size()), extension, [](char x, char y)
                              { return std::tolower(static_cast<unsigned char>(x)) == static_cast<int>(y); });
}

std::string_view nodeKindName(NodeKind kind) noexcept
{
    const auto index = static_cast<std::size_t>(kind);
    return index < c_nodeKindNames.size() ? c_nodeKindNames[index] : std::string_view{"?"};
}

Result<NodeKind> nodeKindFromName(std::string_view name)
{
    if (const auto index = indexOf(c_nodeKindNames, name))
    {
        return static_cast<NodeKind>(*index);
    }
    return fail(ErrorCode::InvalidArgument,
                std::format("unknown node kind \"{}\": expected one of {}", name, listed(c_nodeKindNames)));
}

const BehaviorNode* findNode(const BehaviorTree& tree, std::int32_t id) noexcept
{
    const auto found = std::ranges::find(tree.nodes, id, &BehaviorNode::id);
    return found == tree.nodes.end() ? nullptr : &*found;
}

const BlackboardKey* findKey(const BehaviorTree& tree, std::string_view name) noexcept
{
    const auto found = std::ranges::find(tree.keys, name, &BlackboardKey::name);
    return found == tree.keys.end() ? nullptr : &*found;
}

Value emptyValue(KeyType type)
{
    switch (type)
    {
        case KeyType::Bool:
            return Value{false};
        case KeyType::Number:
            return Value{0.0};
        case KeyType::Text:
            return Value{std::string{}};
        case KeyType::Vector:
            return Value{std::vector<double>{}};
        case KeyType::Entity:
            return Value{Scripting::ScriptEntity{}};
    }
    return {};
}

Result<Value> valueAs(const Value& value, KeyType type)
{
    if (std::holds_alternative<std::monostate>(value))
    {
        return emptyValue(type);
    }
    bool fits = false;
    switch (type)
    {
        case KeyType::Bool:
            fits = std::holds_alternative<bool>(value);
            break;
        case KeyType::Number:
            if (const auto* whole = std::get_if<std::int64_t>(&value))
            {
                return Value{static_cast<double>(*whole)};
            }
            fits = std::holds_alternative<double>(value);
            break;
        case KeyType::Text:
            fits = std::holds_alternative<std::string>(value);
            break;
        case KeyType::Vector:
            fits = std::holds_alternative<std::vector<double>>(value);
            break;
        case KeyType::Entity:
            fits = std::holds_alternative<Scripting::ScriptEntity>(value);
            break;
    }
    if (!fits)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("it holds a {}, not a {}", c_keyTypeNames[static_cast<std::size_t>(type)],
                                Scripting::valueKindName(Scripting::kindOf(value))));
    }
    return value;
}

std::string_view referencedKey(const Value& value) noexcept
{
    const auto* text = std::get_if<std::string>(&value);
    return text != nullptr && text->size() > 1 && text->front() == '$' ? std::string_view{*text}.substr(1)
                                                                       : std::string_view{};
}

Result<BehaviorTree> parseBehaviorTree(std::string_view text, std::string_view path)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: line {}: {}", path, parsed.error().source().begin.line,
                                                       parsed.error().description()));
    }
    const toml::table& root = parsed.table();
    if (root["format"].value_or(std::string_view{}) != c_format)
    {
        return fail(ErrorCode::ParseError, std::format("{}: not a behaviour tree (format \"{}\")", path, c_format));
    }
    const std::int64_t version = root["version"].value_or(std::int64_t{0});
    if (version < 1 || version > c_version)
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: version {} isn't one this build reads (1 to {})", path, version, c_version));
    }
    BehaviorTree tree;
    TableReader reader{root, std::string{path}};
    reader.read("root", tree.root);
    for (const std::string_view field : {"key", "node"})
    {
        if (const toml::node* node = root.get(field); node != nullptr && node->as_array() == nullptr)
        {
            reader.refuse(field, "a list of tables");
        }
    }
    if (reader.error())
    {
        return Unexpected<Error>{*reader.error()};
    }
    if (const toml::array* keys = root["key"].as_array())
    {
        if (Result<void> read = readKeys(*keys, path, tree); !read)
        {
            return Unexpected<Error>{read.error()};
        }
    }
    if (const toml::array* nodes = root["node"].as_array())
    {
        if (Result<void> read = readNodes(*nodes, path, tree); !read)
        {
            return Unexpected<Error>{read.error()};
        }
    }
    return tree;
}

std::string behaviorTreeText(const BehaviorTree& tree)
{
    // Written by hand, in a fixed order and only with the fields a kind uses, so files read naturally and diffs stay
    // small.
    std::string text = std::format("# Meow2 behaviour tree: how a character decides what to do.\nformat = \"{}\"\n"
                                   "version = {}\nroot = {}\n",
                                   c_format, c_version, tree.root);
    for (const BlackboardKey& key : tree.keys)
    {
        text += std::format("\n[[key]]\nname = {}\ntype = \"{}\"\n", quoted(key.name),
                            c_keyTypeNames[static_cast<std::size_t>(key.type)]);
        if (key.type != KeyType::Entity && key.value != emptyValue(key.type))
        {
            text += std::format("value = {}\n", valueText(key.value));
        }
    }
    for (const BehaviorNode& node : tree.nodes)
    {
        text += std::format("\n[[node]]\nid = {}\nkind = \"{}\"\n", node.id, nodeKindName(node.kind));
        if (childRuleOf(node.kind) != ChildRule::None || !node.children.empty())
        {
            text += "children = [";
            for (std::size_t i = 0; i < node.children.size(); ++i)
            {
                text += std::format("{}{}", i == 0 ? "" : ", ", node.children[i]);
            }
            text += "]\n";
        }
        const auto value = [&]
        {
            if (!std::holds_alternative<std::monostate>(node.value))
            {
                text += std::format("value = {}\n", valueText(node.value));
            }
        };
        const bool calls =
            node.kind == NodeKind::Action || (node.kind == NodeKind::Condition && !node.function.empty());
        if (calls)
        {
            text += std::format("function = {}\n", quoted(node.function));
            std::vector<Scripting::ScriptField> arguments = node.arguments.fields;
            std::ranges::sort(arguments, {}, &Scripting::ScriptField::name);
            if (!arguments.empty())
            {
                text += "arguments = { ";
                for (std::size_t i = 0; i < arguments.size(); ++i)
                {
                    text += std::format("{}{} = {}", i == 0 ? "" : ", ", quoted(arguments[i].name),
                                        valueText(arguments[i].value));
                }
                text += " }\n";
            }
        }
        else if (node.kind == NodeKind::Condition)
        {
            text += std::format("key = {}\ncompare = \"{}\"\n", quoted(node.key),
                                c_comparisonNames[static_cast<std::size_t>(node.compare)]);
            value();
        }
        switch (node.kind)
        {
            case NodeKind::Condition:
                if (node.once)
                {
                    text += "once = true\n";
                }
                break;
            case NodeKind::Parallel:
                if (node.untilFirst)
                {
                    text += "untilFirst = true\n";
                }
                break;
            case NodeKind::Repeat:
                text += std::format("count = {}\n", node.count);
                break;
            case NodeKind::Wait:
                text += std::format("seconds = {}\n", node.seconds);
                if (node.variation != 0.0F)
                {
                    text += std::format("variation = {}\n", node.variation);
                }
                break;
            case NodeKind::Cooldown:
            case NodeKind::TimeLimit:
                text += std::format("seconds = {}\n", node.seconds);
                break;
            case NodeKind::SetValue:
                text += std::format("key = {}\n", quoted(node.key));
                value();
                break;
            case NodeKind::Subtree:
                if (node.tree.isValid())
                {
                    text += std::format("tree = \"{}\"\n", node.tree.uuid().toString());
                }
                break;
            default:
                break;
        }
        if (!node.comment.empty())
        {
            text += std::format("comment = {}\n", quoted(node.comment));
        }
        if (node.position != std::array<float, 2>{0.0F, 0.0F})
        {
            text += std::format("position = [{}, {}]\n", node.position[0], node.position[1]);
        }
    }
    return text;
}

std::vector<TreeProblem> checkBehaviorTree(const BehaviorTree& tree)
{
    std::vector<TreeProblem> problems;
    TreeChecker{tree, problems}.check();
    return problems;
}
} // namespace Meow2::Ai
