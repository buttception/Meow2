/// @file
/// @brief AnimationTimeline (AnimationTimeline.h).

#include "Panels/AnimationTimeline.h"

#include "EditorTheme.h"

#include <algorithm>
#include <cmath>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <utility>

namespace Meow2::Editor
{
namespace
{
constexpr int c_margin = 12;      ///< Pixels left and right of the ruler.
constexpr int c_rulerHeight = 24; ///< The ticks and their numbers.
constexpr int c_rowHeight = 30;   ///< The events.
constexpr double c_grab = 7.0;    ///< How near the mouse must be to an event.

/// @brief Seconds between numbered ticks: 1, 2 or 5 times a power of ten, at least `pixels` apart.
double tickStep(double pixelsPerSecond, double pixels)
{
    const double least = pixels / std::max(pixelsPerSecond, 1e-6);
    const double power = std::pow(10.0, std::floor(std::log10(least)));
    for (const double factor : {1.0, 2.0, 5.0})
    {
        if (power * factor >= least)
        {
            return power * factor;
        }
    }
    return power * 10.0;
}
} // namespace

AnimationTimeline::AnimationTimeline(TimelineActions actions, QWidget* parent)
    : QWidget(parent)
    , m_actions(std::move(actions))
{
    setFocusPolicy(Qt::ClickFocus); // for Delete
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void AnimationTimeline::setAnimation(float seconds, std::vector<Assets::AnimationEventMark> events)
{
    if (seconds == m_seconds && events == m_events)
    {
        return;
    }
    m_seconds = seconds;
    m_events = std::move(events);
    m_drag = Drag::None;
    update();
    if (m_selected >= static_cast<int>(m_events.size()))
    {
        select(-1);
    }
}

void AnimationTimeline::setTime(float time)
{
    if (time != m_time)
    {
        m_time = time;
        update();
    }
}

void AnimationTimeline::setEditable(bool editable)
{
    if (editable != m_editable)
    {
        m_editable = editable;
        m_drag = Drag::None;
        update();
    }
}

void AnimationTimeline::select(int event)
{
    const int selected = event >= 0 && event < static_cast<int>(m_events.size()) ? event : -1;
    if (selected == m_selected)
    {
        return;
    }
    m_selected = selected;
    update();
    if (m_actions.select)
    {
        m_actions.select(m_selected);
    }
}

double AnimationTimeline::xOf(float time) const
{
    const double span = std::max(width() - 2 * c_margin, 1);
    return c_margin + (m_seconds > 0.0F ? static_cast<double>(time / m_seconds) * span : 0.0);
}

float AnimationTimeline::timeAt(double x) const
{
    const double span = std::max(width() - 2 * c_margin, 1);
    return static_cast<float>(std::clamp((x - c_margin) / span, 0.0, 1.0)) * m_seconds;
}

int AnimationTimeline::eventRow() const
{
    return c_rulerHeight + c_rowHeight / 2;
}

QSize AnimationTimeline::sizeHint() const
{
    return {420, c_rulerHeight + c_rowHeight};
}

QSize AnimationTimeline::minimumSizeHint() const
{
    return {120, c_rulerHeight + c_rowHeight};
}

int AnimationTimeline::eventAt(const QPointF& at) const
{
    if (at.y() < c_rulerHeight)
    {
        return -1;
    }
    int nearest = -1;
    double best = c_grab;
    for (std::size_t i = 0; i < m_events.size(); ++i)
    {
        const double distance = std::abs(xOf(m_events[i].time) - at.x());
        if (distance <= best)
        {
            best = distance;
            nearest = static_cast<int>(i);
        }
    }
    return nearest;
}

void AnimationTimeline::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing);
    const QPalette colors = palette();
    painter.fillRect(rect(), colors.color(QPalette::Base));
    if (!(m_seconds > 0.0F))
    {
        return;
    }
    const QColor text = colors.color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::Text);
    QColor line = text;
    line.setAlphaF(0.35F);
    const double perSecond = xOf(m_seconds) - xOf(0.0F);
    const double step = tickStep(perSecond / static_cast<double>(m_seconds), 56.0);
    const int ticks = static_cast<int>(static_cast<double>(m_seconds) / step * 5.0 + 1e-6);
    for (int i = 0; i <= ticks; ++i)
    {
        const double seconds = step * i / 5.0;
        const double x = xOf(static_cast<float>(seconds));
        const bool numbered = i % 5 == 0;
        painter.setPen(line);
        painter.drawLine(QPointF{x, static_cast<double>(numbered ? 14 : 19)}, QPointF{x, double{c_rulerHeight}});
        if (numbered)
        {
            painter.setPen(text);
            painter.drawText(QPointF{x + 3.0, 12.0}, QString::number(seconds, 'g', 4));
        }
    }
    painter.setPen(line);
    painter.drawLine(QPointF{xOf(0.0F), double{c_rulerHeight}}, QPointF{xOf(m_seconds), double{c_rulerHeight}});

    const QFontMetrics metrics{font()};
    const double row = eventRow();
    for (std::size_t i = 0; i < m_events.size(); ++i)
    {
        const bool chosen = static_cast<int>(i) == m_selected;
        const double x = xOf(chosen && m_drag == Drag::Event ? m_dragTime : m_events[i].time);
        painter.setPen(Qt::NoPen);
        painter.setBrush(chosen ? QColor::fromRgb(EditorColors::c_accentBright) : text);
        painter.drawPolygon(QPolygonF{{{x, row - 6.0}, {x + 6.0, row}, {x, row + 6.0}, {x - 6.0, row}}});
        // The name, as far as the next event leaves room; to the left at the right end.
        const double next = i + 1 < m_events.size() ? xOf(m_events[i + 1].time) - 8.0 : double(width());
        const QString name = QString::fromStdString(m_events[i].name);
        const double room = next - x - 10.0;
        painter.setPen(chosen ? QColor::fromRgb(EditorColors::c_accentBright) : text);
        painter.drawText(QPointF{x + 10.0, row + metrics.ascent() / 2.0 - 1.0},
                         metrics.elidedText(name, Qt::ElideRight, static_cast<int>(std::max(room, 0.0))));
    }
    const double x = xOf(std::clamp(m_time, 0.0F, m_seconds));
    painter.setPen(QPen{QColor::fromRgb(EditorColors::c_accent), 2.0});
    painter.drawLine(QPointF{x, 0.0}, QPointF{x, double(height())});
}

void AnimationTimeline::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !(m_seconds > 0.0F) || !m_editable)
    {
        return;
    }
    const int hit = eventAt(event->position());
    select(hit);
    if (hit >= 0)
    {
        m_drag = Drag::Event;
        m_dragTime = m_events[static_cast<std::size_t>(hit)].time;
        m_dragMoved = false;
        return;
    }
    if (event->position().y() < c_rulerHeight)
    {
        m_drag = Drag::Playhead;
        if (m_actions.scrub)
        {
            m_actions.scrub(timeAt(event->position().x()));
        }
    }
}

void AnimationTimeline::mouseMoveEvent(QMouseEvent* event)
{
    if (m_drag == Drag::Playhead && m_actions.scrub)
    {
        m_actions.scrub(timeAt(event->position().x()));
    }
    else if (m_drag == Drag::Event)
    {
        const double place = xOf(m_events[static_cast<std::size_t>(m_selected)].time);
        m_dragMoved = m_dragMoved || std::abs(event->position().x() - place) > 3.0; // not a shaky click
        if (m_dragMoved)
        {
            m_dragTime = timeAt(event->position().x());
            update();
        }
    }
}

void AnimationTimeline::mouseReleaseEvent(QMouseEvent* /*event*/)
{
    const Drag drag = std::exchange(m_drag, Drag::None);
    if (drag == Drag::Event && m_dragMoved && m_actions.move)
    {
        m_actions.move(m_selected, m_dragTime);
    }
    update();
}

void AnimationTimeline::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (m_editable && m_seconds > 0.0F && event->position().y() >= c_rulerHeight && eventAt(event->position()) < 0 &&
        m_actions.add)
    {
        m_actions.add(timeAt(event->position().x()));
    }
}

void AnimationTimeline::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Delete && m_editable && m_selected >= 0 && m_actions.remove)
    {
        m_actions.remove(m_selected);
        return;
    }
    QWidget::keyPressEvent(event);
}
} // namespace Meow2::Editor
