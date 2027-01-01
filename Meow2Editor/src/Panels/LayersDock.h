#pragma once

/// @file
/// @brief LayersDock: the project's collision layers and which of them collide.

#include "Commands/EditorCommandRegistry.h"

#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QString>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace Meow2::Editor
{
/// @brief A dock listing the project's collision layers; for the selected one, a tick beside every layer it collides
///        with.
///
/// It only runs `physics.*Layer*` commands, so every change can be undone and an agent can do the same. While the game
/// runs the layers can only be looked at.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class LayersDock final : public QDockWidget
{
public:
    /// @brief The dock; refresh() fills it.
    /// @param commands Runs the commands.
    /// @param parent   The main window.
    explicit LayersDock(EditorCommandRegistry& commands, QWidget* parent = nullptr);

    LayersDock(const LayersDock&) = delete;            ///< A widget.
    LayersDock& operator=(const LayersDock&) = delete; ///< A widget.

    /// @brief Shows the project's layers when they changed; looks for them a few times a second, and only while the
    ///        dock can be seen.
    /// @param force Look now, whatever the time and visibility (tests).
    void refresh(bool force = false);

private:
    /// @brief Shows the selected layer's ticks.
    void showSelected();
    /// @brief The selected layer's name, or empty.
    [[nodiscard]] QString selected() const;
    /// @brief The layers one passes through, as shown.
    [[nodiscard]] QJsonArray ignoredBy(const QString& layer) const;
    /// @brief Adds the layer named in the field.
    void addLayer();
    /// @brief Makes the selected layer collide with another, or pass through it.
    void setCollides(const QString& other, bool collides);
    /// @brief Runs a command, shows why it failed, and looks at the layers again.
    void run(const QString& command, const QJsonObject& parameters);

    EditorCommandRegistry& m_commands;
    QElapsedTimer m_sinceRefresh;      ///< Time since the last look; invalid before the first.
    QJsonArray m_shown;                ///< What the lists show.
    bool m_editable = true;            ///< Not while the game runs.
    QString m_select;                  ///< The layer to select at the next show (just added).
    QLineEdit* m_name = nullptr;       ///< A new layer's name.
    QPushButton* m_add = nullptr;      ///< Adds it.
    QPushButton* m_remove = nullptr;   ///< Removes the selected one.
    QListWidget* m_layers = nullptr;   ///< The layers.
    QLabel* m_caption = nullptr;       ///< Whose ticks they are.
    QListWidget* m_collides = nullptr; ///< A tick per layer.
    QLabel* m_message = nullptr;       ///< Why the last change failed.
};
} // namespace Meow2::Editor
