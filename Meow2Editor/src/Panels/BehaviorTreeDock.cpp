/// @file
/// @brief BehaviorTreeDock (BehaviorTreeDock.h).

#include "Panels/BehaviorTreeDock.h"

#include "Editing/BehaviorEdit.h"
#include "EditorTheme.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>
#include <tuple>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr qint64 c_stateMilliseconds = 50; ///< Between two questions about the character: 20 a second look live.
constexpr int c_historyLines = 10;         ///< Of the character's latest events.
constexpr int c_nameColumn = 0;
constexpr int c_typeColumn = 1;
constexpr int c_startColumn = 2;
constexpr int c_nowColumn = 3;

/// @brief An engine name as Qt text.
QString textOf(std::string_view name)
{
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

/// @brief A kind's name for people: "timeLimit" is "Time limit".
QString kindTitle(const QString& kind)
{
    QString title;
    for (const QChar letter : kind)
    {
        title += title.isEmpty() ? QString(letter.toUpper())
                                 : (letter.isUpper() ? u' ' + QString(letter.toLower()) : QString(letter));
    }
    return title;
}

/// @brief A status by its name in commands.
Ai::NodeStatus statusOf(const QString& name)
{
    for (const Ai::NodeStatus status :
         {Ai::NodeStatus::Running, Ai::NodeStatus::Success, Ai::NodeStatus::Failure, Ai::NodeStatus::Interrupted})
    {
        if (name == textOf(Ai::nodeStatusName(status)))
        {
            return status;
        }
    }
    return Ai::NodeStatus::Inactive;
}

/// @brief A value to read, not to edit: an unset vector ([] in files) or entity is "none".
QString shownValue(const QJsonValue& value)
{
    const bool none = value.isNull() || (value.isArray() && value.toArray().isEmpty());
    return none ? u"none"_s : behaviorValueText(value);
}

/// @brief What a node is called in the graph, and the line under it.
std::pair<QString, QString> describe(const QJsonObject& node, Ai::NodeKind kind)
{
    const QString name = kindTitle(node.value(u"kind").toString());
    const QString function = node.value(u"function").toString();
    const QString value = shownValue(node.value(u"value"));
    const auto seconds = [&](QStringView field)
    {
        return QString::number(node.value(field).toDouble(), 'g', 4) + u" s"_s;
    };
    QStringList arguments;
    const QJsonObject given = node.value(u"arguments").toObject();
    for (auto entry = given.begin(); entry != given.end(); ++entry)
    {
        arguments.append(entry.key() + u" = "_s + behaviorValueText(entry.value()));
    }
    const QString once = node.value(u"once").toBool() ? u", once"_s : QString{};
    switch (kind)
    {
        case Ai::NodeKind::Selector:
            return {name, u"the first that works"_s};
        case Ai::NodeKind::Sequence:
            return {name, u"one after another"_s};
        case Ai::NodeKind::Parallel:
            return {name, node.value(u"untilFirst").toBool() ? u"all at once, until one ends"_s : u"all at once"_s};
        case Ai::NodeKind::Invert:
            return {name, u"success is failure"_s};
        case Ai::NodeKind::Succeed:
            return {name, u"failure is success"_s};
        case Ai::NodeKind::Repeat:
        {
            const int count = node.value(u"count").toInt();
            return {name, count == 0 ? u"forever"_s : u"%1 times"_s.arg(count)};
        }
        case Ai::NodeKind::Cooldown:
        case Ai::NodeKind::TimeLimit:
            return {name, seconds(u"seconds")};
        case Ai::NodeKind::Wait:
            return {name,
                    seconds(u"seconds") + (node.contains(u"variation") ? u" ± "_s + seconds(u"variation") : QString{})};
        case Ai::NodeKind::Condition:
        {
            if (!function.isEmpty())
            {
                return {function + u"?"_s,
                        arguments.isEmpty() ? u"condition"_s + once : arguments.join(u", "_s) + once};
            }
            const QString compare = node.value(u"compare").toString();
            const bool alone = compare == u"isSet" || compare == u"notSet";
            const QString key = node.value(u"key").toString();
            return {key.isEmpty() ? name
                                  : key + (alone ? (compare == u"isSet" ? u" is set"_s : u" isn't set"_s)
                                                 : u" "_s + compare + u" "_s + value),
                    u"condition"_s + once};
        }
        case Ai::NodeKind::Action:
            return {function.isEmpty() ? name : function, arguments.isEmpty() ? u"action"_s : arguments.join(u", "_s)};
        case Ai::NodeKind::SetValue:
            return {node.value(u"key").toString() + u" = "_s + value, u"set value"_s};
        case Ai::NodeKind::Subtree:
        {
            const QString file = node.value(u"treePath").toString().section(u'/', -1);
            return {file.isEmpty() ? name : file.section(u'.', 0, 0), u"sub-tree"_s};
        }
    }
    return {name, {}};
}

/// @brief A table whose cells are edited in place, as high as a few rows.
QTableWidget* makeTable(const QString& name, const QStringList& columns, QWidget* parent)
{
    auto* table = new QTableWidget(0, static_cast<int>(columns.size()), parent);
    table->setObjectName(name);
    table->setHorizontalHeaderLabels(columns);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setMinimumHeight(110);
    return table;
}

/// @brief Writes a cell in place, making it if needed: an item that's telling the table it changed must live on.
QTableWidgetItem* setCell(QTableWidget& table, int row, int column, const QString& text)
{
    QTableWidgetItem* item = table.item(row, column);
    if (item == nullptr)
    {
        item = new QTableWidgetItem;
        table.setItem(row, column, item);
    }
    item->setText(text);
    return item;
}

/// @brief A cell's text; "" without one.
QString cellText(const QTableWidget& table, int row, int column)
{
    const QTableWidgetItem* item = table.item(row, column);
    return item != nullptr ? item->text().trimmed() : QString{};
}

/// @brief A small heading in the panel.
QLabel* heading(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}
} // namespace

QString behaviorValueText(const QJsonValue& value)
{
    if (value.isNull() || value.isUndefined())
    {
        return {};
    }
    const auto json = [](const QJsonValue& inner)
    {
        const QByteArray list = QJsonDocument(QJsonArray{inner}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(list.mid(1, list.size() - 2)); // without the list's brackets
    };
    if (value.isString())
    {
        const QString text = value.toString();
        return behaviorValueOf(text) == value ? text : json(value);
    }
    if (value.isArray() && value.toArray().size() > 1)
    {
        QStringList parts;
        for (const QJsonValue& part : value.toArray())
        {
            parts.append(json(part));
        }
        return parts.join(u", "_s);
    }
    return json(value);
}

QJsonValue behaviorValueOf(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
    {
        return QJsonValue::Null;
    }
    // JSON's own reading of it, as a list: "1, 2" is a list of two without brackets.
    const QJsonDocument read = QJsonDocument::fromJson((u"["_s + trimmed + u"]"_s).toUtf8());
    if (!read.isArray() || read.array().isEmpty())
    {
        return trimmed;
    }
    return read.array().size() == 1 ? read.array().first() : QJsonValue(read.array());
}

BehaviorTreeDock::BehaviorTreeDock(EditorCommandRegistry& commands, QString tree,
                                   std::function<std::uint64_t()> revision, Log::Logger& log, QWidget* parent)
    : QDockWidget(tree.section(u'/', -1), parent)
    , m_commands(commands)
    , m_tree(std::move(tree))
    , m_revision(std::move(revision))
    , m_log(log)
{
    setObjectName(u"BehaviorTree:"_s + m_tree);
    setAttribute(Qt::WA_DeleteOnClose);
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);

    auto* bar = new QHBoxLayout();
    auto* add = new QPushButton(u"Add node"_s, content);
    add->setObjectName(u"AddNode"_s);
    add->setToolTip(u"Adds a node, under the selected one if it takes another child"_s);
    auto* arrange = new QPushButton(u"Arrange"_s, content);
    arrange->setObjectName(u"Arrange"_s);
    arrange->setToolTip(u"Arranges the whole graph neatly"_s);
    auto* frame = new QPushButton(u"Frame"_s, content);
    frame->setObjectName(u"Frame"_s);
    frame->setToolTip(u"Shows the selected nodes, or the whole graph (F)"_s);
    m_characterBox = new QComboBox(content);
    m_characterBox->setObjectName(u"Character"_s);
    m_characterBox->setMinimumWidth(180);
    m_characterBox->setToolTip(u"Whose branches light up while the scene plays"_s);
    bar->addWidget(add);
    bar->addWidget(arrange);
    bar->addWidget(frame);
    bar->addStretch(1);
    bar->addWidget(new QLabel(u"Character"_s, content));
    bar->addWidget(m_characterBox);
    layout->addLayout(bar);

    auto* splitter = new QSplitter(Qt::Horizontal, content);
    m_graph = new BehaviorGraphView(
        {.move =
             [this](const std::map<int, QPointF>& places)
         {
             QJsonObject positions;
             for (const auto& [id, place] : places)
             {
                 positions.insert(QString::number(id), QJsonArray{place.x(), place.y()});
             }
             run(u"behaviorTree.moveNodes"_s, {{u"positions"_s, positions}});
         },
         .connect = [this](int above, int below)
         { run(u"behaviorTree.connect"_s, {{u"parent"_s, above}, {u"child"_s, below}}); },
         .disconnect = [this](int above, int below)
         { run(u"behaviorTree.disconnect"_s, {{u"parent"_s, above}, {u"child"_s, below}}); },
         .remove =
             [this](const std::vector<int>& nodes)
         {
             QJsonArray ids;
             std::ranges::copy(nodes, std::back_inserter(ids));
             run(u"behaviorTree.removeNodes"_s, {{u"nodes"_s, ids}});
         },
         .menu = [this](QPoint at, QPointF place, BehaviorLink from) { showMenu(at, place, from); },
         .open =
             [this](int node)
         {
             const QString path = nodeJson(node).value(u"treePath").toString();
             if (!path.isEmpty())
             {
                 run(u"asset.open"_s, {{u"path"_s, path}});
             }
         },
         .select =
             [this]
         {
             if (m_argumentsTyped)
             {
                 applyArguments(); // clicking another node ends the typing: it's still for the old one
             }
             showNode();
         }},
        splitter);
    splitter->addWidget(m_graph);
    splitter->addWidget(makePanel());
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({860, 320});
    layout->addWidget(splitter, 1);
    m_message = new QLabel(content);
    m_message->setObjectName(u"Message"_s);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);
    setWidget(content);

    connect(add, &QPushButton::clicked, this,
            [this, add] { showMenu(add->mapToGlobal(QPoint(0, add->height())), std::nullopt, {0, 0}); });
    connect(arrange, &QPushButton::clicked, this,
            [this]
            {
                run(u"behaviorTree.arrange"_s, {});
                m_graph->select({});
                m_graph->frame();
            });
    connect(frame, &QPushButton::clicked, this, [this] { m_graph->frame(); });
    connect(m_characterBox, &QComboBox::activated, this,
            [this](int index)
            {
                const QString id = m_characterBox->itemData(index).toString();
                if (id.isEmpty())
                {
                    return;
                }
                m_character = id;
                if (const Result<QJsonValue> set = m_commands.execute(u"selection.set"_s, {{u"ids"_s, QJsonArray{id}}});
                    !set)
                {
                    MEOW2_LOG_WARN(m_log, "selection.set: {}", set.error());
                }
                refresh(true);
            });
    refresh(true);
}

QWidget* BehaviorTreeDock::makePanel()
{
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumWidth(260);
    auto* panel = new QWidget(scroll);
    auto* layout = new QVBoxLayout(panel);
    layout->addWidget(heading(u"Node"_s, panel));
    m_nodeHint = new QLabel(u"Select a node to change it."_s, panel);
    m_nodeHint->setWordWrap(true);
    layout->addWidget(m_nodeHint);
    m_nodePanel = new QWidget(panel);
    m_form = new QFormLayout(m_nodePanel);
    m_form->setContentsMargins(0, 0, 0, 0);

    m_kind = new QComboBox(m_nodePanel);
    m_kind->setObjectName(u"Kind"_s);
    for (const std::string_view kind : Ai::c_nodeKindNames)
    {
        m_kind->addItem(kindTitle(textOf(kind)), textOf(kind));
    }
    m_form->addRow(u"Kind"_s, m_kind);
    const auto line = [this](const QString& name, const QString& label, const QString& hint)
    {
        auto* edit = new QLineEdit(m_nodePanel);
        edit->setObjectName(name);
        edit->setPlaceholderText(hint);
        m_form->addRow(label, edit);
        return edit;
    };
    m_function = line(u"Function"_s, u"Function"_s, u"of the entity's scripts"_s);
    m_arguments = makeTable(u"Arguments"_s, {u"Argument"_s, u"Value"_s}, m_nodePanel);
    m_arguments->setToolTip(u"What the function is given. $name is a key's value; an empty name removes the row."_s);
    m_form->addRow(m_arguments);
    m_key = new QComboBox(m_nodePanel);
    m_key->setObjectName(u"Key"_s);
    m_form->addRow(u"Key"_s, m_key);
    m_compare = new QComboBox(m_nodePanel);
    m_compare->setObjectName(u"Compare"_s);
    for (const std::string_view name : Ai::c_comparisonNames)
    {
        m_compare->addItem(name == "isSet"    ? u"is set"_s
                           : name == "notSet" ? u"isn't set"_s
                                              : textOf(name),
                           textOf(name));
    }
    m_form->addRow(u"Compare"_s, m_compare);
    m_value = line(u"Value"_s, u"Value"_s, u"true, 2.5, text, or $key"_s);
    m_once = new QCheckBox(u"Only on the way in (never interrupts)"_s, m_nodePanel);
    m_once->setObjectName(u"Once"_s);
    m_form->addRow(m_once);
    m_untilFirst = new QCheckBox(u"Ends with its first child"_s, m_nodePanel);
    m_untilFirst->setObjectName(u"UntilFirst"_s);
    m_form->addRow(m_untilFirst);
    const auto seconds = [this](const QString& name, const QString& label)
    {
        auto* box = new QDoubleSpinBox(m_nodePanel);
        box->setObjectName(name);
        box->setRange(0.0, 86400.0);
        box->setDecimals(2);
        box->setSingleStep(0.1);
        box->setSuffix(u" s"_s);
        m_form->addRow(label, box);
        return box;
    };
    m_seconds = seconds(u"Seconds"_s, u"Time"_s);
    m_variation = seconds(u"Variation"_s, u"Give or take"_s);
    m_count = new QSpinBox(m_nodePanel);
    m_count->setObjectName(u"Count"_s);
    m_count->setRange(0, 1000000);
    m_count->setSpecialValueText(u"forever"_s);
    m_form->addRow(u"Times"_s, m_count);
    m_subtree = new QComboBox(m_nodePanel);
    m_subtree->setObjectName(u"Subtree"_s);
    m_form->addRow(u"Tree"_s, m_subtree);
    m_comment = line(u"Comment"_s, u"Comment"_s, u"shown above the node"_s);
    layout->addWidget(m_nodePanel);

    layout->addWidget(heading(u"Blackboard"_s, panel));
    m_keys = makeTable(u"Keys"_s, {u"Name"_s, u"Type"_s, u"Starts as"_s, u"Now"_s}, panel);
    layout->addWidget(m_keys, 1);
    auto* keyButtons = new QHBoxLayout();
    auto* addKey = new QPushButton(u"Add key"_s, panel);
    addKey->setObjectName(u"AddKey"_s);
    auto* removeKey = new QPushButton(u"Remove key"_s, panel);
    removeKey->setObjectName(u"RemoveKey"_s);
    keyButtons->addWidget(addKey);
    keyButtons->addWidget(removeKey);
    keyButtons->addStretch(1);
    layout->addLayout(keyButtons);

    layout->addWidget(heading(u"Problems"_s, panel));
    m_problems = new QListWidget(panel);
    m_problems->setObjectName(u"Problems"_s);
    m_problems->setWordWrap(true);
    m_problems->setMinimumHeight(60);
    m_problems->setMaximumHeight(110);
    layout->addWidget(m_problems);
    m_history = new QLabel(panel);
    m_history->setObjectName(u"History"_s);
    m_history->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_history->hide();
    layout->addWidget(m_history);
    scroll->setWidget(panel);

    connect(m_kind, &QComboBox::activated, this, [this] { setField(u"kind"_s, m_kind->currentData().toString()); });
    connect(m_compare, &QComboBox::activated, this,
            [this] { setField(u"compare"_s, m_compare->currentData().toString()); });
    connect(m_key, &QComboBox::activated, this, [this] { setField(u"key"_s, m_key->currentText()); });
    connect(m_subtree, &QComboBox::activated, this, [this] { setField(u"tree"_s, m_subtree->currentText()); });
    for (const auto& [edit, field] : {std::pair{m_function, u"function"_s}, std::pair{m_comment, u"comment"_s}})
    {
        connect(edit, &QLineEdit::editingFinished, this,
                [this, edit, field]
                {
                    const QString text = edit->text();
                    setField(field, text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text));
                });
    }
    connect(m_value, &QLineEdit::editingFinished, this,
            [this]
            {
                // A text key takes what's typed as text: 5 is "5" there.
                QJsonValue value = behaviorValueOf(m_value->text());
                for (const QJsonValue& key : m_info.value(u"keys").toArray())
                {
                    if (key[u"name"] == m_key->currentText() && key[u"type"] == u"text"_s && !value.isNull() &&
                        !value.isString())
                    {
                        value = m_value->text();
                    }
                }
                setField(u"value"_s, value);
            });
    for (const auto& [box, field] : {std::pair{m_once, u"once"_s}, std::pair{m_untilFirst, u"untilFirst"_s}})
    {
        connect(box, &QCheckBox::clicked, this, [this, field](bool on) { setField(field, on); });
    }
    for (const auto& [box, field] : {std::pair{m_seconds, u"seconds"_s}, std::pair{m_variation, u"variation"_s}})
    {
        connect(box, &QDoubleSpinBox::editingFinished, this, [this, box, field] { setField(field, box->value()); });
    }
    connect(m_count, &QSpinBox::editingFinished, this, [this] { setField(u"count"_s, m_count->value()); });
    connect(m_arguments, &QTableWidget::itemChanged, this, [this] { m_argumentsTyped = true; });
    // Queued: these fill the table again, which must wait until the cell being typed in is done with it.
    connect(m_arguments, &QTableWidget::itemChanged, this, [this] { applyArguments(); }, Qt::QueuedConnection);
    connect(m_keys, &QTableWidget::itemChanged, this, [this] { applyKeys(); }, Qt::QueuedConnection);
    connect(addKey, &QPushButton::clicked, this,
            [this]
            {
                const QJsonArray keys = m_info.value(u"keys").toArray();
                QString name;
                for (int number = 1; name.isEmpty(); ++number)
                {
                    const QString candidate = u"key%1"_s.arg(number);
                    if (std::ranges::none_of(keys, [&](const QJsonValue& key) { return key[u"name"] == candidate; }))
                    {
                        name = candidate;
                    }
                }
                run(u"behaviorTree.setKey"_s, {{u"name"_s, name}, {u"type"_s, u"bool"_s}});
                m_keys->setCurrentCell(m_keys->rowCount() - 1, c_nameColumn);
            });
    connect(removeKey, &QPushButton::clicked, this,
            [this]
            {
                const QJsonValue key = m_info.value(u"keys").toArray().at(m_keys->currentRow());
                if (m_keys->currentRow() >= 0 && key.isObject())
                {
                    run(u"behaviorTree.removeKey"_s, {{u"name"_s, key[u"name"]}});
                }
            });
    connect(m_problems, &QListWidget::itemClicked, this,
            [this](const QListWidgetItem* item)
            {
                if (const int node = item->data(Qt::UserRole).toInt(); node != 0)
                {
                    m_graph->select({node});
                    m_graph->frame();
                }
            });
    return scroll;
}

void BehaviorTreeDock::refresh(bool force)
{
    const std::uint64_t now = m_revision ? m_revision() : 0;
    if (now != m_shownRevision)
    {
        m_shownRevision = now;
        load();
    }
    if (force || !m_sinceState.isValid() || m_sinceState.elapsed() >= c_stateMilliseconds)
    {
        m_sinceState.start();
        showCharacter();
    }
}

QJsonObject BehaviorTreeDock::nodeJson(int id) const
{
    for (const QJsonValue& node : m_info.value(u"nodes").toArray())
    {
        if (node[u"id"].toInt() == id)
        {
            return node.toObject();
        }
    }
    return {};
}

void BehaviorTreeDock::load()
{
    const Result<QJsonValue> info = m_commands.execute(u"behaviorTree.info"_s, {{u"behaviorTree"_s, m_tree}});
    if (!info)
    {
        // Edited by hand into something unreadable, or gone: the last good graph stays, with the reason.
        m_message->setText(QString::fromStdString(info.error().message));
        m_message->show();
        return;
    }
    m_info = info->toObject();
    m_message->hide();

    std::map<int, QString> problems;
    m_problems->clear();
    for (const QJsonValue& problem : m_info.value(u"problems").toArray())
    {
        const int node = problem[u"node"].toInt();
        const QString message = problem[u"message"].toString();
        problems.try_emplace(node, message);
        auto* item = new QListWidgetItem(node == 0 ? message : u"Node %1: %2"_s.arg(node).arg(message), m_problems);
        item->setData(Qt::UserRole, node);
    }
    if (problems.empty())
    {
        auto* none = new QListWidgetItem(u"None: the tree can run"_s, m_problems);
        none->setFlags(Qt::NoItemFlags);
    }

    std::map<int, BehaviorGraphNode> nodes;
    std::vector<int> order;
    const int root = m_info.value(u"root").toInt();
    const QJsonObject positions = m_info.value(u"positions").toObject();
    for (const QJsonValue& entry : m_info.value(u"nodes").toArray())
    {
        const QJsonObject json = entry.toObject();
        BehaviorGraphNode node;
        node.id = json.value(u"id").toInt();
        const Result<Ai::NodeKind> kind = Ai::nodeKindFromName(json.value(u"kind").toString().toStdString());
        node.kind = kind ? *kind : Ai::NodeKind::Selector;
        std::tie(node.title, node.detail) = describe(json, node.kind);
        node.comment = json.value(u"comment").toString();
        const QJsonArray place = positions.value(QString::number(node.id)).toArray();
        node.position = {place.at(0).toDouble(), place.at(1).toDouble()};
        for (const QJsonValue& child : json.value(u"children").toArray())
        {
            node.children.push_back(child.toInt());
        }
        if (const auto problem = problems.find(node.id); problem != problems.end())
        {
            node.problem = problem->second;
        }
        node.root = node.id == root;
        node.runs = false;
        order.push_back(node.id);
        nodes.emplace(node.id, std::move(node));
    }
    for (std::vector<int> open{root}; !open.empty();)
    {
        const auto node = nodes.find(open.back());
        open.pop_back();
        if (node != nodes.end() && !std::exchange(node->second.runs, true))
        {
            open.insert(open.end(), node->second.children.begin(), node->second.children.end());
        }
    }
    std::vector<BehaviorGraphNode> shown;
    shown.reserve(order.size());
    for (const int id : order)
    {
        shown.push_back(std::move(nodes.at(id)));
    }
    m_graph->setNodes(std::move(shown));
    showKeys();
    showNode();
}

void BehaviorTreeDock::showNode()
{
    const std::set<int>& selection = m_graph->selection();
    const QJsonObject node = selection.size() == 1 ? nodeJson(*selection.begin()) : QJsonObject{};
    m_node = node.value(u"id").toInt();
    m_nodePanel->setVisible(m_node != 0);
    m_nodeHint->setVisible(m_node == 0);
    m_nodeHint->setText(selection.size() > 1 ? u"%1 nodes selected."_s.arg(selection.size())
                                             : u"Select a node to change it."_s);
    if (m_node == 0)
    {
        return;
    }
    m_loading = true;
    const QString kind = node.value(u"kind").toString();
    const bool condition = kind == u"condition";
    const bool script = kind == u"action" || (condition && node.contains(u"function"));
    const bool compares = condition && !script;
    const bool writes = kind == u"setValue";
    const QString compare = node.value(u"compare").toString();
    const std::pair<QWidget*, bool> rows[] = {
        {m_function, script || condition},
        {m_arguments, script},
        {m_key, compares || writes},
        {m_compare, compares},
        {m_value, writes || (compares && compare != u"isSet" && compare != u"notSet")},
        {m_once, condition},
        {m_untilFirst, kind == u"parallel"},
        {m_seconds, kind == u"wait" || kind == u"cooldown" || kind == u"timeLimit"},
        {m_variation, kind == u"wait"},
        {m_count, kind == u"repeat"},
        {m_subtree, kind == u"subtree"}};
    for (const auto& [widget, visible] : rows)
    {
        m_form->setRowVisible(widget, visible);
    }
    m_kind->setCurrentIndex(m_kind->findData(kind));
    m_function->setText(node.value(u"function").toString());
    m_function->setPlaceholderText(condition ? u"empty: compares a key"_s : u"of the entity's scripts"_s);
    m_comment->setText(node.value(u"comment").toString());

    const QSignalBlocker quiet(m_arguments);
    m_argumentsTyped = false; // filled from the tree again
    const QJsonObject arguments = node.value(u"arguments").toObject();
    m_arguments->setRowCount(static_cast<int>(arguments.size()) + 1);
    int row = 0;
    for (auto entry = arguments.begin(); entry != arguments.end(); ++entry, ++row)
    {
        setCell(*m_arguments, row, 0, entry.key());
        setCell(*m_arguments, row, 1, behaviorValueText(entry.value()));
    }
    setCell(*m_arguments, row, 0, {}); // type here to add one
    setCell(*m_arguments, row, 1, {});

    m_key->clear();
    for (const QJsonValue& key : m_info.value(u"keys").toArray())
    {
        m_key->addItem(key[u"name"].toString());
    }
    const QString key = node.value(u"key").toString();
    if (m_key->findText(key) < 0 && !key.isEmpty())
    {
        m_key->addItem(key); // one that's gone: still shown, and listed as a problem
    }
    m_key->setCurrentIndex(m_key->findText(key));
    m_compare->setCurrentIndex(m_compare->findData(compare));
    m_value->setText(behaviorValueText(node.value(u"value")));
    m_once->setChecked(node.value(u"once").toBool());
    m_untilFirst->setChecked(node.value(u"untilFirst").toBool());
    m_seconds->setValue(node.value(u"seconds").toDouble());
    m_variation->setValue(node.value(u"variation").toDouble());
    m_count->setValue(node.value(u"count").toInt());
    if (kind == u"subtree")
    {
        m_subtree->clear();
        const Result<QJsonValue> assets = m_commands.execute(u"asset.list"_s);
        for (const QJsonValue& path : assets ? (*assets)[u"behaviorTrees"].toArray() : QJsonArray{})
        {
            if (path.toString() != m_tree) // a tree in itself never ends
            {
                m_subtree->addItem(path.toString());
            }
        }
        m_subtree->setCurrentIndex(m_subtree->findText(node.value(u"treePath").toString()));
    }
    m_loading = false;
}

void BehaviorTreeDock::showKeys()
{
    const QSignalBlocker quiet(m_keys);
    const QJsonArray keys = m_info.value(u"keys").toArray();
    m_keys->setRowCount(static_cast<int>(keys.size()));
    for (int row = 0; row < m_keys->rowCount(); ++row)
    {
        const QJsonValue key = keys.at(row);
        setCell(*m_keys, row, c_nameColumn, key[u"name"].toString());
        auto* type = qobject_cast<QComboBox*>(m_keys->cellWidget(row, c_typeColumn));
        if (type == nullptr)
        {
            type = new QComboBox(m_keys);
            for (const std::string_view name : Ai::c_keyTypeNames)
            {
                type->addItem(textOf(name));
            }
            m_keys->setCellWidget(row, c_typeColumn, type);
            connect(type, &QComboBox::activated, this,
                    [this, row, type]
                    {
                        const QJsonValue changed = m_info.value(u"keys").toArray().at(row);
                        if (changed[u"type"] != type->currentText())
                        {
                            run(u"behaviorTree.setKey"_s,
                                {{u"name"_s, changed[u"name"]}, {u"type"_s, type->currentText()}});
                        }
                    });
        }
        type->setCurrentText(key[u"type"].toString());
        QTableWidgetItem* start = setCell(*m_keys, row, c_startColumn, behaviorValueText(key[u"value"]));
        const bool entity = key[u"type"] == u"entity"_s; // files can't name one
        start->setFlags(entity ? Qt::ItemIsSelectable : Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
        setCell(*m_keys, row, c_nowColumn, {})->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    }
}

void BehaviorTreeDock::showCharacter()
{
    const QString id = m_info.value(u"id").toString();
    const Result<QJsonValue> listed = id.isEmpty()
                                          ? Result<QJsonValue>{QJsonObject{}}
                                          : m_commands.execute(u"behaviorTree.characters"_s, {{u"behaviorTree"_s, id}});
    const QJsonArray characters = listed ? (*listed)[u"characters"].toArray() : QJsonArray{};
    const auto plays = [&](const QString& entity)
    {
        return std::ranges::any_of(characters, [&](const QJsonValue& one) { return one[u"id"] == entity; });
    };
    if (characters.isEmpty())
    {
        m_character.clear();
    }
    else
    {
        // The selected entity if it runs this tree; else whoever was shown, else the first.
        const Result<QJsonValue> selected = m_commands.execute(u"selection.get"_s);
        const QJsonArray ids = selected ? (*selected)[u"ids"].toArray() : QJsonArray{};
        const auto chosen = std::ranges::find_if(ids, [&](const QJsonValue& one) { return plays(one.toString()); });
        if (chosen != ids.end())
        {
            m_character = chosen->toString();
        }
        else if (!plays(m_character))
        {
            m_character = characters.first()[u"id"].toString();
        }
    }
    if (characters != m_characters || m_characterBox->count() == 0)
    {
        m_characters = characters;
        m_characterBox->clear();
        for (const QJsonValue& one : characters)
        {
            const QString name = one[u"name"].toString();
            m_characterBox->addItem(name.isEmpty() ? one[u"id"].toString() : name, one[u"id"].toString());
        }
        if (characters.isEmpty())
        {
            m_characterBox->addItem(u"none playing"_s);
        }
        m_characterBox->setEnabled(!characters.isEmpty());
    }
    if (!m_characterBox->view()->isVisible()) // not under the user's mouse
    {
        m_characterBox->setCurrentIndex(std::max(0, m_characterBox->findData(m_character)));
    }

    const Result<QJsonValue> answer = m_character.isEmpty()
                                          ? Result<QJsonValue>{QJsonObject{}}
                                          : m_commands.execute(u"behaviorTree.state"_s, {{u"id"_s, m_character}});
    const QJsonObject state = answer ? answer->toObject() : QJsonObject{};
    m_history->setVisible(!state.isEmpty());
    const QSignalBlocker quiet(m_keys);
    const QJsonObject blackboard = state.value(u"blackboard").toObject();
    for (int row = 0; row < m_keys->rowCount(); ++row)
    {
        if (QTableWidgetItem* now = m_keys->item(row, c_nowColumn))
        {
            const QJsonValue value = blackboard.value(cellText(*m_keys, row, c_nameColumn));
            now->setText(value.isUndefined() ? QString{} : shownValue(value)); // not playing: nothing
        }
    }
    if (state.isEmpty())
    {
        m_graph->setState(std::nullopt);
        return;
    }

    // A node used in several places runs in each on its own: the graph shows the one that runs, else the latest.
    BehaviorGraphState shown{.now = state.value(u"seconds").toDouble()};
    const auto merge = [](auto& states, const auto& at, const BehaviorBranchState& one)
    {
        const auto [known, isNew] = states.try_emplace(at, one);
        const auto rank = [](const BehaviorBranchState& branch)
        {
            return std::tuple{branch.status == Ai::NodeStatus::Running, branch.status != Ai::NodeStatus::Inactive,
                              branch.time};
        };
        if (!isNew && rank(known->second) < rank(one))
        {
            known->second = one;
        }
    };
    const QJsonArray nodes = state.value(u"nodes").toArray();
    const auto branchOf = [](const QJsonValue& node)
    {
        return BehaviorBranchState{.status = statusOf(node[u"status"].toString()), .time = node[u"time"].toDouble()};
    };
    for (const QJsonValue& node : nodes)
    {
        if (node[u"tree"] != id)
        {
            continue; // of a sub-tree, or of the tree this one is a sub-tree of
        }
        const int number = node[u"node"].toInt();
        merge(shown.nodes, number, branchOf(node));
        for (const QJsonValue& index : node[u"children"].toArray())
        {
            const QJsonValue child = nodes.at(index.toInt());
            if (child[u"tree"] == id)
            {
                merge(shown.links, BehaviorLink{number, child[u"node"].toInt()}, branchOf(child));
            }
        }
    }
    m_graph->setState(std::move(shown));

    QStringList lines;
    const QJsonArray events = state.value(u"events").toArray();
    for (qsizetype i = events.size(); i-- > 0 && lines.size() < c_historyLines;)
    {
        const QJsonValue event = events.at(i);
        const QJsonValue node = nodes.at(event[u"index"].toInt());
        if (node[u"tree"] == id)
        {
            const auto titled = std::ranges::find(m_graph->nodes(), node[u"node"].toInt(), &BehaviorGraphNode::id);
            lines.append(u"<span style='color:%1'>%2</span>&nbsp; %3 s&nbsp; %4"_s.arg(
                behaviorStatusColor(statusOf(event[u"status"].toString())).name(), event[u"status"].toString(),
                QString::number(event[u"time"].toDouble(), 'f', 1),
                titled != m_graph->nodes().end() ? titled->title.toHtmlEscaped() : QString{}));
        }
    }
    m_history->setText(u"<b>Latest</b><br>"_s + lines.join(u"<br>"_s));
}

QJsonObject BehaviorTreeDock::run(const QString& command, QJsonObject parameters)
{
    if (command.startsWith(u"behaviorTree."))
    {
        parameters.insert(u"behaviorTree"_s, m_tree);
    }
    const Result<QJsonValue> ran = m_commands.execute(command, parameters);
    refresh();
    if (!ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
        m_message->setText(QString::fromStdString(ran.error().message));
        m_message->show();
        showKeys(); // back to what the tree says
        showNode();
        return {};
    }
    m_message->hide();
    return ran->toObject();
}

void BehaviorTreeDock::setField(const QString& field, const QJsonValue& value)
{
    const QJsonObject node = nodeJson(m_node);
    const QString shown = field == u"tree" ? u"treePath"_s : field; // picked by path
    const QJsonValue now = node.contains(shown) ? node.value(shown) : QJsonValue(QJsonValue::Null);
    // Unset switches and variations aren't in the JSON: false and 0 are what they are already.
    const bool same = now == value || (now.isNull() && (value == false || value == 0.0));
    if (m_loading || m_node == 0 || same)
    {
        return;
    }
    run(u"behaviorTree.setNode"_s, {{u"node"_s, m_node}, {u"fields"_s, QJsonObject{{field, value}}}});
}

void BehaviorTreeDock::addNode(const QString& kind, QJsonObject parameters)
{
    parameters.insert(u"kind"_s, kind);
    if (const int node = run(u"behaviorTree.addNode"_s, parameters).value(u"node").toInt(); node != 0)
    {
        m_graph->select({node});
    }
}

void BehaviorTreeDock::showMenu(QPoint at, std::optional<QPointF> place, BehaviorLink from)
{
    auto* menu = new QMenu(this);
    menu->setObjectName(u"GraphMenu"_s);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const bool fromLine = from != BehaviorLink{0, 0};
    const std::set<int> chosen = m_graph->selection();
    QJsonObject where;
    if (place && from.first != 0)
    {
        // Its right pin where the line was dropped.
        where = {{u"parent"_s, from.first},
                 {u"position"_s, QJsonArray{std::round(place->x() - BehaviorGraphView::c_nodeWidth),
                                            std::round(place->y() - BehaviorGraphView::c_nodeHeight * 0.5)}}};
    }
    else if (place)
    {
        where = {{u"position"_s,
                  QJsonArray{std::round(place->x()), std::round(place->y() - BehaviorGraphView::c_nodeHeight * 0.5)}}};
        if (from.second != 0)
        {
            where.insert(u"child"_s, from.second);
        }
    }
    else if (chosen.size() == 1)
    {
        const auto node = std::ranges::find(m_graph->nodes(), *chosen.begin(), &BehaviorGraphNode::id);
        if (node != m_graph->nodes().end() && node->children.size() < behaviorChildLimit(node->kind))
        {
            where = {{u"parent"_s, node->id}};
        }
    }
    const bool onNodes = !fromLine && place && !chosen.empty();
    QMenu* kinds = onNodes ? menu->addMenu(u"Add node"_s) : menu;
    std::size_t group = 0;
    for (std::size_t i = 0; i < Ai::c_nodeKindNames.size(); ++i)
    {
        const auto kind = static_cast<Ai::NodeKind>(i);
        const std::size_t limit = behaviorChildLimit(kind);
        if (from.second != 0 && limit == 0)
        {
            continue; // the line looks for a parent
        }
        if (!kinds->isEmpty() && limit != group)
        {
            kinds->addSeparator();
        }
        group = limit;
        const QString name = textOf(Ai::c_nodeKindNames[i]);
        connect(kinds->addAction(kindTitle(name)), &QAction::triggered, this,
                [this, name, where] { addNode(name, where); });
    }
    if (onNodes)
    {
        menu->addSeparator();
        if (chosen.size() == 1)
        {
            const int node = *chosen.begin();
            connect(menu->addAction(u"Start the tree here"_s), &QAction::triggered, this,
                    [this, node] { run(u"behaviorTree.setRoot"_s, {{u"node"_s, node}}); });
        }
        connect(menu->addAction(u"Delete"_s), &QAction::triggered, this,
                [this, chosen]
                {
                    QJsonArray ids;
                    std::ranges::copy(chosen, std::back_inserter(ids));
                    run(u"behaviorTree.removeNodes"_s, {{u"nodes"_s, ids}});
                });
    }
    menu->popup(at);
}

void BehaviorTreeDock::applyArguments()
{
    if (!std::exchange(m_argumentsTyped, false))
    {
        return; // sent already
    }
    QJsonObject arguments;
    for (int row = 0; row < m_arguments->rowCount(); ++row)
    {
        const QString name = cellText(*m_arguments, row, 0);
        if (!name.isEmpty())
        {
            const QJsonValue value = behaviorValueOf(cellText(*m_arguments, row, 1));
            arguments.insert(name, value.isNull() ? QJsonValue(QString{}) : value);
        }
    }
    if (arguments != nodeJson(m_node).value(u"arguments").toObject())
    {
        setField(u"arguments"_s, arguments);
    }
}

void BehaviorTreeDock::applyKeys()
{
    const QJsonArray keys = m_info.value(u"keys").toArray();
    for (int row = 0; row < m_keys->rowCount() && row < keys.size(); ++row)
    {
        const QJsonValue key = keys.at(row);
        const QString name = cellText(*m_keys, row, c_nameColumn);
        const QString start = cellText(*m_keys, row, c_startColumn);
        QJsonObject changes;
        if (name != key[u"name"].toString())
        {
            changes.insert(u"newName"_s, name);
        }
        if (start != behaviorValueText(key[u"value"]))
        {
            const QJsonValue value = behaviorValueOf(start);
            const bool asText = key[u"type"] == u"text"_s && !value.isString();
            if (value.isNull() && !asText)
            {
                changes.insert(u"type"_s, key[u"type"]); // nothing typed: back to the type's empty value
                changes.insert(u"value"_s, QJsonValue::Null);
            }
            else
            {
                changes.insert(u"value"_s, asText ? QJsonValue(start) : value);
            }
        }
        if (!changes.isEmpty())
        {
            changes.insert(u"name"_s, key[u"name"]);
            run(u"behaviorTree.setKey"_s, changes);
            return; // one cell at a time; the table was filled again
        }
    }
}
} // namespace Meow2::Editor
