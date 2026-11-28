/// @file
/// @brief TextureViewerDock (TextureViewerDock.h).

#include "Panels/TextureViewerDock.h"

#include <algorithm>
#include <cmath>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The zoom's limits.
constexpr double c_minZoom = 1.0 / 16.0;
constexpr double c_maxZoom = 32.0;
/// @brief The checkerboard's square size behind transparent texels, in screen pixels.
constexpr int c_checker = 8;

/// @brief Bytes for people: "1.5 MiB".
QString bytesText(double bytes)
{
    const std::array<const char*, 4> units{"B", "KiB", "MiB", "GiB"};
    std::size_t unit = 0;
    while (bytes >= 1024.0 && unit + 1 < units.size())
    {
        bytes /= 1024.0;
        ++unit;
    }
    return unit == 0 ? QString::number(bytes, 'f', 0) + u" B"_s
                     : QString::number(bytes, 'f', 1) + u' ' + QString::fromLatin1(units[unit]);
}
} // namespace

TextureViewerDock::TextureViewerDock(EditorCommandRegistry& commands, QString texture,
                                     std::function<std::uint64_t()> revision, Log::Logger& log, QWidget* parent)
    : QDockWidget(u"Texture"_s, parent)
    , m_commands(commands)
    , m_texture(std::move(texture))
    , m_revision(std::move(revision))
    , m_log(log)
{
    setObjectName(u"Texture "_s + m_texture); // unique, so QMainWindow::saveState() can tell the viewers apart
    setAttribute(Qt::WA_DeleteOnClose);
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(6, 6, 6, 6);

    // The controls: channels, mip, zoom.
    auto* bar = new QHBoxLayout();
    const std::array<QString, 4> names{u"R"_s, u"G"_s, u"B"_s, u"A"_s};
    for (std::size_t c = 0; c < 4; ++c)
    {
        auto* button = new QToolButton(content);
        button->setText(names[c]);
        button->setCheckable(true);
        button->setChecked(true);
        button->setToolTip(u"Show the %1 channel (one channel alone shows as grey)"_s.arg(names[c]));
        connect(button, &QToolButton::toggled, this, [this] { showPicture(); });
        m_channels[c] = button;
        bar->addWidget(button);
    }
    bar->addSpacing(12);
    bar->addWidget(new QLabel(u"Mip"_s, content));
    m_mips = new QComboBox(content);
    connect(m_mips, &QComboBox::currentIndexChanged, this,
            [this]
            {
                if (!m_updating)
                {
                    showPicture();
                }
            });
    bar->addWidget(m_mips);
    bar->addStretch(1);
    const auto zoomButton = [&](const QString& text, const QString& tip, std::function<void()> action)
    {
        auto* button = new QToolButton(content);
        button->setText(text);
        button->setToolTip(tip);
        connect(button, &QToolButton::clicked, this, std::move(action));
        bar->addWidget(button);
    };
    zoomButton(u"−"_s, u"Zoom out (Ctrl + wheel)"_s, [this] { setZoom(m_zoom / 2.0); });
    m_zoomLabel = new QLabel(content);
    m_zoomLabel->setMinimumWidth(48);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    bar->addWidget(m_zoomLabel);
    zoomButton(u"+"_s, u"Zoom in (Ctrl + wheel)"_s, [this] { setZoom(m_zoom * 2.0); });
    zoomButton(u"1:1"_s, u"One texel per screen pixel"_s, [this] { setZoom(1.0); });
    zoomButton(u"Fit"_s, u"Fit the texture in the window"_s,
               [this]
               {
                   if (!m_picture.isNull())
                   {
                       const QSize room = m_scroll->viewport()->size();
                       setZoom(std::min(static_cast<double>(room.width()) / m_picture.width(),
                                        static_cast<double>(room.height()) / m_picture.height()));
                   }
               });
    layout->addLayout(bar);

    // The picture, in a scroll area that drags to pan.
    m_scroll = new QScrollArea(content);
    m_scroll->setAlignment(Qt::AlignCenter);
    m_image = new QLabel(m_scroll);
    m_image->setObjectName(u"TexturePicture"_s);
    m_scroll->setWidget(m_image);
    m_scroll->viewport()->installEventFilter(this);
    m_image->installEventFilter(this);
    layout->addWidget(m_scroll, 1);

    // What it is, and how it's cooked.
    m_info = new QLabel(content);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_info);
    auto* settings = new QFormLayout();
    m_kind = new QComboBox(content);
    m_kind->addItem(u"Colour (sRGB)"_s, u"color"_s);
    m_kind->addItem(u"Data (linear)"_s, u"data"_s);
    m_kind->addItem(u"Normal map"_s, u"normalMap"_s);
    m_kind->setToolTip(u"Colour: base colour and emissive. Data: roughness, metallic, occlusion. Normal map: kept as X "
                       u"and Y (BC5 when compressed)."_s);
    settings->addRow(u"Kind"_s, m_kind);
    m_compress = new QCheckBox(u"Compress (BC7, BC5 for normal maps)"_s, content);
    m_compress->setToolTip(u"A quarter of the memory; slow to cook in Debug builds"_s);
    settings->addRow(QString{}, m_compress);
    m_mipmaps = new QCheckBox(u"Mipmaps"_s, content);
    m_mipmaps->setToolTip(u"Smaller copies for far away; off for UI and pixel art"_s);
    settings->addRow(QString{}, m_mipmaps);
    layout->addLayout(settings);
    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] { applySettings(); });
    connect(m_compress, &QCheckBox::toggled, this, [this] { applySettings(); });
    connect(m_mipmaps, &QCheckBox::toggled, this, [this] { applySettings(); });
    setWidget(content);
    setMinimumSize(260, 260);
    load();
}

void TextureViewerDock::refresh()
{
    const std::uint64_t revision = m_revision ? m_revision() : 0;
    if (revision != m_shownRevision)
    {
        load();
    }
}

void TextureViewerDock::load()
{
    m_shownRevision = m_revision ? m_revision() : 0;
    const Result<QJsonValue> info = m_commands.execute(u"texture.info", {{u"texture"_s, m_texture}});
    if (!info)
    {
        m_info->setText(u"Can't be shown: "_s + QString::fromStdString(info.error().message));
        MEOW2_LOG_WARN(m_log, "texture.info: {}", info.error());
        return;
    }
    const QJsonObject object = info->toObject();
    const QString path = object.value(u"path").toString();
    setWindowTitle(path.section(u'/', -1));
    setToolTip(path);
    m_updating = true;
    const int mip = std::max(0, m_mips->currentIndex());
    m_mips->clear();
    const QJsonArray mips = object.value(u"mips").toArray();
    for (qsizetype i = 0; i < mips.size(); ++i)
    {
        const QJsonArray size = mips[i].toArray();
        m_mips->addItem(u"%1: %2 × %3"_s.arg(i).arg(size[0].toInt()).arg(size[1].toInt()));
    }
    m_mips->setCurrentIndex(std::min(mip, static_cast<int>(mips.size()) - 1));
    const QJsonObject settings = object.value(u"settings").toObject();
    m_kind->setCurrentIndex(std::max(0, m_kind->findData(settings.value(u"kind").toString())));
    m_compress->setChecked(settings.value(u"compress").toBool());
    m_mipmaps->setChecked(settings.value(u"mipmaps").toBool());
    m_updating = false;
    m_info->setText(u"%1 × %2   %3   %4 mips   %5 on the GPU"_s.arg(object.value(u"width").toInt())
                        .arg(object.value(u"height").toInt())
                        .arg(object.value(u"format").toString())
                        .arg(mips.size())
                        .arg(bytesText(object.value(u"bytes").toDouble())));
    showPicture();
}

void TextureViewerDock::showPicture()
{
    QString channels;
    const QString letters = u"rgba"_s;
    for (std::size_t c = 0; c < 4; ++c)
    {
        if (m_channels[c]->isChecked())
        {
            channels += letters[static_cast<qsizetype>(c)];
        }
    }
    if (channels.isEmpty())
    {
        m_picture = {};
        showZoomed();
        return;
    }
    const Result<QJsonValue> image =
        m_commands.execute(u"texture.image", {{u"texture"_s, m_texture},
                                              {u"mip"_s, std::max(0, m_mips->currentIndex())},
                                              {u"channels"_s, channels},
                                              {u"maxSize"_s, 8192}});
    if (!image)
    {
        MEOW2_LOG_WARN(m_log, "texture.image: {}", image.error());
        return;
    }
    const QByteArray png = QByteArray::fromBase64(image->toObject().value(u"png").toString().toLatin1());
    m_picture = QImage::fromData(png, "PNG").convertToFormat(QImage::Format_RGBA8888);
    showZoomed();
}

void TextureViewerDock::showZoomed()
{
    m_zoomLabel->setText(m_zoom >= 1.0 ? u"%1×"_s.arg(m_zoom, 0, 'g', 3) : u"1/%1×"_s.arg(std::round(1.0 / m_zoom)));
    if (m_picture.isNull())
    {
        m_image->clear();
        return;
    }
    const QSize size(std::max(1, static_cast<int>(std::lround(m_picture.width() * m_zoom))),
                     std::max(1, static_cast<int>(std::lround(m_picture.height() * m_zoom))));
    QPixmap shown(size);
    QPainter painter(&shown);
    // A checkerboard behind, so transparent texels show as transparent.
    for (int y = 0; y < size.height(); y += c_checker)
    {
        for (int x = 0; x < size.width(); x += c_checker)
        {
            painter.fillRect(x, y, c_checker, c_checker,
                             ((x / c_checker + y / c_checker) % 2) == 0 ? QColor(0x2A, 0x2A, 0x2E)
                                                                        : QColor(0x3A, 0x3A, 0x40));
        }
    }
    // Magnified texels as squares (nearest), minified smoothly.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
    painter.drawImage(QRect(QPoint(0, 0), size), m_picture);
    painter.end();
    m_image->setPixmap(shown);
    m_image->resize(size);
}

void TextureViewerDock::setZoom(double zoom)
{
    m_zoom = std::clamp(zoom, c_minZoom, c_maxZoom);
    showZoomed();
}

void TextureViewerDock::applySettings()
{
    if (m_updating)
    {
        return;
    }
    const Result<QJsonValue> set =
        m_commands.execute(u"texture.setSettings", {{u"texture"_s, m_texture},
                                                    {u"kind"_s, m_kind->currentData().toString()},
                                                    {u"compress"_s, m_compress->isChecked()},
                                                    {u"mipmaps"_s, m_mipmaps->isChecked()}});
    if (!set)
    {
        MEOW2_LOG_WARN(m_log, "texture.setSettings: {}", set.error());
    }
    load();
}

bool TextureViewerDock::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Wheel)
    {
        const auto* wheel = static_cast<QWheelEvent*>(event);
        if ((wheel->modifiers() & Qt::ControlModifier) != 0)
        {
            setZoom(wheel->angleDelta().y() > 0 ? m_zoom * 1.25 : m_zoom / 1.25);
            return true;
        }
    }
    else if (event->type() == QEvent::MouseButtonPress)
    {
        const auto* press = static_cast<QMouseEvent*>(event);
        if (press->button() == Qt::LeftButton || press->button() == Qt::MiddleButton)
        {
            m_dragging = true;
            m_dragFrom = press->globalPosition().toPoint();
            return true;
        }
    }
    else if (event->type() == QEvent::MouseMove && m_dragging)
    {
        const QPoint at = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        const QPoint moved = at - m_dragFrom;
        m_dragFrom = at;
        m_scroll->horizontalScrollBar()->setValue(m_scroll->horizontalScrollBar()->value() - moved.x());
        m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->value() - moved.y());
        return true;
    }
    else if (event->type() == QEvent::MouseButtonRelease && m_dragging)
    {
        m_dragging = false;
        return true;
    }
    return QDockWidget::eventFilter(watched, event);
}
} // namespace Meow2::Editor
