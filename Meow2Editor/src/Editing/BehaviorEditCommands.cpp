/// @file
/// @brief AssetCommands' small edits of a behaviour tree (AssetCommands.h): a node, a link, a key. The graph window
///        and agents use the same ones; what they do to the tree is in BehaviorEdit.h.

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"
#include "Editing/BehaviorEdit.h"
#include "Editing/BehaviorJson.h"

#include <Meow2/Ai/BehaviorTree.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <QJsonArray>
#include <QJsonObject>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A result a change returns when it has nothing to tell but the problems.
const auto c_done = [](const Result<void>& result) -> Result<QJsonObject>
{
    return result ? Result<QJsonObject>{QJsonObject{}} : Unexpected<Error>{result.error()};
};

/// @brief An integer parameter; 0 when missing.
std::int32_t idOf(const QJsonObject& parameters, QStringView name)
{
    return static_cast<std::int32_t>(parameters.value(name).toInteger());
}

/// @brief `[x, y]` as a place in the graph.
Result<std::array<float, 2>> placeOf(const QJsonValue& value)
{
    const QJsonArray list = value.toArray();
    if (list.size() != 2 || !list[0].isDouble() || !list[1].isDouble() || std::abs(list[0].toDouble()) > 1.0e6 ||
        std::abs(list[1].toDouble()) > 1.0e6)
    {
        return fail(ErrorCode::InvalidArgument, "a position is [x, y], each within a million");
    }
    return std::array<float, 2>{static_cast<float>(list[0].toDouble()), static_cast<float>(list[1].toDouble())};
}

/// @brief A list parameter's schema.
QJsonObject listSchema(const QString& description, const QString& item)
{
    QJsonObject schema = propertySchema(u"array"_s, description);
    schema.insert(u"items", QJsonObject{{u"type"_s, item}});
    return schema;
}

/// @brief A node's ID as a parameter.
QJsonObject nodeSchema(const QString& description)
{
    QJsonObject schema = propertySchema(u"integer"_s, description);
    schema.insert(u"minimum", 1);
    schema.insert(u"maximum", std::numeric_limits<std::int32_t>::max());
    return schema;
}
} // namespace

void AssetCommands::registerBehaviorEditCommands()
{
    // Every one takes the tree first, answers `problems`, and is one undo step.
    const auto add = [this](const QString& name, const QString& description, const QString& label,
                            std::initializer_list<SchemaProperty> parameters,
                            std::function<Result<QJsonObject>(const QJsonObject&, Ai::BehaviorTree&)> change)
    {
        QJsonObject schema = objectSchema(parameters);
        QJsonObject properties = schema.value(u"properties").toObject();
        properties.insert(u"behaviorTree", propertySchema(u"string"_s, u"The tree: its asset ID or project path."_s));
        schema.insert(u"properties", properties);
        QJsonArray required = schema.value(u"required").toArray();
        required.prepend(u"behaviorTree"_s);
        schema.insert(u"required", required);
        m_names.push_back(name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(
            {.name = name,
             .description = description + u" Returns `problems`, as behaviorTree.info does. Undoable."_s,
             .parameters = schema},
            [this, label, change = std::move(change)](const QJsonObject& given)
            { return changeBehaviorTree(given, label, [&](Ai::BehaviorTree& tree) { return change(given, tree); }); });
    };
    const QJsonObject kind = []
    {
        QJsonObject schema = propertySchema(u"string"_s, u"What it does (see behaviorTree.set)."_s);
        QJsonArray names;
        for (const std::string_view name : Ai::c_nodeKindNames)
        {
            names.append(QString::fromUtf8(name));
        }
        schema.insert(u"enum", names);
        return schema;
    }();
    // One node read by the file's parser, from its JSON.
    const auto readNode = [this](const QJsonObject& node) -> Result<Ai::BehaviorNode>
    {
        Ai::BehaviorTree one;
        const Result<void> read = readBehaviorTree({{u"nodes"_s, QJsonArray{node}}}, one);
        return read ? Result<Ai::BehaviorNode>{std::move(one.nodes.front())} : Unexpected<Error>{read.error()};
    };
    // The fields a caller may set at once; links and places have their own commands.
    const auto checkOwn = [](const QJsonObject& fields) -> Result<void>
    {
        for (const auto field : {"id"_L1, "children"_L1, "position"_L1})
        {
            if (fields.contains(field))
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("\"{}\" isn't changed here (see connect and moveNodes)", field.data()));
            }
        }
        return {};
    };

    add(u"behaviorTree.addNode"_s,
        u"Adds a node to a behaviour tree, under a parent if given. Without a position it's put beside its parent. "
        u"Also returns its `node` ID."_s,
        u"Add a node"_s,
        {{.name = u"kind"_s, .schema = kind, .required = true},
         {.name = u"parent"_s, .schema = nodeSchema(u"The node it goes under."_s)},
         {.name = u"child"_s, .schema = nodeSchema(u"A node to put under the new one."_s)},
         {.name = u"index"_s,
          .schema = propertySchema(u"integer"_s, u"Its place among the parent's children, 0 the most important; "
                                                 u"by its height in the graph if missing, last without a position."_s)},
         {.name = u"position"_s,
          .schema =
              listSchema(u"[x, y] in the graph: children go to the left of their parent, y down."_s, u"number"_s)},
         {.name = u"fields"_s,
          .schema = propertySchema(u"object"_s,
                                   u"The kind's own fields, as in behaviorTree.set: function, key, seconds, ..."_s)}},
        [readNode, checkOwn](const QJsonObject& given, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            QJsonObject json = given.value(u"fields").toObject();
            if (Result<void> own = checkOwn(json); !own)
            {
                return Unexpected<Error>{own.error()};
            }
            json.insert(u"id", 1);
            json.insert(u"kind", given.value(u"kind"));
            Result<Ai::BehaviorNode> node = readNode(json);
            if (!node)
            {
                return Unexpected<Error>{node.error()};
            }
            const bool placed = given.contains(u"position");
            if (placed)
            {
                const Result<std::array<float, 2>> place = placeOf(given.value(u"position"));
                if (!place)
                {
                    return Unexpected<Error>{place.error()};
                }
                node->position = *place;
            }
            placeBehaviorNodes(tree); // so the new one is compared with where the others are shown
            const std::int32_t id = addBehaviorNode(tree, std::move(*node));
            if (given.contains(u"parent"))
            {
                std::optional<std::size_t> index;
                if (given.contains(u"index") || !placed)
                {
                    const qint64 at = given.value(u"index").toInteger(std::numeric_limits<std::int32_t>::max());
                    index = static_cast<std::size_t>(std::max<qint64>(at, 0));
                }
                if (Result<void> put = connectBehaviorNodes(tree, idOf(given, u"parent"), id, index); !put)
                {
                    return Unexpected<Error>{put.error()};
                }
            }
            if (given.contains(u"child"))
            {
                if (Result<void> put = connectBehaviorNodes(tree, id, idOf(given, u"child")); !put)
                {
                    return Unexpected<Error>{put.error()};
                }
            }
            placeBehaviorNodes(tree);
            return QJsonObject{{u"node"_s, id}};
        });

    add(u"behaviorTree.setNode"_s,
        u"Changes a node's own fields: only those given; null takes one back to its default. A new `kind` keeps the "
        u"comment and the children."_s,
        u"Change a node"_s,
        {{.name = u"node"_s, .schema = nodeSchema(u"The node's ID."_s), .required = true},
         {.name = u"fields"_s,
          .schema =
              propertySchema(u"object"_s, u"As in behaviorTree.set: kind, comment, function, arguments, key, "
                                          u"compare, value, once, untilFirst, seconds, variation, count, tree."_s),
          .required = true}},
        [readNode, checkOwn](const QJsonObject& given, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            const QJsonObject fields = given.value(u"fields").toObject();
            if (Result<void> own = checkOwn(fields); !own)
            {
                return Unexpected<Error>{own.error()};
            }
            const std::int32_t id = idOf(given, u"node");
            const auto node = std::ranges::find(tree.nodes, id, &Ai::BehaviorNode::id);
            if (node == tree.nodes.end())
            {
                return fail(ErrorCode::NotFound, std::format("there's no node {} in the tree", id));
            }
            QJsonObject json = behaviorNodeJson(*node, QString{});
            for (auto field = fields.begin(); field != fields.end(); ++field)
            {
                if (field.value().isNull())
                {
                    json.remove(field.key());
                }
                else
                {
                    json.insert(field.key(), field.value());
                }
            }
            Result<Ai::BehaviorNode> changed = readNode(json);
            if (!changed)
            {
                return Unexpected<Error>{changed.error()};
            }
            *node = std::move(*changed);
            return QJsonObject{};
        });

    add(u"behaviorTree.removeNodes"_s,
        u"Removes nodes. What was under them stays in the tree, under no parent, and doesn't run."_s, u"Remove nodes"_s,
        {{.name = u"nodes"_s, .schema = listSchema(u"Their IDs."_s, u"integer"_s), .required = true}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree)
        {
            std::vector<std::int32_t> nodes;
            for (const QJsonValue& id : given.value(u"nodes").toArray())
            {
                nodes.push_back(static_cast<std::int32_t>(id.toInteger()));
            }
            placeBehaviorNodes(tree); // what loses its parent stays where it was shown
            return c_done(removeBehaviorNodes(tree, nodes));
        });

    add(u"behaviorTree.connect"_s,
        u"Puts a node under another one, or changes its place among the children there. It keeps its other parents: a "
        u"node with several runs on its own in each place."_s,
        u"Connect nodes"_s,
        {{.name = u"parent"_s, .schema = nodeSchema(u"The parent's ID."_s), .required = true},
         {.name = u"child"_s, .schema = nodeSchema(u"The child's ID."_s), .required = true},
         {.name = u"index"_s,
          .schema = propertySchema(u"integer"_s, u"Its place among the children, 0 the most important; by its height "
                                                 u"in the graph if missing."_s)}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree)
        {
            placeBehaviorNodes(tree);
            std::optional<std::size_t> index;
            if (given.contains(u"index"))
            {
                index = static_cast<std::size_t>(std::max<qint64>(given.value(u"index").toInteger(), 0));
            }
            return c_done(connectBehaviorNodes(tree, idOf(given, u"parent"), idOf(given, u"child"), index));
        });

    add(u"behaviorTree.disconnect"_s, u"Takes a node from under another one; it stays in the tree."_s,
        u"Disconnect nodes"_s,
        {{.name = u"parent"_s, .schema = nodeSchema(u"The parent's ID."_s), .required = true},
         {.name = u"child"_s, .schema = nodeSchema(u"The child's ID."_s), .required = true}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree)
        {
            placeBehaviorNodes(tree);
            return c_done(disconnectBehaviorNodes(tree, idOf(given, u"parent"), idOf(given, u"child")));
        });

    add(u"behaviorTree.moveNodes"_s,
        u"Moves nodes in the graph. One moved above a sibling is tried before it, as the graph reads from top to "
        u"bottom."_s,
        u"Move nodes"_s,
        {{.name = u"positions"_s,
          .schema = propertySchema(u"object"_s, u"[x, y] by node ID, as in behaviorTree.info's `positions`."_s),
          .required = true}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            BehaviorPositions positions;
            const QJsonObject places = given.value(u"positions").toObject();
            for (auto entry = places.begin(); entry != places.end(); ++entry)
            {
                bool isId = false;
                const int id = entry.key().toInt(&isId);
                if (!isId)
                {
                    return fail(ErrorCode::InvalidArgument,
                                std::format("\"{}\" isn't a node's ID", entry.key().toStdString()));
                }
                const Result<std::array<float, 2>> place = placeOf(entry.value());
                if (!place)
                {
                    return Unexpected<Error>{place.error()};
                }
                positions.emplace(id, *place);
            }
            placeBehaviorNodes(tree);
            return c_done(moveBehaviorNodes(tree, positions));
        });

    add(u"behaviorTree.arrange"_s, u"Arranges the whole graph neatly; the order of children stays."_s,
        u"Arrange the nodes"_s, {},
        [](const QJsonObject&, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            arrangeBehaviorNodes(tree);
            return QJsonObject{};
        });

    add(u"behaviorTree.setRoot"_s, u"Makes a node the one the tree starts at."_s, u"Set the root"_s,
        {{.name = u"node"_s, .schema = nodeSchema(u"The node's ID."_s), .required = true}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree)
        { return c_done(setBehaviorRoot(tree, idOf(given, u"node"))); });

    QJsonObject type = propertySchema(u"string"_s, u"What it holds; a new type takes the start value back to nothing. "
                                                   u"bool for a new key if missing."_s);
    QJsonArray types;
    for (const std::string_view name : Ai::c_keyTypeNames)
    {
        types.append(QString::fromUtf8(name));
    }
    type.insert(u"enum", types);
    add(u"behaviorTree.setKey"_s,
        u"Changes a key of the blackboard (what characters remember), or adds it. A new name is changed in the nodes "
        u"that use it too."_s,
        u"Change a key"_s,
        {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The key."_s), .required = true},
         {.name = u"newName"_s, .schema = propertySchema(u"string"_s, u"Its new name."_s)},
         {.name = u"type"_s, .schema = type},
         {.name = u"value"_s, .schema = propertySchema({}, u"What it starts with; entities start as none."_s)}},
        [this](const QJsonObject& given, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            const std::string name = given.value(u"name").toString().toStdString();
            const auto key = std::ranges::find(tree.keys, name, &Ai::BlackboardKey::name);
            const bool exists = key != tree.keys.end();
            const std::string newName = given.value(u"newName").toString().toStdString();
            QJsonObject json{{u"name"_s, QString::fromStdString(newName.empty() ? name : newName)},
                             {u"type"_s, given.value(u"type").toString(u"bool"_s)}};
            if (exists && !given.contains(u"type"))
            {
                json.insert(u"type", QString::fromUtf8(Ai::c_keyTypeNames[static_cast<std::size_t>(key->type)]));
            }
            if (given.contains(u"value"))
            {
                json.insert(u"value", given.value(u"value"));
            }
            Ai::BehaviorTree one;
            if (Result<void> read = readBehaviorTree({{u"keys"_s, QJsonArray{json}}}, one); !read)
            {
                return Unexpected<Error>{read.error()};
            }
            Ai::BlackboardKey changed = std::move(one.keys.front());
            if (!exists)
            {
                if (Ai::findKey(tree, changed.name) != nullptr)
                {
                    return fail(ErrorCode::AlreadyExists, std::format("there's a key \"{}\" already", changed.name));
                }
                tree.keys.push_back(std::move(changed));
                return QJsonObject{};
            }
            if (Result<void> renamed = renameBehaviorKey(tree, name, changed.name); !renamed)
            {
                return Unexpected<Error>{renamed.error()};
            }
            if (!given.contains(u"value") && changed.type == key->type)
            {
                changed.value = key->value;
            }
            *key = std::move(changed);
            return QJsonObject{};
        });

    add(u"behaviorTree.removeKey"_s,
        u"Removes a key of the blackboard. Nodes that use it keep its name, and `problems` lists them."_s,
        u"Remove a key"_s,
        {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The key."_s), .required = true}},
        [](const QJsonObject& given, Ai::BehaviorTree& tree) -> Result<QJsonObject>
        {
            const std::string name = given.value(u"name").toString().toStdString();
            if (std::erase_if(tree.keys, [&](const Ai::BlackboardKey& key) { return key.name == name; }) == 0)
            {
                return fail(ErrorCode::NotFound, std::format("there's no key \"{}\"", name));
            }
            return QJsonObject{};
        });
}
} // namespace Meow2::Editor
