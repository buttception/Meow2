#pragma once

/// @file
/// @brief GameViewportDock: the dock that shows the game through its main camera, with its aspect ratio, render
///        scale and upscaling.

#include <QDockWidget>

class QComboBox;

namespace Meow2::Editor
{
class AspectFrame;
class ViewportWidget;

/// @brief The game viewport's dock: a native viewport widget under a small toolbar with its aspect ratio, the render
///        scale (100, 75, 50 or 25 %) and the upscaling that can replace it.
///
/// The drop-downs only *ask*: choosing a value runs `viewport.setAspectRatio`, `viewport.setRenderScale` or
/// `viewport.setUpscaling` (the main window connects them), and the show functions put the settings back into them, so
/// an agent's change over MCP shows here too.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every QWidget.
class GameViewportDock final : public QDockWidget
{
public:
    /// @brief The render scales the drop-down offers, in percent.
    static constexpr int c_scales[] = {100, 75, 50, 25};

    /// @brief Creates the dock with its viewport and drop-down.
    /// @param parent Owning widget, usually the main window.
    explicit GameViewportDock(QWidget* parent = nullptr);

    /// @brief The game viewport.
    /// @return The widget, owned by the dock.
    [[nodiscard]] ViewportWidget& viewport()
    {
        return *m_viewport;
    }

    /// @brief The aspect ratio's drop-down (each item's data is its name in commands).
    /// @return The combo box, owned by the dock.
    [[nodiscard]] QComboBox& aspectRatioBox()
    {
        return *m_aspect;
    }

    /// @brief Shows an aspect ratio in the drop-down without emitting a change, and gives the viewport that shape.
    /// @param name `free`, or one like `16:9`.
    void showAspectRatio(const QString& name);

    /// @brief The render-scale drop-down (each item's data is its percentage).
    /// @return The combo box, owned by the dock.
    [[nodiscard]] QComboBox& renderScaleBox()
    {
        return *m_scale;
    }

    /// @brief Shows a render scale in the drop-down without emitting a change.
    /// @param percent 25 to 100; a value the list doesn't offer is added.
    void showRenderScale(int percent);

    /// @brief The anti-aliasing drop-down (each item's data is its name in commands).
    /// @return The combo box, owned by the dock.
    [[nodiscard]] QComboBox& antiAliasingBox()
    {
        return *m_antiAliasing;
    }

    /// @brief Shows the anti-aliasing without emitting a change.
    /// @param name `off`, `fxaa`, `msaa2`, `msaa4` or `msaa8`.
    void showAntiAliasing(const QString& name);

    /// @brief The upscaling method's drop-down (each item's data is its name in commands).
    /// @return The combo box, owned by the dock.
    [[nodiscard]] QComboBox& upscalingBox()
    {
        return *m_upscaling;
    }

    /// @brief The upscaling quality's drop-down (each item's data is its name in commands).
    /// @return The combo box, owned by the dock.
    [[nodiscard]] QComboBox& upscalingQualityBox()
    {
        return *m_quality;
    }

    /// @brief Shows the upscaling without emitting a change. While it's on, it decides the scene's size, so the render
    ///        scale and the anti-aliasing are greyed out; while it's off, its quality is.
    /// @param method  `off`, `taa` or `fsr`.
    /// @param quality `native`, `quality`, `balanced`, `performance` or `ultraPerformance`.
    void showUpscaling(const QString& method, const QString& quality);

private:
    ViewportWidget* m_viewport; ///< Owned by Qt (parent–child).
    AspectFrame* m_frame;       ///< Around the viewport; owned by Qt.
    QComboBox* m_aspect;        ///< Owned by Qt.
    QComboBox* m_scale;         ///< Owned by Qt.
    QComboBox* m_antiAliasing;  ///< Owned by Qt.
    QComboBox* m_upscaling;     ///< Owned by Qt.
    QComboBox* m_quality;       ///< Owned by Qt.
};
} // namespace Meow2::Editor
