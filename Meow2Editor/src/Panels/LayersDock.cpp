/// @file
/// @brief LayersDock (LayersDock.h).

#include "Panels/LayersDock.h"

#include "Panels/FittingScrollArea.h"

#include <Meow2/Physics/CollisionLayers.h>

#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief "Default", as Qt text.
QString defaultLayer()
{
    return QString::fromUtf8(Physics::c_defaultLayer);
}
} // namespace

LayersDock::LayersDock(EditorCommandRegistry& commands, QWidget* parent)
    : QDockWidget(u"Layers"_s, parent)
    , m_commands(commands)
{
    setObjectName(u"LayersDock"_s); // QMainWindow::saveState() keys docks by object name
    auto* scroll = new FittingScrollArea(this);
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);

    auto* adding = new QHBoxLayout();
    m_name = new QLineEdit(content);
    m_name->setObjectName(u"LayerName"_s);
    m_name->setPlaceholderText(u"New layer's name"_s);
    m_add = new QPushButton(u"Add"_s, content);
    m_add->setObjectName(u"AddLayer"_s);
    m_add->setToolTip(u"Adds a collision layer. Put entities in it with a PhysicsLayer component."_s);
    m_remove = new QPushButton(u"Remove"_s, content);
    m_remove->setObjectName(u"RemoveLayer"_s);
    m_remove->setToolTip(u"Removes the selected layer; what is in it is in \"Default\" then."_s);
    adding->addWidget(m_name, 1);
    adding->addWidget(m_add);
    adding->addWidget(m_remove);
    layout->addLayout(adding);

    m_layers = new QListWidget(content);
    m_layers->setObjectName(u"LayerList"_s);
    m_layers->setMinimumHeight(80);
    layout->addWidget(m_layers, 1);
    m_caption = new QLabel(content);
    m_caption->setObjectName(u"LayerCaption"_s);
    layout->addWidget(m_caption);
    m_collides = new QListWidget(content);
    m_collides->setObjectName(u"LayerCollides"_s);
    m_collides->setMinimumHeight(80);
    m_collides->setSelectionMode(QAbstractItemView::NoSelection);
    m_collides->setToolTip(u"Without a tick the two pass through each other."_s);
    layout->addWidget(m_collides, 1);
    m_message = new QLabel(content);
    m_message->setObjectName(u"LayerMessage"_s);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);
    scroll->setWidget(content);
    scroll->contentChanged();
    setWidget(scroll);

    connect(m_layers, &QListWidget::itemSelectionChanged, this, [this] { showSelected(); });
    connect(m_add, &QPushButton::clicked, this, [this] { addLayer(); });
    connect(m_name, &QLineEdit::returnPressed, this, [this] { addLayer(); });
    connect(m_remove, &QPushButton::clicked, this,
            [this] { run(u"physics.removeLayer"_s, {{u"name"_s, selected()}}); });
    connect(m_collides, &QListWidget::itemChanged, this,
            [this](const QListWidgetItem* item) { setCollides(item->text(), item->checkState() == Qt::Checked); });
    showSelected();
}

void LayersDock::refresh(bool force)
{
    constexpr qint64 c_refreshMilliseconds = 250; // an undo or an agent's change shows soon enough
    if (!force && (!isVisible() || (m_sinceRefresh.isValid() && m_sinceRefresh.elapsed() < c_refreshMilliseconds)))
    {
        return;
    }
    m_sinceRefresh.start();
    const Result<QJsonValue> answer = m_commands.execute(u"physics.layers"_s, {});
    const QJsonArray layers = answer ? answer->toObject().value(u"layers").toArray() : m_shown;
    const bool editable = m_commands.isEnabled(u"physics.setLayer"_s);
    if (layers == m_shown && editable == m_editable)
    {
        return;
    }
    const QString wanted = m_select.isEmpty() ? selected() : m_select;
    m_select.clear();
    m_shown = layers;
    m_editable = editable;
    m_name->setEnabled(editable);
    m_add->setEnabled(editable);
    {
        const QSignalBlocker blocker{m_layers}; // one showSelected() at the end
        m_layers->clear();
        int row = 0;
        for (const QJsonValue& layer : layers)
        {
            const QString name = layer.toObject().value(u"name").toString();
            row = name == wanted ? m_layers->count() : row;
            m_layers->addItem(name);
        }
        m_layers->setCurrentRow(row);
    }
    showSelected();
}

void LayersDock::showSelected()
{
    const QString layer = selected();
    m_remove->setEnabled(m_editable && !layer.isEmpty() && layer != defaultLayer());
    m_caption->setText(layer.isEmpty() ? QString{} : u"%1 collides with"_s.arg(layer));
    const QJsonArray ignored = ignoredBy(layer);
    const QSignalBlocker blocker{m_collides}; // ticks set here aren't the user's
    m_collides->clear();
    for (const QJsonValue& other : m_shown)
    {
        const QString name = other.toObject().value(u"name").toString();
        auto* item = new QListWidgetItem(name, m_collides);
        // "Default" always collides with itself: a project that wants otherwise puts things in a layer.
        const bool fixed = !m_editable || (layer == defaultLayer() && name == layer);
        item->setFlags(fixed ? Qt::ItemIsUserCheckable : Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        item->setCheckState(ignored.contains(QJsonValue{name}) ? Qt::Unchecked : Qt::Checked);
    }
}

QString LayersDock::selected() const
{
    const QListWidgetItem* const item = m_layers->currentItem();
    return item != nullptr ? item->text() : QString{};
}

QJsonArray LayersDock::ignoredBy(const QString& layer) const
{
    for (const QJsonValue& shown : m_shown)
    {
        if (shown.toObject().value(u"name").toString() == layer)
        {
            return shown.toObject().value(u"ignores").toArray();
        }
    }
    return {};
}

void LayersDock::addLayer()
{
    const QString name = m_name->text().trimmed();
    if (name.isEmpty())
    {
        m_name->setFocus();
        return;
    }
    m_select = name;
    m_name->clear();
    run(u"physics.setLayer"_s, {{u"name"_s, name}});
}

void LayersDock::setCollides(const QString& other, bool collides)
{
    // "Default" has no list of its own: its pairs are kept by the other layer.
    const bool fromOther = selected() == defaultLayer();
    const QString changed = fromOther ? other : selected();
    const QString partner = fromOther ? selected() : other;
    QJsonArray ignores;
    for (const QJsonValue& ignored : ignoredBy(changed))
    {
        if (ignored.toString() != partner)
        {
            ignores.append(ignored);
        }
    }
    if (!collides)
    {
        ignores.append(partner);
    }
    run(u"physics.setLayer"_s, {{u"name"_s, changed}, {u"ignores"_s, ignores}});
}

void LayersDock::run(const QString& command, const QJsonObject& parameters)
{
    const Result<QJsonValue> done = m_commands.execute(command, parameters);
    m_message->setText(done ? QString{} : QString::fromStdString(done.error().message));
    m_message->setVisible(!done);
    if (!done)
    {
        m_select.clear();
    }
    // Later, not now: the tick that changed belongs to a list that refresh() fills anew.
    QMetaObject::invokeMethod(
        this,
        [this]
        {
            m_shown = {};
            refresh(true);
        },
        Qt::QueuedConnection);
}
} // namespace Meow2::Editor
