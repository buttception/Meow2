/// @file
/// @brief HierarchyDock (HierarchyDock.h).

#include "Panels/HierarchyDock.h"

#include "Panels/TreeBranches.h"

#include <functional>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QMimeData>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The entity ID an item stands for.
constexpr int c_idRole = Qt::UserRole;
/// @brief Whether it's part of a prefab's copy.
constexpr int c_prefabRole = Qt::UserRole + 1;

/// @brief A tree whose drops become commands: Qt's own move would change the tree but not the scene.
class HierarchyTree final : public QTreeWidget
{
public:
    explicit HierarchyTree(QWidget* parent)
        : QTreeWidget(parent)
    {
    }

    std::function<void(const QStringList&, const QString&)> onDrop;  ///< Dragged IDs and the target's (empty: root).
    std::function<void(const QStringList&, const QString&)> onFiles; ///< Dropped prefab files, and the target's ID.

protected:
    /// @brief Does nothing: Qt's trees jump to the item whose name starts with a typed letter, so W/E/R or F with
    ///        the Hierarchy focused selected some entity "W…" (owner report). Keys here are for shortcuts.
    void keyboardSearch(const QString&) override {}

    /// @brief Draws a row's selection and fold arrow (TreeBranches.h): the theme's style sheet would draw none.
    void drawBranches(QPainter* painter, const QRect& rect, const QModelIndex& index) const override
    {
        drawTreeBranch(*this, *painter, rect, index);
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (prefabFiles(*event).isEmpty())
        {
            QTreeWidget::dragEnterEvent(event);
            return;
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }

    void dragMoveEvent(QDragMoveEvent* event) override
    {
        QTreeWidget::dragMoveEvent(event); // marks the row under the mouse
        if (!prefabFiles(*event).isEmpty())
        {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }

    void dropEvent(QDropEvent* event) override
    {
        if (const QStringList files = prefabFiles(*event); !files.isEmpty())
        {
            const QTreeWidgetItem* onto = itemAt(event->position().toPoint());
            event->setDropAction(Qt::CopyAction);
            event->accept();
            if (onFiles)
            {
                onFiles(files, onto != nullptr ? onto->data(0, c_idRole).toString() : QString{});
            }
            return;
        }
        QStringList ids;
        for (const QTreeWidgetItem* item : selectedItems())
        {
            ids.push_back(item->data(0, c_idRole).toString());
        }
        const QTreeWidgetItem* target = itemAt(event->position().toPoint());
        // The tree is rebuilt from the scene after the command; Qt mustn't move the items itself.
        event->setDropAction(Qt::IgnoreAction);
        event->accept();
        if (onDrop && !ids.isEmpty())
        {
            onDrop(ids, target != nullptr ? target->data(0, c_idRole).toString() : QString{});
        }
    }

private:
    /// @brief The prefab files a drag from the Assets dock (or Explorer) carries.
    static QStringList prefabFiles(const QDropEvent& event)
    {
        QStringList files;
        for (const QUrl& url : event.mimeData()->urls())
        {
            if (const QString file = url.toLocalFile(); file.endsWith(u".m2prefab"_s, Qt::CaseInsensitive))
            {
                files.push_back(file);
            }
        }
        return files;
    }
};
} // namespace

HierarchyDock::HierarchyDock(EditorCommandRegistry& commands, const SceneEditor& editor, const GameWorld& world,
                             Log::Logger& log, QWidget* parent)
    : QDockWidget(u"Hierarchy"_s, parent)
    , m_commands(commands)
    , m_editor(editor)
    , m_world(world)
    , m_log(log)
{
    setObjectName(u"HierarchyDock"_s); // QMainWindow::saveState() keys docks by object name
    auto* content = new QWidget(this); // Qt parent–child ownership throughout
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(6, 4, 6, 4);
    auto* create = new QPushButton(u"Create"_s, content);
    create->setObjectName(u"CreateEntity"_s);
    create->setToolTip(u"A new entity, under the selected one (or at the root)."_s);
    buttons->addWidget(create);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    auto* tree = new HierarchyTree(content);
    m_tree = tree;
    m_tree->setObjectName(u"HierarchyTree"_s);
    m_tree->setHeaderHidden(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Not InternalMove, which refuses prefabs dragged in from the Assets dock; entities still only move (dropEvent()).
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    // F2 renames; a double-click frames the entity in the editor viewport (as in Unity), so it doesn't rename too.
    m_tree->setEditTriggers(QAbstractItemView::EditKeyPressed);
    tree->onDrop = [this](const QStringList& ids, const QString& target)
    {
        reparent(ids, target);
    };
    tree->onFiles = [this](const QStringList& files, const QString& target)
    {
        if (m_onFiles)
        {
            m_onFiles(files, target);
        }
    };
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& at)
            {
                const QTreeWidgetItem* item = m_tree->itemAt(at);
                if (item != nullptr && m_onMenu)
                {
                    m_onMenu(item->data(0, c_idRole).toString(), item->data(0, c_prefabRole).toBool(),
                             m_tree->viewport()->mapToGlobal(at));
                }
            });
    layout->addWidget(m_tree, 1);
    setWidget(content);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this,
            [this]
            {
                if (m_updating)
                {
                    return;
                }
                QJsonArray ids;
                for (const QTreeWidgetItem* item : m_tree->selectedItems())
                {
                    ids.append(item->data(0, c_idRole).toString());
                }
                run(u"selection.set"_s, {{u"ids"_s, ids}});
            });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int)
            { run(u"viewport.follow"_s, {{u"id"_s, item->data(0, c_idRole).toString()}}); });
    connect(m_tree, &QTreeWidget::itemChanged, this,
            [this](QTreeWidgetItem* item, int)
            {
                if (!m_updating)
                {
                    run(u"entity.rename"_s,
                        {{u"id"_s, item->data(0, c_idRole).toString()}, {u"name"_s, item->text(0)}});
                }
            });
    connect(create, &QPushButton::clicked, this,
            [this]
            {
                const std::vector<EntityId> selected = m_editor.selection();
                run(u"entity.create"_s,
                    {{u"name"_s, u"Entity"_s},
                     {u"parent"_s,
                      selected.empty() ? QString{} : QString::fromStdString(selected.front().uuid().toString())}});
            });
}

void HierarchyDock::run(const QString& command, const QJsonObject& parameters)
{
    if (const Result<QJsonValue> ran = m_commands.execute(command, parameters); !ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
}

void HierarchyDock::reparent(const QStringList& ids, const QString& parent)
{
    for (const QString& id : ids)
    {
        if (id != parent)
        {
            run(u"entity.setParent"_s, {{u"id"_s, id}, {u"parent"_s, parent}});
        }
    }
}

void HierarchyDock::addItems(const QJsonObject& entity, QTreeWidgetItem* parent)
{
    auto* item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    const QString name = entity.value(u"name").toString();
    item->setText(0, name.isEmpty() ? u"(unnamed)"_s : name);
    item->setData(0, c_idRole, entity.value(u"id").toString());
    if (const bool inPrefab = !entity.value(u"prefab").toString().isEmpty(); inPrefab)
    {
        // Copies of a prefab stand out, as Unity's blue ones do: what's done to them can be taken back or applied.
        item->setData(0, c_prefabRole, true);
        item->setForeground(0, QColor(0x7F, 0xB4, 0xE6));
        item->setToolTip(0, u"Part of a prefab's copy"_s);
    }
    item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
    for (const QJsonValue& child : entity.value(u"children").toArray())
    {
        addItems(child.toObject(), item);
    }
}

void HierarchyDock::showSelection()
{
    QStringList wanted;
    for (const EntityId id : m_editor.selection())
    {
        wanted.push_back(QString::fromStdString(id.uuid().toString()));
    }
    for (QTreeWidgetItemIterator it{m_tree}; *it != nullptr; ++it)
    {
        const bool selected = wanted.contains((*it)->data(0, c_idRole).toString());
        if ((*it)->isSelected() != selected)
        {
            (*it)->setSelected(selected);
        }
    }
}

void HierarchyDock::refresh()
{
    m_updating = true;
    if (m_world.revision() != m_shownRevision)
    {
        m_shownRevision = m_world.revision();
        // The tree is rebuilt on every scene change; the rows the user folded stay folded (new rows start open).
        QSet<QString> folded;
        for (QTreeWidgetItemIterator it{m_tree}; *it != nullptr; ++it)
        {
            if ((*it)->childCount() > 0 && !(*it)->isExpanded())
            {
                folded.insert((*it)->data(0, c_idRole).toString());
            }
        }
        const Result<QJsonValue> tree = m_commands.execute(u"scene.hierarchy");
        m_tree->clear();
        if (tree)
        {
            for (const QJsonValue& entity : tree->toObject().value(u"entities").toArray())
            {
                addItems(entity.toObject(), nullptr);
            }
        }
        m_tree->expandAll();
        for (QTreeWidgetItemIterator it{m_tree}; *it != nullptr; ++it)
        {
            if (folded.contains((*it)->data(0, c_idRole).toString()))
            {
                (*it)->setExpanded(false);
            }
        }
    }
    showSelection(); // the selection can change without the scene (a click in the viewport, an agent)
    m_updating = false;
}
} // namespace Meow2::Editor
