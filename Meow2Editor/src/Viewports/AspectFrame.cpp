/// @file
/// @brief AspectFrame (AspectFrame.h).

#include "Viewports/AspectFrame.h"

#include <algorithm>
#include <cmath>
#include <QPalette>
#include <QStringList>

namespace Meow2::Editor
{
double parseAspectRatio(const QString& name)
{
    const QStringList parts = name.split(u':');
    if (parts.size() != 2)
    {
        return 0.0;
    }
    const int width = parts[0].toInt(); // 0 if it isn't a number
    const int height = parts[1].toInt();
    return width > 0 && height > 0 ? static_cast<double>(width) / height : 0.0;
}

QSize fitAspectRatio(const QSize& room, double ratio)
{
    QSize size = room;
    if (ratio > 0.0)
    {
        if (room.width() > room.height() * ratio)
        {
            size.setWidth(static_cast<int>(std::lround(room.height() * ratio)));
        }
        else
        {
            size.setHeight(static_cast<int>(std::lround(room.width() / ratio)));
        }
    }
    return size.expandedTo({1, 1});
}

AspectFrame::AspectFrame(QWidget* parent)
    : QWidget(parent)
{
    QPalette bars = palette();
    bars.setColor(QPalette::Window, Qt::black);
    setPalette(bars);
    setAutoFillBackground(true);
}

void AspectFrame::setContent(QWidget* content)
{
    m_content = content;
    m_content->setParent(this);
    setMinimumSize(m_content->minimumSize());
    place();
}

void AspectFrame::setRatio(double ratio)
{
    if (ratio != m_ratio)
    {
        m_ratio = ratio;
        place();
    }
}

void AspectFrame::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    place();
}

void AspectFrame::place()
{
    if (m_content == nullptr)
    {
        return;
    }
    // A minimum size of its own would break the shape in a small frame; the frame has it instead.
    m_content->setMinimumSize(1, 1);
    const QSize fitted = fitAspectRatio(size(), m_ratio);
    m_content->setGeometry(QRect{{(width() - fitted.width()) / 2, (height() - fitted.height()) / 2}, fitted});
}
} // namespace Meow2::Editor
