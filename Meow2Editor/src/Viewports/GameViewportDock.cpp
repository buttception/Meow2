/// @file
/// @brief GameViewportDock (GameViewportDock.h).

#include "Viewports/GameViewportDock.h"

#include "Commands/EditorSettings.h"
#include "Viewports/AspectFrame.h"
#include "ViewportWidget.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A drop-down's name in the toolbar. It gives way when the window is narrow, so the dock can still be small.
QLabel* toolbarLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent); // Qt parent–child ownership
    label->setMinimumWidth(1);
    return label;
}
} // namespace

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
    toolbar->addWidget(toolbarLabel(u"Aspect"_s, content));
    m_aspect = new QComboBox(content);
    m_aspect->setObjectName(u"AspectRatio"_s);
    m_aspect->setToolTip(u"The game's shape: free fills the window, the others keep width:height."_s);
    for (const char* const name : c_gameAspectRatios)
    {
        const QString ratio = QString::fromLatin1(name);
        m_aspect->addItem(ratio == u"free" ? u"Free"_s : ratio, ratio);
    }
    toolbar->addWidget(m_aspect);
    toolbar->addSpacing(12);
    toolbar->addWidget(toolbarLabel(u"Render scale"_s, content));
    m_scale = new QComboBox(content);
    m_scale->setObjectName(u"RenderScale"_s);
    m_scale->setToolTip(u"Draw the game smaller and scale it up, for less GPU load."_s);
    for (const int percent : c_scales)
    {
        m_scale->addItem(QString::number(percent) + u" %"_s, percent);
    }
    toolbar->addWidget(m_scale);
    toolbar->addSpacing(12);
    toolbar->addWidget(toolbarLabel(u"Anti-aliasing"_s, content));
    m_antiAliasing = new QComboBox(content);
    m_antiAliasing->setObjectName(u"AntiAliasing"_s);
    m_antiAliasing->setToolTip(u"Smooth edges within each frame. FXAA is cheap and works in 2D; MSAA takes several "
                               u"samples per pixel, so thin lines stay whole, but leaves out ambient occlusion, screen "
                               u"reflections and ray-traced shadows. Upscaling smooths edges itself."_s);
    m_antiAliasing->addItem(u"Off"_s, u"off"_s);
    m_antiAliasing->addItem(u"FXAA"_s, u"fxaa"_s);
    m_antiAliasing->addItem(u"MSAA 2x"_s, u"msaa2"_s);
    m_antiAliasing->addItem(u"MSAA 4x"_s, u"msaa4"_s);
    m_antiAliasing->addItem(u"MSAA 8x"_s, u"msaa8"_s);
    toolbar->addWidget(m_antiAliasing);
    toolbar->addSpacing(12);
    toolbar->addWidget(toolbarLabel(u"Upscaling"_s, content));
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
    m_frame = new AspectFrame(content);
    m_viewport = new ViewportWidget(m_frame);
    m_viewport->setObjectName(u"GameViewport"_s);
    m_frame->setContent(m_viewport);
    layout->addWidget(m_frame, 1);
    setWidget(content);
}

void GameViewportDock::showAspectRatio(const QString& name)
{
    const QSignalBlocker block{m_aspect};
    m_aspect->setCurrentIndex(m_aspect->findData(name));
    m_frame->setRatio(parseAspectRatio(name));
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

void GameViewportDock::showAntiAliasing(const QString& name)
{
    const QSignalBlocker block{m_antiAliasing};
    m_antiAliasing->setCurrentIndex(m_antiAliasing->findData(name));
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
    m_antiAliasing->setEnabled(!on);
}
} // namespace Meow2::Editor
