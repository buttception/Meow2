/// @file
/// @brief InputDock (InputDock.h).

#include "Panels/InputDock.h"

#include "Panels/FittingScrollArea.h"
#include "Viewports/QtInputSource.h"

#include <optional>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A button with an object name (tests, style sheets) and a tooltip.
QPushButton* makeButton(const QString& text, const QString& name, const QString& tip, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setToolTip(tip);
    return button;
}

/// @brief A JSON list of names as text, "MouseLeft, PadRightTrigger".
QStringList namesOf(const QJsonValue& list)
{
    QStringList names;
    for (const QJsonValue& name : list.toArray())
    {
        names.append(name.toString());
    }
    return names;
}
} // namespace

InputDock::InputDock(EditorCommandRegistry& commands, const Input::InputSystem& input, QWidget* parent)
    : QDockWidget(u"Input"_s, parent)
    , m_commands(commands)
    , m_input(input)
{
    setObjectName(u"InputDock"_s); // QMainWindow::saveState() keys docks by object name
    auto* scroll = new FittingScrollArea(this);
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 6, 8, 8);

    auto* buttons = new QHBoxLayout();
    m_add = makeButton(u"Add action"_s, u"AddAction"_s, u"Adds an action, to name and give controls."_s, content);
    m_addCommon = makeButton(u"Add common actions"_s, u"AddCommonActions"_s,
                             u"Moving, looking, Jump, Fire, Aim, Interact and Menu, with keyboard, mouse and gamepad "
                             u"controls. Actions the project has stay as they are."_s,
                             content);
    m_remove = makeButton(u"Remove"_s, u"RemoveAction"_s, u"Removes the selected action."_s, content);
    buttons->addWidget(m_add);
    buttons->addWidget(m_addCommon);
    buttons->addWidget(m_remove);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    m_table = new QTableWidget(0, 2, content);
    m_table->setObjectName(u"ActionTable"_s);
    m_table->setHorizontalHeaderLabels({u"Action"_s, u"Controls"_s});
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setMinimumHeight(120);
    layout->addWidget(m_table, 1);

    m_editor = new QWidget(content);
    auto* form = new QFormLayout(m_editor);
    form->setContentsMargins(0, 0, 0, 0);
    m_name = new QLineEdit(m_editor);
    m_name->setObjectName(u"ActionName"_s);
    m_name->setToolTip(u"What scripts ask for: input.isDown(\"Fire\"). Rename it in them too."_s);
    form->addRow(u"Name"_s, m_name);
    m_controls = new QListWidget(m_editor);
    m_controls->setObjectName(u"ActionControls"_s);
    m_controls->setMaximumHeight(90);
    m_controls->setToolTip(u"Any of these does the action."_s);
    form->addRow(u"Controls"_s, m_controls);
    auto* adding = new QHBoxLayout();
    m_choice = new QComboBox(m_editor);
    m_choice->setObjectName(u"ControlChoice"_s);
    m_choice->setEditable(true); // typing "pad" finds the gamepad's
    m_choice->setInsertPolicy(QComboBox::NoInsert);
    m_choice->lineEdit()->setPlaceholderText(u"Add a control…"_s);
    for (const Input::NamedControl& control : Input::namedControls())
    {
        m_choice->addItem(QString::fromUtf8(control.name));
    }
    m_choice->setCurrentIndex(-1);
    m_choice->completer()->setFilterMode(Qt::MatchContains);
    m_choice->completer()->setCompletionMode(QCompleter::PopupCompletion);
    m_listen = makeButton(
        u"Press a control…"_s, u"PressControl"_s,
        u"Adds the next key, mouse button, wheel turn or gamepad control you press; Escape cancels."_s, m_editor);
    m_listen->installEventFilter(this);
    m_drop = makeButton(u"Remove control"_s, u"RemoveControl"_s, u"Removes the selected control."_s, m_editor);
    adding->addWidget(m_choice, 1);
    adding->addWidget(m_listen);
    adding->addWidget(m_drop);
    form->addRow(QString{}, adding);
    m_deadZone = new QDoubleSpinBox(m_editor);
    m_deadZone->setObjectName(u"ActionDeadZone"_s);
    m_deadZone->setRange(0.0, 0.9);
    m_deadZone->setSingleStep(0.05);
    m_deadZone->setKeyboardTracking(false); // one change when typing ends, not one per digit
    m_deadZone->setToolTip(u"How far a stick or trigger moves before it counts."_s);
    form->addRow(u"Dead zone"_s, m_deadZone);
    layout->addWidget(m_editor);
    m_message = new QLabel(content);
    m_message->setObjectName(u"InputMessage"_s);
    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);
    scroll->setWidget(content);
    scroll->contentChanged();
    setWidget(scroll);

    connect(m_table, &QTableWidget::itemSelectionChanged, this,
            [this]
            {
                setListening(false);
                showSelected();
            });
    connect(m_add, &QPushButton::clicked, this,
            [this]
            {
                QString name = u"NewAction"_s;
                for (int i = 2; !m_table->findItems(name, Qt::MatchFixedString).isEmpty(); ++i)
                {
                    name = u"NewAction%1"_s.arg(i);
                }
                m_select = name;
                run(u"input.setAction"_s, {{u"name"_s, name}});
                m_name->setFocus();
                m_name->selectAll();
            });
    connect(m_addCommon, &QPushButton::clicked, this, [this] { run(u"input.addDefaultActions"_s, {}); });
    connect(m_remove, &QPushButton::clicked, this, [this] { run(u"input.removeAction"_s, {{u"name"_s, selected()}}); });
    connect(m_name, &QLineEdit::editingFinished, this,
            [this]
            {
                const QString name = m_name->text().trimmed();
                if (!selected().isEmpty() && name != selected())
                {
                    m_select = name;
                    run(u"input.setAction"_s, {{u"name"_s, selected()}, {u"newName"_s, name}});
                }
            });
    connect(m_choice, &QComboBox::activated, this,
            [this](int index)
            {
                addControl(m_choice->itemText(index));
                m_choice->setCurrentIndex(-1);
                m_choice->clearEditText();
            });
    connect(m_listen, &QPushButton::clicked, this, [this] { setListening(true); });
    connect(m_drop, &QPushButton::clicked, this,
            [this]
            {
                QJsonArray left;
                for (int i = 0; i < m_controls->count(); ++i)
                {
                    if (i != m_controls->currentRow())
                    {
                        left.append(m_controls->item(i)->text());
                    }
                }
                run(u"input.setAction"_s, {{u"name"_s, selected()}, {u"controls"_s, left}});
            });
    connect(m_deadZone, &QDoubleSpinBox::valueChanged, this,
            [this](double value) { run(u"input.setAction"_s, {{u"name"_s, selected()}, {u"deadZone"_s, value}}); });
    showSelected();
}

void InputDock::refresh(bool force)
{
    if (!force && !isVisible())
    {
        setListening(false);
        return;
    }
    if (m_listening)
    {
        const std::optional<Input::InputControl> pressed = m_input.pressedControl();
        if (pressed &&
            (pressed->kind == Input::ControlKind::GamepadButton || pressed->kind == Input::ControlKind::GamepadAxis))
        {
            take(*pressed);
        }
    }
    constexpr qint64 c_refreshMilliseconds = 250; // an undo or an agent's change shows soon enough
    if (!force && m_sinceRefresh.isValid() && m_sinceRefresh.elapsed() < c_refreshMilliseconds)
    {
        return;
    }
    m_sinceRefresh.start();
    const bool editable = m_commands.isEnabled(u"input.setAction"_s);
    m_add->setEnabled(editable);
    m_addCommon->setEnabled(editable);
    m_remove->setEnabled(editable && !selected().isEmpty());
    m_editor->setEnabled(editable && !selected().isEmpty());
    if (const Result<QJsonValue> answer = m_commands.execute(u"input.actions"_s, {}); answer)
    {
        const QJsonArray actions = answer->toObject().value(u"actions").toArray();
        if (actions != m_shown)
        {
            showActions(actions);
        }
    }
}

void InputDock::showActions(const QJsonArray& actions)
{
    const QString wanted = m_select.isEmpty() ? selected() : m_select;
    m_select.clear();
    m_shown = actions;
    {
        const QSignalBlocker blocker{m_table}; // one showSelected() at the end
        m_table->setRowCount(static_cast<int>(actions.size()));
        int row = actions.isEmpty() ? -1 : 0;
        for (int i = 0; i < m_table->rowCount(); ++i)
        {
            const QJsonObject action = actions.at(i).toObject();
            const QString name = action.value(u"name").toString();
            m_table->setItem(i, 0, new QTableWidgetItem(name));
            m_table->setItem(i, 1, new QTableWidgetItem(namesOf(action.value(u"controls")).join(u", "_s)));
            if (name.compare(wanted, Qt::CaseInsensitive) == 0)
            {
                row = i;
            }
        }
        if (row >= 0)
        {
            m_table->selectRow(row);
        }
    }
    showSelected();
}

void InputDock::showSelected()
{
    const int row = m_table->currentRow();
    const bool any = row >= 0 && row < m_shown.size();
    const QJsonObject action = any ? m_shown.at(row).toObject() : QJsonObject{};
    const bool editable = any && m_commands.isEnabled(u"input.setAction"_s);
    m_editor->setEnabled(editable);
    m_remove->setEnabled(editable);
    const QSignalBlocker blocker{m_deadZone};
    m_name->setText(action.value(u"name").toString());
    m_controls->clear();
    m_controls->addItems(namesOf(action.value(u"controls")));
    m_controls->setCurrentRow(m_controls->count() - 1);
    m_deadZone->setValue(action.value(u"deadZone").toDouble());
}

QString InputDock::selected() const
{
    const int row = m_table->currentRow();
    return row >= 0 && row < m_shown.size() ? m_shown.at(row).toObject().value(u"name").toString() : QString{};
}

void InputDock::run(const QString& command, const QJsonObject& parameters)
{
    const Result<QJsonValue> done = m_commands.execute(command, parameters);
    m_message->setText(done ? QString{} : QString::fromStdString(done.error().message));
    m_message->setVisible(!done);
    if (!done)
    {
        m_select.clear();
        showSelected(); // back to what the project has
    }
    refresh(true);
}

void InputDock::addControl(const QString& name)
{
    QJsonArray controls;
    for (int i = 0; i < m_controls->count(); ++i)
    {
        controls.append(m_controls->item(i)->text());
    }
    controls.append(name);
    run(u"input.setAction"_s, {{u"name"_s, selected()}, {u"controls"_s, controls}});
}

void InputDock::setListening(bool listening)
{
    if (m_listening == listening)
    {
        return;
    }
    m_listening = listening;
    m_listen->setText(listening ? u"Press it now (Escape cancels)"_s : u"Press a control…"_s);
    if (listening)
    {
        m_listen->setFocus(); // the keys come to it
    }
}

void InputDock::take(const Input::InputControl& control)
{
    setListening(false);
    addControl(QString::fromUtf8(Input::controlName(control)));
}

bool InputDock::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_listen || !m_listening)
    {
        return QDockWidget::eventFilter(watched, event);
    }
    switch (event->type())
    {
        case QEvent::ShortcutOverride:
            event->accept(); // the key is meant for the action, not for the editor's shortcut on it
            return true;
        case QEvent::KeyPress:
        {
            const auto* key = static_cast<QKeyEvent*>(event);
            const Input::Key pressed = keyFromQt(key->nativeScanCode(), key->key());
            if (pressed == Input::Key::Escape)
            {
                setListening(false);
            }
            else if (pressed != Input::Key::Unknown && !key->isAutoRepeat())
            {
                take(Input::controlOf(pressed));
            }
            return true;
        }
        case QEvent::MouseButtonPress:
            if (const std::optional<Input::MouseButton> button =
                    mouseButtonFromQt(static_cast<QMouseEvent*>(event)->button()))
            {
                take(Input::controlOf(*button));
            }
            return true;
        case QEvent::Wheel:
            if (const int turned = static_cast<QWheelEvent*>(event)->angleDelta().y(); turned != 0)
            {
                take(Input::controlOf(turned > 0 ? Input::WheelDirection::Up : Input::WheelDirection::Down));
            }
            return true;
        case QEvent::FocusOut:
            setListening(false); // the user went elsewhere
            return false;
        default:
            return QDockWidget::eventFilter(watched, event);
    }
}
} // namespace Meow2::Editor
