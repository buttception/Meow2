/// @file
/// @brief ExportCommands (ExportCommands.h).

#include "Project/ExportCommands.h"

#include "Commands/CommandSchema.h"
#include "Project/SceneDocument.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Packaging/PlayerBuild.h>
#include <Meow2/Platform/FileSystem/PackageWriter.h>

#include <optional>
#include <string>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr QLatin1StringView c_export{"project.export"};
constexpr QLatin1StringView c_exportTo{"project.exportTo"};
constexpr QLatin1StringView c_exportState{"project.exportState"};
constexpr QLatin1StringView c_cancelExport{"project.cancelExport"};
constexpr QLatin1StringView c_exportInfo{"project.exportInfo"};

/// @brief A path as text, whatever characters it has (path::string() would go through Windows' code page).
QString pathText(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::filesystem::path pathFrom(const QString& text)
{
    return std::filesystem::path{text.toStdU16String()};
}
} // namespace

ExportCommands::ExportCommands(const ExportCommandsDeps& deps)
    : m_deps(deps)
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "export commands are registered once, by the one ExportCommands");
    };
    // One at a time, and not while the game runs: starting compiles the project's C# scripts, on this thread, with the
    // .NET host the running scripts use.
    const auto canStart = [this]
    {
        return !running() && !m_deps.document.playing();
    };
    QJsonObject level = propertySchema(u"integer"_s, u"zstd's compression level, 1 (fastest) to 22 (smallest); "
                                                     u"19 by default."_s);
    level.insert(u"minimum", 1);
    level.insert(u"maximum", 22);
    const QJsonObject installer = propertySchema(
        u"boolean"_s, u"Also build a Windows installer, '<name> <version>.msi' beside the folder, with the version and "
                      u"publisher of project.setGameDetails. Needs the WiX Toolset on this PC (project.exportInfo says "
                      u"whether it's there). Off by default."_s);
    const QJsonObject name =
        propertySchema(u"string"_s, u"The game's name: its executable, package and window title. The project's name by "
                                    u"default."_s);

    add({.name = c_export,
         .description =
             u"Exports the project as a game: a folder with the game's executable, its package, the files it needs "
             u"and, for a C# project, the .NET runtime. Zip it to give it to someone; nothing has to be installed. "
             u"Needs a start scene (project.setStartScene). It runs in the background: ask project.exportState until "
             u"it says finished or failed. An earlier export in the folder is replaced, keeping the game's settings "
             u"and logs. Files are packed as they are on disk: save the scene first."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s, .schema = name, .required = false},
              {.name = u"output"_s,
               .schema = propertySchema(u"string"_s, u"The game folder, relative to the project folder; Builds/<name> "
                                                     u"by default."_s),
               .required = false},
              {.name = u"level"_s, .schema = level, .required = false},
              {.name = u"installer"_s, .schema = installer, .required = false}}),
         .isEnabled = canStart},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const QString game = gameName(parameters);
            const QString output =
                parameters.contains(u"output") ? parameters.value(u"output").toString() : u"Builds/%1"_s.arg(game);
            // An empty or bad name makes a bad default folder; say what's wrong with the name.
            if (Result<void> named = Packaging::checkGameName(game.toStdString()); !named)
            {
                return Unexpected<Error>{named.error()};
            }
            if (Result<std::string> checked = m_deps.document.virtualPath(output, {}); !checked)
            {
                return Unexpected<Error>{checked.error()};
            }
            return start(game, m_deps.document.nativePath(output), parameters);
        });

    add({.name = c_exportTo,
         .description = u"As project.export, into any folder of the PC: the Export window's command."_s,
         .parameters = objectSchema({{.name = u"name"_s, .schema = name, .required = false},
                                     {.name = u"folder"_s,
                                      .schema = propertySchema(u"string"_s, u"The game folder, an absolute path."_s),
                                      .required = true},
                                     {.name = u"level"_s, .schema = level, .required = false},
                                     {.name = u"installer"_s, .schema = installer, .required = false}}),
         .isEnabled = canStart},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::filesystem::path folder = pathFrom(parameters.value(u"folder").toString());
            if (!folder.is_absolute())
            {
                return fail(ErrorCode::InvalidArgument, "choose a folder to export to (a full path)");
            }
            return start(gameName(parameters), folder, parameters);
        });

    add({.name = c_exportState,
         .description =
             u"How far the export is: state is none, packing (filesDone of files), copying, installer (being built), "
             u"finished (folder, "
             u"executable, bytes, packageBytes, dotnetVersion for a C# game, installer if one was asked for, warning "
             u"if it isn't one to give away yet) or failed (error)."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome> { return CommandOutcome{.result = state()}; });

    add({.name = c_cancelExport,
         .description = u"Stops the running export and leaves nothing behind: an earlier export stays as it was."_s,
         .isEnabled =
             [this]
         {
             return running();
         }},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            m_export->cancel();
            return CommandOutcome{};
        });

    add({.name = c_exportInfo,
         .description =
             u"What project.export would do: the default name and folder, the player it would ship (configuration, "
             u"and a warning if it's a Debug or outdated one), whether the scene has unsaved changes, the "
             u"game's version and publisher, and installerProblem if no installer can be built on this PC."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome> { return CommandOutcome{.result = info()}; });
}

ExportCommands::~ExportCommands()
{
    for (const QLatin1StringView name : {c_export, c_exportTo, c_exportState, c_cancelExport, c_exportInfo})
    {
        m_deps.commands.remove(QString{name});
    }
}

bool ExportCommands::running() const
{
    return m_export != nullptr && !m_export->finished();
}

QString ExportCommands::gameName(const QJsonObject& parameters) const
{
    return parameters.contains(u"name") ? parameters.value(u"name").toString()
                                        : QString::fromStdString(m_deps.document.project().name);
}

Result<CommandOutcome> ExportCommands::start(const QString& name, const std::filesystem::path& folder,
                                             const QJsonObject& parameters)
{
    Result<Packaging::PlayerChoice> player = Packaging::findPlayer(m_deps.playerFolder, getVersionString());
    if (!player)
    {
        return Unexpected<Error>{player.error()};
    }
    std::optional<Packaging::InstallerDetails> installer;
    if (parameters.value(u"installer").toBool())
    {
        // Before the project gets an ID it may not need.
        if (Result<std::filesystem::path> tool = Packaging::findInstallerTool(); !tool)
        {
            return Unexpected<Error>{tool.error()};
        }
        Result<Packaging::InstallerDetails> details = m_deps.document.installerDetails(m_deps.ids);
        if (!details)
        {
            return Unexpected<Error>{details.error()};
        }
        installer = std::move(*details);
    }
    Packaging::GamePackageDesc package = m_deps.document.packageDesc();
    package.compressionLevel = parameters.value(u"level").toInt(FileSystem::c_defaultPackageCompressionLevel);
    Result<std::unique_ptr<Packaging::GameExport>> started =
        Packaging::GameExport::start(m_deps.files,
                                     {.package = std::move(package),
                                      .projectRoot = m_deps.document.projectFolder(),
                                      .name = name.toStdString(),
                                      .folder = folder,
                                      .player = std::move(*player),
                                      .installer = std::move(installer)},
                                     m_deps.log);
    if (!started)
    {
        return Unexpected<Error>{started.error()};
    }
    m_export = std::move(*started);
    m_folder = pathText(folder.lexically_normal().make_preferred());
    return CommandOutcome{.result = state()};
}

QJsonObject ExportCommands::state() const
{
    if (m_export == nullptr)
    {
        return {{u"state"_s, u"none"_s}};
    }
    const Packaging::GameExportProgress progress = m_export->progress();
    QJsonObject answer{{u"folder"_s, m_folder},
                       {u"filesDone"_s, static_cast<qint64>(progress.filesDone)},
                       {u"files"_s, static_cast<qint64>(progress.files)}};
    if (!m_export->finished())
    {
        answer.insert(u"state", progress.stage == Packaging::GameExportStage::Packing     ? u"packing"_s
                                : progress.stage == Packaging::GameExportStage::Installer ? u"installer"_s
                                                                                          : u"copying"_s);
        return answer;
    }
    const Result<Packaging::GameExportReport>& report = m_export->wait(); // it has ended: returns at once
    if (!report)
    {
        answer.insert(u"state", u"failed"_s);
        answer.insert(u"cancelled", report.error().code == ErrorCode::Cancelled);
        answer.insert(u"error", QString::fromStdString(report.error().message));
        return answer;
    }
    answer.insert(u"state", u"finished"_s);
    answer.insert(u"executable", pathText(report->executable));
    answer.insert(u"bytes", static_cast<qint64>(report->size));
    answer.insert(u"packageBytes", static_cast<qint64>(report->package.packageSize));
    if (!report->dotnetVersion.empty())
    {
        answer.insert(u"dotnetVersion", QString::fromStdString(report->dotnetVersion));
    }
    if (!report->installer.empty())
    {
        answer.insert(u"installer", pathText(report->installer));
    }
    if (!report->warning.empty())
    {
        answer.insert(u"warning", QString::fromStdString(report->warning));
    }
    return answer;
}

QJsonObject ExportCommands::info() const
{
    const QString name = gameName({});
    const QString output = u"Builds/%1"_s.arg(name);
    QJsonObject answer{{u"name"_s, name},
                       {u"output"_s, output},
                       {u"folder"_s, pathText(m_deps.document.nativePath(output).make_preferred())},
                       {u"unsavedChanges"_s, m_deps.document.hasUnsavedChanges()}};
    const Packaging::ProjectFile& project = m_deps.document.project();
    answer.insert(u"version", project.gameVersion.empty() ? QString{Packaging::c_defaultGameVersion.data()}
                                                          : QString::fromStdString(project.gameVersion));
    answer.insert(u"publisher", QString::fromStdString(project.publisher));
    if (const Result<std::filesystem::path> tool = Packaging::findInstallerTool(); !tool)
    {
        answer.insert(u"installerProblem", QString::fromStdString(tool.error().message));
    }
    if (const Result<Packaging::PlayerChoice> player = Packaging::findPlayer(m_deps.playerFolder, getVersionString());
        player)
    {
        answer.insert(u"player", QString::fromStdString(player->build.configuration));
        if (!player->warning.empty())
        {
            answer.insert(u"warning", QString::fromStdString(player->warning));
        }
    }
    else
    {
        answer.insert(u"warning", QString::fromStdString(player.error().message));
    }
    return answer;
}
} // namespace Meow2::Editor
