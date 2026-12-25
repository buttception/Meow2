/// @file
/// @brief AssetCommands' behaviour tree commands (`behaviorTree.create`, `.info`, `.set`; AssetCommands.h).
///        The small edits are in BehaviorEditCommands.cpp.
///        `behaviorTree.state`, about a playing character, is PlayMode's.

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"
#include "Editing/BehaviorEdit.h"
#include "Editing/BehaviorJson.h"
#include "Project/SceneDocument.h"

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <span>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The fields a key may have.
constexpr std::array<std::string_view, 3> c_keyFields{"name", "type", "value"};

/// @brief The fields a node may have (`treePath` is behaviorTree.info's, ignored so its answer can be sent back).
constexpr std::array<std::string_view, 17> c_nodeFields{
    "id",      "kind",      "children", "function", "arguments", "key",      "compare",    "value",   "once",
    "seconds", "variation", "count",    "tree",     "comment",   "position", "untilFirst", "treePath"};

/// @brief A text as a TOML string: JSON's escapes are TOML's too, but for `\/`, which Qt doesn't write.
std::string tomlText(const QString& text)
{
    const QByteArray list = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact); // ["text"]
    return list.mid(1, list.size() - 2).toStdString();
}

/// @brief A JSON value as TOML. The file's parser then checks trees from commands as it checks files.
Result<std::string> tomlOf(const QJsonValue& value)
{
    switch (value.type())
    {
        case QJsonValue::Bool:
            return value.toBool() ? std::string{"true"} : std::string{"false"};
        case QJsonValue::Double:
        {
            const double number = value.toDouble();
            constexpr double c_exact = 9007199254740992.0; // 2^53: whole numbers a double holds exactly
            return number == std::floor(number) && std::abs(number) < c_exact
                       ? std::format("{}", static_cast<std::int64_t>(number))
                       : std::format("{}", number);
        }
        case QJsonValue::String:
            return tomlText(value.toString());
        case QJsonValue::Array:
        {
            std::string text = "[";
            for (const QJsonValue& entry : value.toArray())
            {
                Result<std::string> item = tomlOf(entry);
                if (!item)
                {
                    return item;
                }
                text += (text.size() == 1 ? "" : ", ") + *item;
            }
            return text + "]";
        }
        case QJsonValue::Object:
        {
            std::string text = "{";
            const QJsonObject object = value.toObject();
            for (auto field = object.begin(); field != object.end(); ++field)
            {
                if (field.value().isNull())
                {
                    continue; // no value: as if it weren't there
                }
                Result<std::string> item = tomlOf(field.value());
                if (!item)
                {
                    return item;
                }
                text += (text.size() == 1 ? " " : ", ") + tomlText(field.key()) + " = " + *item;
            }
            return text + " }";
        }
        case QJsonValue::Null:
        case QJsonValue::Undefined:
            break;
    }
    return fail(ErrorCode::InvalidArgument, "a list can't hold null");
}

/// @brief Refuses a list whose entries aren't objects or have fields this build doesn't know (mostly typing errors,
///        which would otherwise pass unnoticed).
Result<void> checkFields(const QJsonArray& list, std::span<const std::string_view> known, std::string_view what)
{
    for (const QJsonValue& entry : list)
    {
        if (!entry.isObject())
        {
            return fail(ErrorCode::InvalidArgument, std::format("every {} must be an object", what));
        }
        for (const QString& field : entry.toObject().keys())
        {
            if (std::ranges::find(known, field.toStdString()) == known.end())
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("a {} has no field \"{}\"", what, field.toStdString()));
            }
        }
    }
    return {};
}
} // namespace

QJsonValue behaviorValueJson(const Ai::Value& value)
{
    if (const auto* flag = std::get_if<bool>(&value))
    {
        return *flag;
    }
    if (const auto* number = std::get_if<double>(&value))
    {
        return *number;
    }
    if (const auto* whole = std::get_if<std::int64_t>(&value))
    {
        return static_cast<qint64>(*whole);
    }
    if (const auto* text = std::get_if<std::string>(&value))
    {
        return QString::fromStdString(*text);
    }
    if (const auto* numbers = std::get_if<std::vector<double>>(&value))
    {
        QJsonArray list;
        for (const double number : *numbers)
        {
            list.append(number);
        }
        return list;
    }
    return {};
}

QJsonArray behaviorProblemsJson(const Ai::BehaviorTree& tree)
{
    QJsonArray problems;
    for (const Ai::TreeProblem& problem : Ai::checkBehaviorTree(tree))
    {
        problems.append(
            QJsonObject{{u"node"_s, problem.node}, {u"message"_s, QString::fromStdString(problem.message)}});
    }
    return problems;
}

Result<void> AssetCommands::readBehaviorTree(const QJsonObject& parameters, Ai::BehaviorTree& tree)
{
    const QJsonArray keyList = parameters.value(u"keys").toArray();
    QJsonArray nodeList = parameters.value(u"nodes").toArray();
    if (Result<void> checked = checkFields(keyList, c_keyFields, "key"); !checked)
    {
        return checked;
    }
    if (Result<void> checked = checkFields(nodeList, c_nodeFields, "node"); !checked)
    {
        return checked;
    }
    for (QJsonValueRef entry : nodeList)
    {
        QJsonObject node = entry.toObject();
        node.remove(u"treePath");
        if (const QString reference = node.value(u"tree").toString(); !reference.isEmpty())
        {
            const Result<AssetId> id = assetOf(reference, {Ai::c_behaviorTreeExtension.data()});
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            node.insert(u"tree", QString::fromStdString(id->uuid().toString()));
        }
        entry = node;
    }
    std::string text = "format = \"meow2.behaviortree\"\nversion = 1\n";
    for (const auto& [name, value] : {std::pair{"root", parameters.value(u"root")},
                                      std::pair{"key", QJsonValue{keyList}}, std::pair{"node", QJsonValue{nodeList}}})
    {
        if (value.isUndefined() || value.isNull())
        {
            continue;
        }
        const Result<std::string> written = tomlOf(value);
        if (!written)
        {
            return Unexpected<Error>{written.error()};
        }
        text += std::format("{} = {}\n", name, *written);
    }
    Result<Ai::BehaviorTree> read = Ai::parseBehaviorTree(text, "the tree");
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    if (parameters.contains(u"root"))
    {
        tree.root = read->root;
    }
    if (parameters.contains(u"keys"))
    {
        tree.keys = std::move(read->keys);
    }
    if (parameters.contains(u"nodes"))
    {
        tree.nodes = std::move(read->nodes);
    }
    return {};
}

Result<BehaviorTreeFile> AssetCommands::behaviorTreeOf(const QJsonObject& parameters)
{
    const Result<AssetId> id =
        assetOf(parameters.value(u"behaviorTree").toString(), {Ai::c_behaviorTreeExtension.data()});
    const std::optional<Assets::AssetRecord> record = id ? m_deps.assets.find(*id) : std::nullopt;
    if (!record)
    {
        return id ? fail(ErrorCode::NotFound, "no such asset") : Unexpected<Error>{id.error()};
    }
    if (!Ai::isBehaviorTreePath(record->sourcePath))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} isn't a behaviour tree", record->sourcePath));
    }
    const Result<std::string> text = m_deps.assets.files().readText(record->sourcePath);
    Result<Ai::BehaviorTree> tree = text ? Ai::parseBehaviorTree(*text, record->sourcePath)
                                         : Result<Ai::BehaviorTree>{Unexpected<Error>{text.error()}};
    if (!tree)
    {
        return Unexpected<Error>{tree.error()};
    }
    return BehaviorTreeFile{.source = record->sourcePath, .tree = std::move(*tree)};
}

Result<CommandOutcome>
AssetCommands::changeBehaviorTree(const QJsonObject& parameters, const QString& label,
                                  const std::function<Result<QJsonObject>(Ai::BehaviorTree&)>& change)
{
    const Result<BehaviorTreeFile> before = behaviorTreeOf(parameters);
    if (!before)
    {
        return Unexpected<Error>{before.error()};
    }
    Ai::BehaviorTree after = before->tree;
    Result<QJsonObject> result = change(after);
    if (!result)
    {
        return Unexpected<Error>{result.error()};
    }
    result->insert(u"problems", behaviorProblemsJson(after));
    if (after == before->tree)
    {
        return CommandOutcome{.result = *result};
    }
    const auto write = [this, source = before->source](const Ai::BehaviorTree& tree) -> Result<void>
    {
        Result<void> written = m_deps.assets.files().writeText(source, Ai::behaviorTreeText(tree));
        if (written)
        {
            ++m_revision;
        }
        return written;
    };
    if (Result<void> written = write(after); !written)
    {
        return Unexpected<Error>{written.error()};
    }
    const auto apply = [this, write](const Ai::BehaviorTree& tree)
    {
        if (Result<void> written = write(tree); !written)
        {
            MEOW2_LOG_ERROR(m_deps.log, "Behaviour tree not written: {}", written.error());
        }
    };
    const std::string& source = before->source;
    return CommandOutcome{
        .result = *result,
        .undoStep = UndoStep{.label = label + u" in "_s + QString::fromStdString(source.substr(source.find('/') + 1)),
                             .undo = [apply, old = before->tree] { apply(old); },
                             .redo =
                                 [apply, after]
                             {
                                 apply(after);
                             }}};
}

void AssetCommands::registerBehaviorCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };
    const QJsonObject which = propertySchema(u"string"_s, u"The tree: its asset ID or project path."_s);
    const QJsonObject root = propertySchema(u"integer"_s, u"The ID of the node it starts at."_s);
    QJsonObject keys = propertySchema(
        u"array"_s, u"What its characters remember (the blackboard), all of them: {name, type: bool, number, text, "
                    u"vector (a list of numbers) or entity, value: what it starts with (optional)}."_s);
    keys.insert(u"items", QJsonObject{{u"type"_s, u"object"_s}});
    QJsonObject nodes = propertySchema(
        u"array"_s,
        u"Every node: {id (1 or more), kind, children (IDs, most important first), comment, position ([x, y] in the "
        u"graph)} and by kind: selector (runs the first child that doesn't fail), sequence (each in turn), parallel "
        u"(all at once; untilFirst: ends with its first child), invert, succeed, repeat (count, 0 forever), cooldown "
        u"(seconds), timeLimit (seconds), condition (key, compare: isSet, notSet, ==, !=, <, <=, >, >=, value; or "
        u"function and arguments to ask a script; once: only checked on the way in, so it never interrupts), action "
        u"(function of the entity's scripts, arguments), wait (seconds, variation), setValue (key, value), subtree "
        u"(tree: another tree's asset ID or path). In arguments and value, \"$name\" is a key's value."_s);
    nodes.insert(u"items", QJsonObject{{u"type"_s, u"object"_s}});

    add({.name = u"behaviorTree.create"_s,
         .description =
             u"Creates a behaviour tree (.m2tree): how a character decides what to do. Give it to an entity's "
             u"BehaviorTree component; its actions and conditions call functions of the entity's own scripts. "
             u"An action, patrol(dt, args), is called every step and returns \"running\", \"success\" or \"failure\"; "
             u"patrolStart(args) and patrolStop(result) are called around it if they exist. A condition returns true "
             u"or false. Without nodes it starts with an empty selector. Returns its asset ID and `problems`: what "
             u"keeps it from running."_s,
         .parameters = objectSchema(
             {{.name = u"path"_s,
               .schema = propertySchema(u"string"_s, u"Relative to the project folder, ending in .m2tree."_s),
               .required = true},
              {.name = u"root"_s, .schema = root},
              {.name = u"keys"_s, .schema = keys},
              {.name = u"nodes"_s, .schema = nodes}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString path = parameters.value(u"path").toString();
            Result<std::string> source = m_deps.document.virtualPath(path, {Ai::c_behaviorTreeExtension.data()});
            if (!source)
            {
                return Unexpected<Error>{source.error()};
            }
            if (m_deps.assets.files().exists(*source))
            {
                return fail(ErrorCode::AlreadyExists, std::format("'{}' exists already", path.toStdString()));
            }
            Ai::BehaviorTree tree{.root = 1, .nodes = {{.id = 1, .kind = Ai::NodeKind::Selector}}};
            if (Result<void> read = readBehaviorTree(parameters, tree); !read)
            {
                return Unexpected<Error>{read.error()};
            }
            if (Result<void> written = m_deps.assets.files().writeText(*source, Ai::behaviorTreeText(tree)); !written)
            {
                return Unexpected<Error>{written.error()};
            }
            Result<AssetId> id = m_deps.assets.importSource(*source);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            ++m_revision;
            MEOW2_LOG_INFO(m_deps.log, "Created {}", *source);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, QString::fromStdString(id->uuid().toString())},
                                                        {u"path"_s, path},
                                                        {u"problems"_s, behaviorProblemsJson(tree)}}};
        });

    add({.name = u"behaviorTree.info"_s,
         .description = u"A behaviour tree: its root, keys and nodes as behaviorTree.set takes them, and `problems`: "
                        u"what keeps it from running, by node (0: the whole tree). `positions`: where the graph shows "
                        u"each node, by ID (its top left corner; y down), also those that have no position."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"behaviorTree"_s, .schema = which, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<BehaviorTreeFile> found = behaviorTreeOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Ai::BehaviorTree& tree = found->tree;
            Ai::BehaviorTree placed = tree;
            placeBehaviorNodes(placed);
            QJsonObject positions;
            for (const Ai::BehaviorNode& node : placed.nodes)
            {
                positions.insert(QString::number(node.id), QJsonArray{static_cast<double>(node.position[0]),
                                                                      static_cast<double>(node.position[1])});
            }
            QJsonArray keyList;
            for (const Ai::BlackboardKey& key : tree.keys)
            {
                QJsonObject entry{
                    {u"name"_s, QString::fromStdString(key.name)},
                    {u"type"_s, QString::fromUtf8(Ai::c_keyTypeNames[static_cast<std::size_t>(key.type)])}};
                if (key.type != Ai::KeyType::Entity)
                {
                    entry.insert(u"value", behaviorValueJson(key.value));
                }
                keyList.append(entry);
            }
            QJsonArray nodeList;
            for (const Ai::BehaviorNode& node : tree.nodes)
            {
                nodeList.append(behaviorNodeJson(node, node.tree.isValid() ? projectPathOf(node.tree) : QString{}));
            }
            const Result<AssetId> id = m_deps.assets.importSource(found->source);
            return CommandOutcome{
                .result = QJsonObject{{u"id"_s, id ? QString::fromStdString(id->uuid().toString()) : QString{}},
                                      {u"path"_s, id ? projectPathOf(*id) : QString{}},
                                      {u"root"_s, tree.root},
                                      {u"keys"_s, keyList},
                                      {u"nodes"_s, nodeList},
                                      {u"positions"_s, positions},
                                      {u"problems"_s, behaviorProblemsJson(tree)}}};
        });

    add({.name = u"behaviorTree.set"_s,
         .description =
             u"Changes a behaviour tree: only what's given (keys and nodes replace the whole list; read them "
             u"with behaviorTree.info first). For one node or key use the smaller commands (addNode, setNode, connect, "
             u"setKey, ...). A tree that can't run yet is saved too: `problems` says why. "
             u"A playing scene uses the change at once. Undoable."_s,
         .parameters = objectSchema({{.name = u"behaviorTree"_s, .schema = which, .required = true},
                                     {.name = u"root"_s, .schema = root},
                                     {.name = u"keys"_s, .schema = keys},
                                     {.name = u"nodes"_s, .schema = nodes}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            return changeBehaviorTree(parameters, u"Change the behaviour tree"_s,
                                      [&](Ai::BehaviorTree& tree) -> Result<QJsonObject>
                                      {
                                          if (Result<void> read = readBehaviorTree(parameters, tree); !read)
                                          {
                                              return Unexpected<Error>{read.error()};
                                          }
                                          return QJsonObject{};
                                      });
        });
    registerBehaviorEditCommands();
}

QJsonObject behaviorNodeJson(const Ai::BehaviorNode& node, const QString& treePath)
{
    using Ai::NodeKind;
    QJsonObject json{{u"id"_s, node.id}, {u"kind"_s, QString::fromUtf8(Ai::nodeKindName(node.kind))}};
    if (!node.children.empty())
    {
        QJsonArray children;
        for (const std::int32_t child : node.children)
        {
            children.append(child);
        }
        json.insert(u"children", children);
    }
    const bool asksScript = node.kind == NodeKind::Condition && !node.function.empty();
    if (node.kind == NodeKind::Action || asksScript)
    {
        json.insert(u"function", QString::fromStdString(node.function));
        QJsonObject arguments;
        for (const Scripting::ScriptField& argument : node.arguments.fields)
        {
            arguments.insert(QString::fromStdString(argument.name), behaviorValueJson(argument.value));
        }
        if (!arguments.isEmpty())
        {
            json.insert(u"arguments", arguments);
        }
    }
    const bool compares = node.kind == NodeKind::Condition && !asksScript;
    if (compares || node.kind == NodeKind::SetValue)
    {
        json.insert(u"key", QString::fromStdString(node.key));
        if (const QJsonValue value = behaviorValueJson(node.value); !value.isNull())
        {
            json.insert(u"value", value);
        }
    }
    if (compares)
    {
        json.insert(u"compare", QString::fromUtf8(Ai::c_comparisonNames[static_cast<std::size_t>(node.compare)]));
    }
    if (node.kind == NodeKind::Condition && node.once)
    {
        json.insert(u"once", true);
    }
    if (node.kind == NodeKind::Parallel && node.untilFirst)
    {
        json.insert(u"untilFirst", true);
    }
    if (node.kind == NodeKind::Repeat)
    {
        json.insert(u"count", node.count);
    }
    if (node.kind == NodeKind::Wait || node.kind == NodeKind::Cooldown || node.kind == NodeKind::TimeLimit)
    {
        json.insert(u"seconds", static_cast<double>(node.seconds));
    }
    if (node.kind == NodeKind::Wait && node.variation != 0.0F)
    {
        json.insert(u"variation", static_cast<double>(node.variation));
    }
    if (node.kind == NodeKind::Subtree && node.tree.isValid())
    {
        json.insert(u"tree", QString::fromStdString(node.tree.uuid().toString()));
        json.insert(u"treePath", treePath);
    }
    if (!node.comment.empty())
    {
        json.insert(u"comment", QString::fromStdString(node.comment));
    }
    if (node.position != std::array<float, 2>{0.0F, 0.0F})
    {
        json.insert(u"position",
                    QJsonArray{static_cast<double>(node.position[0]), static_cast<double>(node.position[1])});
    }
    return json;
}
} // namespace Meow2::Editor
