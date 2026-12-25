/// @file
/// @brief GameViewportDock (GameViewportDock.h).

#include "Viewports/GameViewportDock.h"

#include "ViewportWidget.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

GameViewportDock::GameViewportDock(QWidget* parent)
    : QDockWidget(u"Game"_s, parent)
{
    setObjectName(u"GameDock"_s);      // QMainWindow::saveState() keys docks by object name
    auto* content = new QWidget(this); // Qt parent–child ownership throughout
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* toolbar = new QHBoxLayout();
    toolbar->setContentsMargins(6, 4, 6, 4);
    toolbar->addWidget(new QLabel(u"Render scale"_s, content));
    m_scale = new QComboBox(content);
    m_scale->setObjectName(u"RenderScale"_s);
    m_scale->setToolTip(u"Draw the game smaller and scale it up, for less GPU load."_s);
    for (const int percent : c_scales)
    {
        m_scale->addItem(QString::number(percent) + u" %"_s, percent);
    }
    toolbar->addWidget(m_scale);
    toolbar->addSpacing(12);
    toolbar->addWidget(new QLabel(u"Upscaling"_s, content));
    m_upscaling = new QComboBox(content);
    m_upscaling->setObjectName(u"Upscaling"_s);
    m_upscaling->setToolTip(u"Draw the game smaller and rebuild it at full size from several frames, with smooth "
                            u"edges. TAA is the engine's own; FSR is AMD's and runs on most GPUs. 3D scenes only."_s);
    m_upscaling->addItem(u"Off"_s, u"off"_s);
    m_upscaling->addItem(u"TAA"_s, u"taa"_s);
    m_upscaling->addItem(u"FSR"_s, u"fsr"_s);
    toolbar->addWidget(m_upscaling);
    m_quality = new QComboBox(content);
    m_quality->setObjectName(u"UpscalingQuality"_s);
    m_quality->setToolTip(u"How large the scene is drawn: smaller is faster, larger is sharper."_s);
    m_quality->addItem(u"Native (100 %)"_s, u"native"_s);
    m_quality->addItem(u"Quality (67 %)"_s, u"quality"_s);
    m_quality->addItem(u"Balanced (59 %)"_s, u"balanced"_s);
    m_quality->addItem(u"Performance (50 %)"_s, u"performance"_s);
    m_quality->addItem(u"Ultra performance (33 %)"_s, u"ultraPerformance"_s);
    toolbar->addWidget(m_quality);
    toolbar->addStretch(1);
    layout->addLayout(toolbar);
    m_viewport = new ViewportWidget(content);
    m_viewport->setObjectName(u"GameViewport"_s);
    layout->addWidget(m_viewport, 1);
    setWidget(content);
}

void GameViewportDock::showRenderScale(int percent)
{
    const QSignalBlocker block{m_scale};
    int index = m_scale->findData(percent);
    if (index < 0)
    {
        m_scale->addItem(QString::number(percent) + u" %"_s, percent); // a value set from the settings window
        index = m_scale->count() - 1;
    }
    m_scale->setCurrentIndex(index);
}

void GameViewportDock::showUpscaling(const QString& method, const QString& quality)
{
    const QSignalBlocker blockMethod{m_upscaling};
    const QSignalBlocker blockQuality{m_quality};
    m_upscaling->setCurrentIndex(m_upscaling->findData(method));
    m_quality->setCurrentIndex(m_quality->findData(quality));
    const bool on = method != u"off";
    m_quality->setEnabled(on);
    m_scale->setEnabled(!on);
}
} // namespace Meow2::Editor
