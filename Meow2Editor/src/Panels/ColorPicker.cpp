/// @file
/// @brief The editor's colour picker (ColorPicker.h).

#include "Panels/ColorPicker.h"

#include <Meow2/Math/Color.h>

#include <algorithm>
#include <QBoxLayout>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPainter>
#include <QPointer>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief How many times brighter than a screen's white a linear colour is; 1 if it isn't.
double brightnessOf(const QJsonArray& linear)
{
    return std::max({1.0, linear.at(0).toDouble(), linear.at(1).toDouble(), linear.at(2).toDouble()});
}
} // namespace

QColor shownColor(const QJsonArray& linear)
{
    const double brightness = brightnessOf(linear);
    const auto encoded = [&](qsizetype i)
    {
        const double channel = std::clamp(linear.at(i).toDouble() / brightness, 0.0, 1.0);
        return std::clamp(Math::linearToSrgb(static_cast<float>(channel)), 0.0F, 1.0F);
    };
    return QColor::fromRgbF(encoded(0), encoded(1), encoded(2),
                            static_cast<float>(std::clamp(linear.at(3).toDouble(1.0), 0.0, 1.0)));
}

void pickColor(QWidget& parent, const QJsonArray& before, ColorPickOptions options, bool& open,
               const std::function<void(const QJsonArray&)>& preview,
               const std::function<void(const QJsonArray&)>& commit)
{
    // On the heap and watched: the parent deletes it with itself, even while exec() runs.
    const QPointer<QColorDialog> dialog = new QColorDialog(&parent);
    dialog->setWindowTitle(u"Colour"_s);
    dialog->setOption(QColorDialog::DontUseNativeDialog); // the brightness goes into Qt's own
    dialog->setOption(QColorDialog::ShowAlphaChannel, options.alpha);
    dialog->setCurrentColor(shownColor(before));
    const QColor start = dialog->currentColor(); // as the dialog rounds it

    QDoubleSpinBox* brightness = nullptr;
    if (auto* layout = qobject_cast<QBoxLayout*>(dialog->layout()); layout != nullptr && options.brightness)
    {
        auto* row = new QHBoxLayout();
        auto* label = new QLabel(u"Brightness"_s, dialog);
        brightness = new QDoubleSpinBox(dialog);
        brightness->setObjectName(u"ColorBrightness"_s);
        brightness->setRange(1.0, 1e6);
        brightness->setDecimals(3);
        brightness->setSingleStep(0.5);
        brightness->setPrefix(u"× "_s);
        brightness->setToolTip(u"Above 1 the colour is brighter than white and glows, where the scene has bloom"_s);
        brightness->setValue(brightnessOf(before));
        label->setBuddy(brightness);
        row->addWidget(label);
        row->addWidget(brightness);
        row->addStretch();
        layout->insertLayout(layout->count() - 1, row); // above OK and Cancel
    }
    const double startScale = brightness != nullptr ? brightness->value() : 1.0;

    const auto chosen = [dialog, brightness, before, start, startScale]
    {
        const QColor now = dialog->currentColor();
        const double wanted = brightness != nullptr ? brightness->value() : brightnessOf(before);
        const double old = brightnessOf(before);
        QJsonArray linear;
        if (now.rgb() == start.rgb())
        {
            // The same colour, so its exact numbers, as bright as asked.
            const double scale = brightness != nullptr && wanted != startScale ? wanted / old : 1.0;
            for (qsizetype i = 0; i < 3; ++i)
            {
                linear.append(before.at(i).toDouble() * scale);
            }
        }
        else
        {
            for (const float channel : {now.redF(), now.greenF(), now.blueF()})
            {
                linear.append(static_cast<double>(Math::srgbToLinear(channel)) * wanted);
            }
        }
        linear.append(now.alpha() == start.alpha() ? before.at(3).toDouble(1.0) : static_cast<double>(now.alphaF()));
        return linear;
    };
    bool previewed = false;
    const auto show = [&preview, &previewed, chosen]
    {
        previewed = true;
        preview(chosen());
    };
    QObject::connect(dialog.data(), &QColorDialog::currentColorChanged, dialog.data(), show);
    if (brightness != nullptr)
    {
        QObject::connect(brightness, &QDoubleSpinBox::valueChanged, dialog.data(), show);
    }

    open = true;
    const bool accepted = dialog->exec() == QDialog::Accepted;
    if (dialog.isNull())
    {
        return; // the parent went away, and `open` with it
    }
    open = false;
    const QJsonArray now = chosen();
    delete dialog.data();
    if (accepted && now != before)
    {
        commit(now);
    }
    else if (previewed)
    {
        preview(before);
    }
}

ColorSwatch::ColorSwatch(const QJsonArray& linear, QWidget* parent)
    : QPushButton(parent)
    , m_color(shownColor(linear))
{
    setFixedWidth(28);
    setToolTip(u"Pick a colour"_s);
    setCursor(Qt::PointingHandCursor);
}

void ColorSwatch::setColor(const QJsonArray& linear)
{
    m_color = shownColor(linear);
    update();
}

void ColorSwatch::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    const QRect inside = rect().adjusted(1, 1, -1, -1);
    if (m_color.alpha() < 255)
    {
        constexpr int c_square = 5;
        painter.setClipRect(inside);
        for (int y = 0; y * c_square < height(); ++y)
        {
            for (int x = 0; x * c_square < width(); ++x)
            {
                painter.fillRect(x * c_square, y * c_square, c_square, c_square,
                                 (x + y) % 2 == 0 ? QColor(0x99, 0x99, 0x99) : QColor(0x55, 0x55, 0x55));
            }
        }
        painter.setClipping(false);
    }
    QColor fill = m_color;
    if (!isEnabled())
    {
        fill.setAlpha(fill.alpha() / 3);
    }
    painter.fillRect(inside, fill);
    painter.setPen(isEnabled() && (hasFocus() || underMouse()) ? QColor(0xE5, 0x48, 0x4D) : QColor(0x34, 0x34, 0x3A));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
}
} // namespace Meow2::Editor
