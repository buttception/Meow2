#pragma once

/// @file
/// @brief AudioDock: the buses (volume, level, ducking, effects) and the voices playing, live.

#include "Commands/EditorCommandRegistry.h"

#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonObject>

class QLabel;
class QTableWidget;

namespace Meow2::Editor
{
/// @brief A debug dock that shows what the audio system is doing: each bus with its volume, its level now (fade
///        times ducking), whether it's ducked and its effects; and every voice with its sound, bus, volume, pitch,
///        placement and time.
///
/// It reads the `audio.state` query (so an agent sees the same), at most ten times a second, only while visible.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class AudioDock final : public QDockWidget
{
public:
    /// @brief The dock; refresh() fills it.
    /// @param commands Runs the `audio.state` query.
    /// @param parent   The main window.
    explicit AudioDock(EditorCommandRegistry& commands, QWidget* parent = nullptr);

    /// @brief Shows the latest state, at most ten times a second, and only while the dock can be seen.
    /// @param force Refresh now, whatever the time and visibility (tests).
    void refresh(bool force = false);

    /// @brief The bus table (tests).
    /// @return Name, volume, level, ducked, effects; one row per bus.
    [[nodiscard]] const QTableWidget& busTable() const
    {
        return *m_buses;
    }

    /// @brief The voice table (tests).
    /// @return One row per voice playing.
    [[nodiscard]] const QTableWidget& voiceTable() const
    {
        return *m_voices;
    }

private:
    /// @brief Fills the tables from an `audio.state` answer.
    void show(const QJsonObject& state);

    EditorCommandRegistry& m_commands;
    QElapsedTimer m_sinceRefresh;     ///< Time since the last refresh; invalid before the first.
    QLabel* m_status = nullptr;       ///< Output, voices, paused; or why there's no sound.
    QTableWidget* m_buses = nullptr;  ///< Bus, volume, level, ducked, effects.
    QTableWidget* m_voices = nullptr; ///< Sound, bus, volume, pitch, place, time.
};
} // namespace Meow2::Editor
