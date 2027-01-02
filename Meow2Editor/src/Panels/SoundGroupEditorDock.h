#pragma once

/// @file
/// @brief SoundGroupEditorDock: one sound group's editor: its sounds, how one is picked, its variations, a preview.

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>

#include <cstdint>
#include <functional>
#include <QDockWidget>
#include <QJsonObject>
#include <QString>

class QComboBox;
class QDoubleSpinBox;
class QListWidget;

namespace Meow2::Editor
{
/// @brief A dock editing one `.m2soundgroup` through `soundGroup.info` and `soundGroup.set` (undoable), and playing
///        it with `sound.preview`: everything through commands, so it changes nothing itself.
///
/// - **Sounds:** the list; Add asks for sound files in the project, Remove drops the selected ones.
/// - **Pick:** random, random without repeating the last, in sequence, or shuffled.
/// - **Variation:** volume and pitch, 0 to 1: each play is up to that much louder or quieter, and higher or lower.
/// - **Play:** plays the group once, a different pick each time.
///
/// It refreshes when `revision` changes (an undo, an agent's edit).
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
class SoundGroupEditorDock final : public QDockWidget
{
public:
    /// @brief An editor for one sound group.
    /// @param commands   Runs the sound-group commands.
    /// @param soundGroup Its path, relative to the project folder.
    /// @param revision   Counts edits to assets (AssetCommands::revision()); a change shows the group again.
    /// @param chooseSounds Asks the user for sound files (project-relative paths); unset in tests.
    /// @param log        Receives commands that fail.
    /// @param parent     Qt owner, usually the main window.
    SoundGroupEditorDock(EditorCommandRegistry& commands, QString soundGroup, std::function<std::uint64_t()> revision,
                         std::function<QStringList()> chooseSounds, Log::Logger& log, QWidget* parent = nullptr);

    SoundGroupEditorDock(const SoundGroupEditorDock&) = delete;            ///< A widget.
    SoundGroupEditorDock& operator=(const SoundGroupEditorDock&) = delete; ///< A widget.

    /// @brief Shows the group again if an asset changed since the last refresh (called every frame while visible).
    void refresh();

    /// @brief The sound group edited.
    /// @return Its project-relative path.
    [[nodiscard]] const QString& soundGroup() const
    {
        return m_soundGroup;
    }

private:
    /// @brief Reads `soundGroup.info` into the widgets.
    void load();

    /// @brief Runs `soundGroup.set` with the given fields, logging a failure.
    void set(QJsonObject fields);

    /// @brief The sound paths now in the list.
    [[nodiscard]] QStringList sounds() const;

    EditorCommandRegistry& m_commands;
    QString m_soundGroup;
    std::function<std::uint64_t()> m_revision;
    std::function<QStringList()> m_chooseSounds;
    Log::Logger& m_log;
    std::uint64_t m_shownRevision = UINT64_MAX; ///< The revision last shown; none at first.
    bool m_loading = false;                     ///< Set while load() fills the widgets, so they issue no commands.
    QListWidget* m_list = nullptr;
    QComboBox* m_pick = nullptr;
    QDoubleSpinBox* m_volumeVariation = nullptr;
    QDoubleSpinBox* m_pitchVariation = nullptr;
};
} // namespace Meow2::Editor
