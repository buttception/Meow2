/// @file
/// @brief PlayMode (PlayMode.h).

#include "Editing/PlayMode.h"

#include <format>
#include <optional>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <span>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief Strings as a JSON array.
QJsonArray jsonStrings(std::span<const std::string> strings)
{
    QJsonArray array;
    for (const std::string& string : strings)
    {
        array.append(QString::fromStdString(string));
    }
    return array;
}
} // namespace

PlayMode::PlayMode(const PlayModeDeps& deps)
    : m_deps(deps)
{
    registerCommands();
}

PlayMode::~PlayMode()
{
    if (playing())
    {
        static_cast<void>(stop());
    }
    for (const auto* name : {u"play.start", u"play.stop", u"play.pause", u"play.resume", u"play.state"})
    {
        m_deps.commands.remove(QStringView{name});
    }
}

Result<void> PlayMode::start()
{
    if (playing())
    {
        return fail(ErrorCode::InvalidArgument, "already playing");
    }
    if (m_deps.physics == nullptr)
    {
        return fail(ErrorCode::Unsupported, "this editor runs without physics");
    }
    Result<std::string> snapshot = m_deps.world.snapshot();
    if (!snapshot)
    {
        return Unexpected<Error>{snapshot.error()};
    }
    // What plays is the engine's GameSession, the same one Meow2Player runs; the editor adds the snapshot, the
    // paused undo history and the commands.
    Result<std::unique_ptr<Game::GameSession>> session = Game::GameSession::start(
        {.world = m_deps.world,
         .jobs = m_deps.jobs,
         .log = m_deps.log,
         .physics = m_deps.physics,
         .physics2D = m_deps.physics2D,
         .input = m_deps.input,
         .dotnet = m_deps.dotnet,
         .audio = m_deps.audio,
         .sounds = m_deps.sounds,
         .projectLanguage = m_deps.projectLanguage ? m_deps.projectLanguage() : std::nullopt,
         .compiledScripts = {},
         .reloadScripts = true,
         // An input field's Ctrl+C and Ctrl+X: the game UI has no clipboard of its own, so the editor's is used.
         .copyText = [](std::string_view text)
         {
             QGuiApplication::clipboard()->setText(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
         }});
    if (!session)
    {
        return Unexpected<Error>{session.error()};
    }
    m_snapshot = std::move(*snapshot);
    m_session = std::move(*session);
    m_warnings = m_session->warnings();
    m_seconds = 0.0;
    m_deps.history.setPaused(true);
    return {};
}

Result<void> PlayMode::stop()
{
    if (!playing())
    {
        return fail(ErrorCode::InvalidArgument, "not playing");
    }
    m_seconds = m_session->seconds();
    // The scripts' onDestroy runs on the played scene, then the bodies (which point into it) go, before it's replaced.
    m_session.reset();
    m_deps.history.setPaused(false);
    if (Result<void> restored = m_deps.world.restore(m_snapshot); !restored)
    {
        MEOW2_LOG_ERROR(m_deps.log, "Stop: the scene from before Play can't be read back; keeping the played one: {}",
                        restored.error());
        return restored;
    }
    m_snapshot.clear();
    MEOW2_LOG_INFO(m_deps.log, "Stop: the scene is back as it was ({:.1f} s played)", m_seconds);
    return {};
}

Result<void> PlayMode::setPaused(bool paused)
{
    if (!playing())
    {
        return fail(ErrorCode::InvalidArgument, "not playing");
    }
    m_session->setPaused(paused);
    return {};
}

void PlayMode::fixedUpdate(float seconds)
{
    if (playing())
    {
        m_session->fixedUpdate(seconds);
        // No markChanged(): the docks would rebuild every step. The viewports gather transforms every frame anyway.
    }
    // The fixed-step key presses are used up (techstack §9): a Space pressed before Play mustn't jump at its start.
    if (m_deps.input != nullptr)
    {
        m_deps.input->endFixedStep();
    }
}

void PlayMode::update(float seconds)
{
    if (playing())
    {
        m_session->update(seconds);
    }
    else
    {
        // Not playing, the UI's clicks are dropped: they'd all arrive at once at the next Play.
        static_cast<void>(m_deps.world.takeUiEvents());
    }
}

void PlayMode::registerCommands()
{
    EditorCommandRegistry& commands = m_deps.commands;
    [[maybe_unused]] const Result<void> started = commands.add(
        {.name = u"play.start"_s,
         .description = u"Plays the scene: its RigidBody and Collider components simulate and its Script components "
                        u"run until play.stop, which "
                        u"puts the scene back as it was. Undo and the scene file commands are off meanwhile."_s,
         .isEnabled =
             [this]
         {
             return !playing();
         }},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            if (Result<void> result = start(); !result)
            {
                return Unexpected<Error>{result.error()};
            }
            QJsonArray warnings;
            for (const std::string& warning : m_warnings)
            {
                warnings.append(QString::fromStdString(warning));
            }
            return CommandOutcome{.result = QJsonObject{{u"bodies"_s, static_cast<qint64>(m_session->bodies())},
                                                        {u"bodies2D"_s, static_cast<qint64>(bodies2D())},
                                                        {u"warnings"_s, warnings}}};
        });
    [[maybe_unused]] const Result<void> stopped =
        commands.add({.name = u"play.stop"_s,
                      .description = u"Stops playing and puts the scene back as it was before play.start."_s,
                      .isEnabled =
                          [this]
                      {
                          return playing();
                      }},
                     [this](const QJsonObject&) -> Result<CommandOutcome>
                     {
                         if (Result<void> result = stop(); !result)
                         {
                             return Unexpected<Error>{result.error()};
                         }
                         return CommandOutcome{};
                     });
    // Pause and resume as two commands, not a toggle: an agent saying "pause" twice gets a paused scene.
    const auto pauseCommand = [this, &commands](QString name, QString description, bool pause)
    {
        [[maybe_unused]] const Result<void> added =
            commands.add({.name = std::move(name),
                          .description = std::move(description),
                          .isEnabled =
                              [this, pause]
                          {
                              return playing() && paused() != pause;
                          }},
                         [this, pause](const QJsonObject&) -> Result<CommandOutcome>
                         {
                             if (Result<void> result = setPaused(pause); !result)
                             {
                                 return Unexpected<Error>{result.error()};
                             }
                             return CommandOutcome{};
                         });
    };
    pauseCommand(u"play.pause"_s,
                 u"Pauses playing: the physics stops and the scene stays as it is until play.resume (play.stop still "
                 u"puts it back as it was before play.start)."_s,
                 true);
    pauseCommand(u"play.resume"_s, u"Resumes playing after play.pause."_s, false);
    [[maybe_unused]] const Result<void> state = commands.add(
        {.name = u"play.state"_s,
         .description =
             u"Whether the scene is playing and paused, for how many seconds, how many physics bodies and script "
             u"instances it has (and how many stopped after an error), the scripts' errors with file and line, and "
             u"what couldn't be simulated."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray warnings;
            for (const std::string& warning : m_warnings)
            {
                warnings.append(QString::fromStdString(warning));
            }
            return CommandOutcome{
                .result = QJsonObject{
                    {u"playing"_s, playing()},
                    {u"paused"_s, paused()},
                    {u"seconds"_s, playing() ? m_session->seconds() : m_seconds},
                    {u"bodies"_s, playing() ? static_cast<qint64>(m_session->bodies()) : qint64{0}},
                    {u"bodies2D"_s, static_cast<qint64>(bodies2D())},
                    {u"scripts"_s, static_cast<qint64>(playing() ? m_session->scriptInstances() : 0)},
                    {u"scriptsStopped"_s, static_cast<qint64>(playing() ? m_session->stoppedScripts() : 0)},
                    {u"scriptErrors"_s, playing() ? jsonStrings(m_session->scriptErrors()) : QJsonArray{}},
                    {u"voices"_s, static_cast<qint64>(m_deps.audio != nullptr ? m_deps.audio->stats().voices : 0)},
                    {u"warnings"_s, warnings}}};
        });
}
} // namespace Meow2::Editor
