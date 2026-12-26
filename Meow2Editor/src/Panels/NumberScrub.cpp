/// @file
/// @brief NumberScrub (NumberScrub.h).

#include "Panels/NumberScrub.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <utility>

namespace Meow2::Editor
{
NumberScrub::NumberScrub(QAbstractSpinBox& box, double step, Callbacks callbacks)
    : QObject(&box)
    , m_field(box)
    , m_edit(box.findChild<QLineEdit*>()) // QAbstractSpinBox::lineEdit() is protected; the field is its child
    , m_step(step)
    , m_callbacks(std::move(callbacks))
{
    if (m_edit != nullptr)
    {
        m_edit->installEventFilter(this);
    }
}

NumberScrub::NumberScrub(QWidget& field, double step, int decimals, Callbacks callbacks)
    : QObject(&field)
    , m_field(field)
    , m_decimals(decimals)
    , m_step(step)
    , m_callbacks(std::move(callbacks))
{
}

void NumberScrub::addHandle(QWidget& handle)
{
    m_handles.emplace_back(&handle);
    handle.setCursor(Qt::SizeHorCursor);
    handle.installEventFilter(this);
}

bool NumberScrub::isHandle(const QObject* widget) const
{
    return std::ranges::any_of(m_handles, [widget](const QPointer<QWidget>& handle)
                               { return !handle.isNull() && handle.data() == widget; });
}

void NumberScrub::focusField()
{
    QWidget* target = &m_field;
    if (target->focusPolicy() == Qt::NoFocus) // a row of boxes: its first
    {
        target = m_field.findChild<QAbstractSpinBox*>();
    }
    if (target != nullptr)
    {
        target->setFocus(Qt::TabFocusReason); // selects the number, as arriving with Tab does
    }
}

double NumberScrub::shown(double value) const
{
    if (const auto* ints = qobject_cast<const QSpinBox*>(&m_field))
    {
        return std::clamp(std::round(value), static_cast<double>(ints->minimum()),
                          static_cast<double>(ints->maximum()));
    }
    int decimals = m_decimals;
    if (const auto* doubles = qobject_cast<const QDoubleSpinBox*>(&m_field))
    {
        value = std::clamp(value, doubles->minimum(), doubles->maximum());
        decimals = doubles->decimals();
    }
    // × then ÷ a power of ten (exact): the nearest double to the decimal the box shows.
    const double scaleTo = std::pow(10.0, decimals);
    return std::round(value * scaleTo) / scaleTo;
}

NumberScrub::~NumberScrub()
{
    if (m_dragging)
    {
        QApplication::restoreOverrideCursor();
    }
}

bool NumberScrub::eventFilter(QObject* watched, QEvent* event)
{
    if (m_dragging)
    {
        // From the application's filter (see finish()): the focus may be anywhere while a name is dragged.
        const QEvent::Type type = event->type();
        if ((type == QEvent::KeyPress || type == QEvent::ShortcutOverride) &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
        {
            event->accept(); // no shortcut takes it
            if (type == QEvent::KeyPress)
            {
                m_pressed = false;
                finish(false);
            }
            return true;
        }
        if (type == QEvent::WindowDeactivate)
        {
            // Another window came up (Alt+Tab): the release may never come here, so the drag ends now and keeps
            // what it did.
            m_pressed = false;
            finish(true);
            return false;
        }
    }
    const bool handle = isHandle(watched);
    if (!handle && (m_edit == nullptr || watched != m_edit))
    {
        return QObject::eventFilter(watched, event);
    }
    switch (event->type())
    {
        case QEvent::MouseButtonPress:
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton && m_field.isEnabled())
            {
                if (m_callbacks.press)
                {
                    m_callbacks.press();
                }
                if (handle)
                {
                    focusField(); // first: leaving another box finishes its edit
                }
                m_pressed = true;
                m_dragging = false;
                m_pressAt = mouse->globalPosition().toPoint();
                m_start = m_callbacks.value();
                m_last = m_start;
                return handle; // a text field still gets the press: a click without a drag places the text cursor
            }
            return false;
        }
        case QEvent::MouseMove:
        {
            if (!m_pressed)
            {
                return false;
            }
            const auto* mouse = static_cast<QMouseEvent*>(event);
            const int dx = mouse->globalPosition().toPoint().x() - m_pressAt.x();
            if (!m_dragging)
            {
                if (std::abs(dx) <= c_threshold)
                {
                    return false; // not yet a drag: a shaky click, or selecting text
                }
                m_dragging = true;
                if (m_edit != nullptr)
                {
                    m_edit->deselect(); // what the first pixels selected
                }
                QApplication::setOverrideCursor(Qt::SizeHorCursor);
                qApp->installEventFilter(this); // for Escape, until finish()
                if (m_callbacks.begin)
                {
                    m_callbacks.begin();
                }
            }
            double scale = 1.0;
            if ((mouse->modifiers() & Qt::ShiftModifier) != 0)
            {
                scale = 10.0;
            }
            else if ((mouse->modifiers() & Qt::AltModifier) != 0)
            {
                scale = 0.1;
            }
            // The box's range and precision: what it would show is what's sent.
            const double next = shown(m_start + static_cast<double>(dx) * m_step * scale);
            if (next != m_last)
            {
                m_last = next;
                m_callbacks.set(next);
                m_callbacks.preview();
            }
            return true;
        }
        case QEvent::MouseButtonRelease:
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton || !m_pressed)
            {
                return false;
            }
            m_pressed = false;
            if (!m_dragging)
            {
                return handle; // a click: the text field handles its own
            }
            finish(true);
            return true;
        }
        case QEvent::FocusOut:
        {
            // Focus went elsewhere mid-drag (another window came up, Alt+Tab): the release may never come here, so the
            // drag ends now and keeps what it did.
            if (m_dragging)
            {
                m_pressed = false;
                finish(true);
            }
            return false;
        }
        default:
            return false;
    }
}

void NumberScrub::finish(bool keep)
{
    m_dragging = false;
    qApp->removeEventFilter(this);
    QApplication::restoreOverrideCursor();
    if (!keep)
    {
        // Cancelled: the start shown and previewed again, nothing recorded.
        m_callbacks.set(m_start);
        m_callbacks.preview();
        if (m_callbacks.cancel)
        {
            m_callbacks.cancel();
        }
        m_last = m_start;
        return;
    }
    if (m_last != m_start)
    {
        m_callbacks.commit();
    }
}

namespace
{
/// @brief The callbacks both helpers share: previews, one commit with the value at the start, and the busy flag.
NumberScrub::Callbacks fieldCallbacks(ScrubField field, std::function<double()> value, std::function<void(double)> set,
                                      std::function<void()> begin)
{
    auto start = std::make_shared<QJsonValue>(); // the field's value when the drag began: what undo restores
    const auto busy = [flag = field.busy](bool on)
    {
        if (flag != nullptr)
        {
            *flag = on;
        }
    };
    return {.value = std::move(value),
            .set = std::move(set),
            .begin =
                [busy, start, now = field.value, begin = std::move(begin)]
            {
                busy(true);
                *start = now();
                if (begin)
                {
                    begin();
                }
            },
            .preview = [now = field.value, send = field.send] { send(now(), QJsonValue{QJsonValue::Undefined}, true); },
            .commit =
                [busy, start, now = field.value, send = field.send]
            {
                busy(false);
                send(now(), *start, false);
            },
            .cancel = [busy] { busy(false); },
            .press =
                [busy]
            {
                busy(true);
            }};
}
} // namespace

NumberScrub& scrubBox(QAbstractSpinBox& box, double step, ScrubField field)
{
    QAbstractSpinBox* spin = &box;
    return *new NumberScrub( // owned by the box (its Qt parent)
        box, step,
        fieldCallbacks(
            std::move(field),
            [spin]
            {
                const auto* doubles = qobject_cast<const QDoubleSpinBox*>(spin);
                return doubles != nullptr ? doubles->value()
                                          : static_cast<double>(qobject_cast<const QSpinBox*>(spin)->value());
            },
            [spin](double number)
            {
                // Without the box's own signals: the scrub sends the change itself.
                const QSignalBlocker quiet{spin};
                if (auto* doubles = qobject_cast<QDoubleSpinBox*>(spin))
                {
                    doubles->setValue(number);
                }
                else if (auto* ints = qobject_cast<QSpinBox*>(spin))
                {
                    ints->setValue(static_cast<int>(number));
                }
            },
            {}));
}

void scrubRow(QWidget& row, std::vector<QDoubleSpinBox*> boxes, QWidget& name, double step, ScrubField field)
{
    // The value dragged is how far every number has moved, from 0.
    auto starts = std::make_shared<std::vector<double>>();
    auto* scrub = new NumberScrub( // owned by the row (its Qt parent)
        row, step, 3,
        fieldCallbacks(
            std::move(field), [] { return 0.0; },
            [boxes, starts](double moved)
            {
                for (std::size_t i = 0; i < boxes.size() && i < starts->size(); ++i)
                {
                    const QSignalBlocker quiet{boxes[i]};
                    boxes[i]->setValue((*starts)[i] + moved);
                }
            },
            [boxes, starts]
            {
                starts->clear();
                for (const QDoubleSpinBox* box : boxes)
                {
                    starts->push_back(box->value());
                }
            }));
    scrub->addHandle(name);
}
} // namespace Meow2::Editor
