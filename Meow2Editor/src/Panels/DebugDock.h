#pragma once

/// @file
/// @brief DebugDock: the editor viewport's rendering debug tools (debug views, wireframes, frozen culling, the grid).

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/RenderDebug.h>

#include <QDockWidget>
#include <QJsonObject>
#include <QString>
#include <utility>
#include <vector>

class QCheckBox;
class QGridLayout;
class QLabel;
class QRadioButton;
class QToolButton;

namespace Meow2::Editor
{
/// @brief A dock with the editor viewport's debug tools: a button per debug view, grouped (Geometry, Surface,
///        Material, Lighting), the wireframe mode, frozen culling and its frustum, and the ground grid.
///
/// Every click runs a `debug.*` command, and refresh() shows what `debug.state` says, so a change from MCP shows here
/// too. A 2D scene shows only the buttons of views that say something about sprites. A view made by a debug-only pass
/// (Position) has a dashed outline, as in Meow2Renderer.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class DebugDock final : public QDockWidget
{
public:
    /// @brief The dock and its buttons.
    /// @param commands Runs the `debug.*` commands and the `debug.state` query.
    /// @param log      Receives failed commands.
    /// @param parent   The main window.
    DebugDock(EditorCommandRegistry& commands, Log::Logger& log, QWidget* parent = nullptr);

    /// @brief Shows the current state, if it changed since the last call.
    void refresh();

private:
    /// @brief Runs a command; a failure is logged.
    void run(const QString& command, const QJsonObject& parameters);

    /// @brief Shows the views a 2D or 3D scene offers, with their names there, and closes the gaps between them.
    void offerViews(bool twoD);

    /// @brief Sets the buttons from a `debug.state` answer.
    void show(const QJsonObject& state);

    EditorCommandRegistry& m_commands;
    Log::Logger& m_log;
    QJsonObject m_shown; ///< The state the buttons show.
    /// @brief A view's button and where it's placed; Qt owns them.
    struct ViewButton
    {
        const Renderer::DebugViewEntry* entry = nullptr; ///< Its view.
        QToolButton* button = nullptr;                   ///< Its button.
        QGridLayout* grid = nullptr;                     ///< Its group's buttons.
        QLabel* group = nullptr;                         ///< Its group's label.
    };
    std::vector<ViewButton> m_views;                            ///< In menu order.
    std::vector<std::pair<QString, QRadioButton*>> m_wireframe; ///< By mode name.
    std::vector<std::pair<QString, QRadioButton*>> m_overlay;   ///< The same for the performance overlay.
    QCheckBox* m_freeze = nullptr;
    QCheckBox* m_showFrustum = nullptr;
    QCheckBox* m_occlusion = nullptr;
    QCheckBox* m_levels = nullptr;
    QCheckBox* m_grid = nullptr;
    QLabel* m_hint = nullptr;   ///< How to read the chosen view.
    QLabel* m_failed = nullptr; ///< Shown when a debug pipeline couldn't be built.
};
} // namespace Meow2::Editor
