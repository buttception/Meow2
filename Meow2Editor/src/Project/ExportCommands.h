#pragma once

/// @file
/// @brief ExportCommands: the commands that export the open project as a game folder (`project.export` and the ones
///        around it), so the Export window and MCP agents do it the same way.

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Packaging/GameExporter.h>

#include <filesystem>
#include <memory>
#include <QJsonObject>
#include <QString>

namespace Meow2
{
class UuidGenerator;
} // namespace Meow2

namespace Meow2::FileSystem
{
class FileSystem;
} // namespace Meow2::FileSystem

namespace Meow2::Editor
{
class SceneDocument;

/// @brief What ExportCommands works with. Plain data; everything must outlive it.
struct ExportCommandsDeps
{
    EditorCommandRegistry& commands;    ///< Where its commands are registered.
    SceneDocument& document;            ///< The project: what is packed, and the folder paths are checked against.
    FileSystem::FileSystem& files;      ///< Reads the project while it's packed.
    UuidGenerator& ids;                 ///< Makes the game's ID with its first installer.
    Log::Logger& log;                   ///< What happened.
    std::filesystem::path playerFolder; ///< The editor's own folder: where a player is looked for (findPlayer()).
};

/// @brief Exports the project, one export at a time, in the background.
///
/// - `project.export` (action: `name`, `output`, `level`, `installer`): starts an export into a folder of the project.
/// - `project.exportTo` (action: `name`, `folder`, `level`, `installer`): the same into any folder; the window's, not
///   offered to agents, which stay inside the project (techstack §20).
/// - `project.exportState` (query): how far it is, then what it made or why it failed.
/// - `project.cancelExport` (action): stops it; nothing is left behind.
/// - `project.exportInfo` (query): the defaults, the player that would be shipped, and whether this PC can build
///   installers.
///
/// An export takes seconds to minutes, so the action only starts it and the caller asks `project.exportState` until
/// it says `finished` or `failed`. Nothing here is undoable: it writes files, not the scene.
/// @par Thread safety
/// Not thread-safe; the editor's main thread only. The export's own thread is inside Packaging::GameExport.
/// @par Lifetime
/// Everything in ExportCommandsDeps must outlive it. Destroying it cancels a running export and waits for it.
class ExportCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit ExportCommands(const ExportCommandsDeps& deps);

    /// @brief Removes the commands and cancels a running export.
    ~ExportCommands();

    ExportCommands(const ExportCommands&) = delete;            ///< Not copyable: its commands capture it.
    ExportCommands& operator=(const ExportCommands&) = delete; ///< Not copyable: its commands capture it.

private:
    /// @brief Starts an export into a folder, if none is running.
    Result<CommandOutcome> start(const QString& name, const std::filesystem::path& folder,
                                 const QJsonObject& parameters);
    /// @brief The `name` parameter, or the project's name.
    [[nodiscard]] QString gameName(const QJsonObject& parameters) const;
    /// @brief `project.exportState`'s answer.
    [[nodiscard]] QJsonObject state() const;
    /// @brief `project.exportInfo`'s answer.
    [[nodiscard]] QJsonObject info() const;
    /// @brief Whether an export is under way.
    [[nodiscard]] bool running() const;

    ExportCommandsDeps m_deps;
    std::unique_ptr<Packaging::GameExport> m_export; ///< The running or last one; null before the first.
    QString m_folder;                                ///< Where m_export writes, as a native path.
};
} // namespace Meow2::Editor
