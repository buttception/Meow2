#pragma once

/// @file
/// @brief ExportDialog: the window that exports the project as a game (File → Export game…).

#include "Commands/EditorCommandRegistry.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;

namespace Meow2::Editor
{
/// @brief A non-modal window: the game's name, its folder, how hard to compress, whether to build an installer,
///        then how the export goes.
///
/// It only runs commands (`project.setGameDetails`, `project.exportTo`, `project.cancelExport`) and shows what
/// `project.exportState` says, so it also follows an export an agent started. Errors, such as a C# script that doesn't
/// compile, are shown in it.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every QWidget.
/// @par Lifetime
/// The registry must outlive it.
class ExportDialog final : public QDialog
{
public:
    /// @brief Builds the window, empty until prepare().
    /// @param commands Where the export commands run.
    /// @param parent   Owning widget, usually the main window.
    explicit ExportDialog(EditorCommandRegistry& commands, QWidget* parent = nullptr);

    /// @brief Fills in the project's defaults and the player that will be shipped; called when the window is shown.
    ///        A name and folder typed for this project stay.
    void prepare();

    /// @brief Shows how the export goes; the main window calls it every frame while the window is open.
    void refresh();

private:
    /// @brief Starts the export, or shows why it can't.
    void start();
    /// @brief Enables the version and publisher while an installer is wanted.
    void updateInstallerFields();
    /// @brief Enables what can be used now and shows or hides the progress.
    void showRunning(bool running);

    EditorCommandRegistry& m_commands;
    QString m_defaultFolder;    ///< The project's default folder, so another project's gets noticed.
    QString m_shownState;       ///< The last state shown, so a finished export isn't laid out every frame.
    bool m_canInstall = false;  ///< This PC can build installers.
    bool m_running = false;     ///< An export is under way.
    bool m_folderTyped = false; ///< The user chose the folder: it no longer follows the name.
    bool m_startFailed = false; ///< The status shows why the last start was refused, not the export's state.
    // Owned by Qt (parent–child); the object names are for tests.
    QLineEdit* m_name;        ///< "name".
    QLineEdit* m_folder;      ///< "folder".
    QPushButton* m_browse;    ///< "browse".
    QComboBox* m_compression; ///< "compression": its data is the zstd level.
    QCheckBox* m_installer;   ///< "installer": also build an .msi.
    QLineEdit* m_version;     ///< "version": the game's, for the installer.
    QLineEdit* m_publisher;   ///< "publisher": the installer's.
    QLabel* m_note;           ///< "note": the player's warning, unsaved changes.
    QProgressBar* m_progress; ///< "progress".
    QLabel* m_status;         ///< "status": how it goes, or the error.
    QPushButton* m_open;      ///< "open": the finished game's folder.
    QPushButton* m_cancel;    ///< "cancel": while it runs.
    QPushButton* m_export;    ///< "export".
};
} // namespace Meow2::Editor
