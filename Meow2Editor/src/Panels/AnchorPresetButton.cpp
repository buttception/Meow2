/// @file
/// @brief AnchorPresetButton (AnchorPresetButton.h).

#include "Panels/AnchorPresetButton.h"

#include <array>
#include <cmath>
#include <QApplication>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QVBoxLayout>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr std::array<QStringView, 4> c_columns{u"left", u"center", u"right", u"stretch"}; ///< Across, as Unity orders.
constexpr std::array<QStringView, 4> c_rows{u"top", u"middle", u"bottom", u"stretch"};    ///< Down.
constexpr int c_iconPixels = 28;                                                          ///< A preset's picture.

/// @brief Whether two anchors are the same (they come from a text file and float sums).
bool same(float a, float b)
{
    return std::abs(a - b) <= 1e-4F;
}
} // namespace

AnchorPresetButton::AnchorPresetButton(float anchorMinX, float anchorMinY, float anchorMaxX, float anchorMaxY,
                                       Chosen chosen, QWidget* parent)
    : QToolButton(parent)
    , m_chosen(std::move(chosen))
{
    setObjectName(u"AnchorPresets"_s);
    const QString column = columnOf(anchorMinX, anchorMaxX);
    const QString row = rowOf(anchorMinY, anchorMaxY);
    setIcon(presetIcon(column, row, c_iconPixels));
    setIconSize(QSize(c_iconPixels, c_iconPixels));
    setToolTip(u"Anchor presets: %1 %2. Click to choose; hold Shift to set the pivot too, Alt to set the position "
               u"too."_s.arg(column.isEmpty() ? u"custom"_s : column, row.isEmpty() ? u"custom"_s : row));
    connect(this, &QToolButton::clicked, this, &AnchorPresetButton::openPopup);
}

QString AnchorPresetButton::columnOf(float min, float max)
{
    if (same(min, 0.0F) && same(max, 1.0F))
    {
        return u"stretch"_s;
    }
    if (!same(min, max))
    {
        return {};
    }
    return same(min, 0.0F) ? u"left"_s : same(min, 0.5F) ? u"center"_s : same(min, 1.0F) ? u"right"_s : QString{};
}

QString AnchorPresetButton::rowOf(float min, float max)
{
    if (same(min, 0.0F) && same(max, 1.0F))
    {
        return u"stretch"_s;
    }
    if (!same(min, max))
    {
        return {};
    }
    // Anchors count up from the bottom; the rows are named from the top.
    return same(min, 1.0F) ? u"top"_s : same(min, 0.5F) ? u"middle"_s : same(min, 0.0F) ? u"bottom"_s : QString{};
}

QIcon AnchorPresetButton::presetIcon(const QString& column, const QString& row, int size)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    const double margin = size * 0.18;
    const QRectF parent(margin, margin, size - 2.0 * margin, size - 2.0 * margin);
    painter.setPen(QPen(QColor(0x8A, 0x8A, 0x92), 1.0));
    painter.drawRect(parent);
    // The anchors' positions across (x) and down (y), in the parent; stretch is both edges.
    const auto across = [&parent](double fraction)
    {
        return parent.left() + fraction * parent.width();
    };
    const auto down = [&parent](double fraction)
    {
        return parent.top() + fraction * parent.height();
    };
    const bool hasX = column == u"left" || column == u"center" || column == u"right" || column == u"stretch";
    const bool hasY = row == u"top" || row == u"middle" || row == u"bottom" || row == u"stretch";
    const std::array<double, 2> xs = column == u"stretch"  ? std::array{across(0.0), across(1.0)}
                                     : column == u"right"  ? std::array{across(1.0), across(1.0)}
                                     : column == u"center" ? std::array{across(0.5), across(0.5)}
                                                           : std::array{across(0.0), across(0.0)};
    const std::array<double, 2> ys = row == u"stretch"  ? std::array{down(0.0), down(1.0)}
                                     : row == u"bottom" ? std::array{down(1.0), down(1.0)}
                                     : row == u"middle" ? std::array{down(0.5), down(0.5)}
                                                        : std::array{down(0.0), down(0.0)};
    // The element: a grey box at the anchors, as wide as they stretch.
    const double box = size * 0.22;
    const double left = column == u"stretch" ? xs[0] + 2.0
                                             : xs[0] - box * (column == u"right"    ? 1.0
                                                              : column == u"center" ? 0.5
                                                                                    : 0.0);
    const double right = column == u"stretch" ? xs[1] - 2.0 : left + box;
    const double top = row == u"stretch" ? ys[0] + 2.0
                                         : ys[0] - box * (row == u"bottom"   ? 1.0
                                                          : row == u"middle" ? 0.5
                                                                             : 0.0);
    const double bottom = row == u"stretch" ? ys[1] - 2.0 : top + box;
    if (hasX && hasY)
    {
        painter.fillRect(QRectF(QPointF(left, top), QPointF(right, bottom)), QColor(0xC8, 0xC8, 0xD0));
    }
    // The anchors: red ticks along the parent's edges where they sit.
    painter.setPen(QPen(QColor(0xE0, 0x30, 0x30), 1.5));
    const double tick = margin * 0.9;
    if (hasX)
    {
        for (const double x : xs)
        {
            painter.drawLine(QPointF(x, parent.top() - tick), QPointF(x, parent.top()));
            painter.drawLine(QPointF(x, parent.bottom()), QPointF(x, parent.bottom() + tick));
        }
    }
    if (hasY)
    {
        for (const double y : ys)
        {
            painter.drawLine(QPointF(parent.left() - tick, y), QPointF(parent.left(), y));
            painter.drawLine(QPointF(parent.right(), y), QPointF(parent.right() + tick, y));
        }
    }
    painter.end();
    return QIcon(pixmap);
}

void AnchorPresetButton::choose(const QString& column, const QString& row, bool pivot, bool position)
{
    if (m_popup != nullptr)
    {
        m_popup->close();
    }
    if (m_chosen)
    {
        m_chosen(column, row, pivot, position);
    }
}

void AnchorPresetButton::openPopup()
{
    // A popup frame rather than a QMenu: a grid of icon buttons, closed by a choice or a click outside.
    m_popup = new QFrame(this, Qt::Popup);
    m_popup->setObjectName(u"AnchorPresetPopup"_s);
    m_popup->setAttribute(Qt::WA_DeleteOnClose);
    m_popup->setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(m_popup);
    layout->setContentsMargins(6, 6, 6, 6);
    auto* hint = new QLabel(u"Shift: also set pivot · Alt: also set position"_s, m_popup);
    hint->setStyleSheet(u"color: #8A8A92;"_s);
    layout->addWidget(hint);
    auto* grid = new QGridLayout();
    grid->setSpacing(2);
    for (std::size_t rowIndex = 0; rowIndex < c_rows.size(); ++rowIndex)
    {
        for (std::size_t columnIndex = 0; columnIndex < c_columns.size(); ++columnIndex)
        {
            const QString column = c_columns.at(columnIndex).toString();
            const QString row = c_rows.at(rowIndex).toString();
            auto* preset = new QToolButton(m_popup);
            preset->setObjectName(u"Anchor.%1.%2"_s.arg(column, row));
            preset->setIcon(presetIcon(column, row, c_iconPixels));
            preset->setIconSize(QSize(c_iconPixels, c_iconPixels));
            preset->setAutoRaise(true);
            preset->setToolTip(u"%1 %2"_s.arg(column, row));
            connect(preset, &QToolButton::clicked, this,
                    [this, column, row]
                    {
                        const Qt::KeyboardModifiers keys = QApplication::keyboardModifiers();
                        choose(column, row, keys.testFlag(Qt::ShiftModifier), keys.testFlag(Qt::AltModifier));
                    });
            grid->addWidget(preset, static_cast<int>(rowIndex), static_cast<int>(columnIndex));
        }
    }
    layout->addLayout(grid);
    connect(m_popup, &QObject::destroyed, this, [this] { m_popup = nullptr; });
    m_popup->adjustSize();
    m_popup->move(mapToGlobal(QPoint(0, height())));
    m_popup->show();
}
} // namespace Meow2::Editor
