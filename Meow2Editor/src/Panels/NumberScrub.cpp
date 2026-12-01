/// @file
/// @brief NumberScrub (NumberScrub.h).

#include "Panels/NumberScrub.h"

#include <algorithm>
#include <cmath>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSpinBox>

namespace Meow2::Editor
{
NumberScrub::NumberScrub(QAbstractSpinBox& box, double step, Callbacks callbacks)
    : QObject(&box)
    , m_box(box)
    , m_edit(box.findChild<QLineEdit*>()) // QAbstractSpinBox::lineEdit() is protected; the field is its child
    , m_step(step)
    , m_callbacks(std::move(callbacks))
{
    if (m_edit != nullptr)
    {
        m_edit->installEventFilter(this);
    }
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
    if (watched != m_edit)
    {
        return QObject::eventFilter(watched, event);
    }
    switch (event->type())
    {
        case QEvent::MouseButtonPress:
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton)
            {
                m_pressed = true;
                m_dragging = false;
                m_pressAt = mouse->globalPosition().toPoint();
                m_start = m_callbacks.value();
                m_last = m_start;
            }
            return false; // the field still gets the press: a click without a drag places the text cursor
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
                m_edit->deselect(); // what the first pixels selected
                QApplication::setOverrideCursor(Qt::SizeHorCursor);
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
            double next = m_start + static_cast<double>(dx) * m_step * scale;
            // The box's range and precision: what it would show is what's sent.
            if (const auto* doubles = qobject_cast<const QDoubleSpinBox*>(&m_box))
            {
                next = std::clamp(next, doubles->minimum(), doubles->maximum());
                // × then ÷ a power of ten (exact): the nearest double to the decimal the box shows.
                const double scaleTo = std::pow(10.0, doubles->decimals());
                next = std::round(next * scaleTo) / scaleTo;
            }
            else if (const auto* ints = qobject_cast<const QSpinBox*>(&m_box))
            {
                next = std::clamp(std::round(next), static_cast<double>(ints->minimum()),
                                  static_cast<double>(ints->maximum()));
            }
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
                return false; // a click: the field handles it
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
        case QEvent::KeyPress:
        {
            if (m_dragging && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
            {
                m_pressed = false;
                finish(false);
                return true;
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
} // namespace Meow2::Editor
