/// @file
/// @brief PlayMode (PlayMode.h).

#include "Editing/PlayMode.h"

#include "Commands/CommandSchema.h"
#include "Editing/BehaviorJson.h"
#include "Editing/NavigationCommands.h"

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Ai/BehaviorRunner.h>

#include <algorithm>
#include <format>
#include <optional>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <span>
#include <utility>
#include <vector>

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
    registerBehaviorState();
}

PlayMode::~PlayMode()
{
    if (playing())
    {
        static_cast<void>(stop());
    }
    for (const auto* name : {u"play.start", u"play.stop", u"play.pause", u"play.resume", u"play.state",
                             u"behaviorTree.state", u"behaviorTree.characters"})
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
    m_actions = Input::InputActions{m_deps.inputActions ? m_deps.inputActions() : std::vector<Input::InputAction>{}};
    const PlayedProject project = m_deps.project ? m_deps.project() : PlayedProject{};
    if (m_deps.files != nullptr && !project.folder.empty())
    {
        // In the project, not in the player's folder: easy to find and delete, and apart from the exported game's.
        m_saves = std::make_unique<Scripting::SaveFiles>(*m_deps.files, project.folder / "Saves");
    }
    Game::GameSessionDeps session{
        .world = m_deps.world,
        .jobs = m_deps.jobs,
        .log = m_deps.log,
        .physics = m_deps.physics,
        .physics2D = m_deps.physics2D,
        .input = m_deps.input,
        .actions = &m_actions,
        .collisionLayers =
            m_deps.collisionLayers ? m_deps.collisionLayers() : std::vector<Physics::CollisionLayerDesc>{},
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
        }};
    Result<std::unique_ptr<Game::GameRun>> run = Game::GameRun::start(
        {.session = std::move(session),
         .freshGpu = m_deps.freshGpu,
         .gpuLoading = m_deps.gpuLoading,
         .saves = m_saves.get(),
         .project = project.mount,
         .startScene = project.scene.empty() ? std::string{} : project.mount + "/" + project.scene,
         .startText = *snapshot,
         .loadingScene = project.loadingScene,
         .sessionChanged = [this](Game::GameSession* playingScene)
         {
             if (m_deps.navigation != nullptr)
             {
                 m_deps.navigation->setSession(playingScene != nullptr ? &playingScene->navigation() : nullptr,
                                               playingScene != nullptr ? &playingScene->flight() : nullptr);
             }
             if (playingScene != nullptr)
             {
                 m_warnings = playingScene->warnings();
             }
         }});
    if (!run)
    {
        m_saves.reset();
        return Unexpected<Error>{run.error()};
    }
    m_snapshot = std::move(*snapshot);
    m_run = std::move(*run);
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
    m_seconds = m_run->seconds();
    const bool sceneChanged = m_run->sceneChanges() > 0;
    // The scripts' onDestroy runs on the played scene, then the bodies (which point into it) go, before it's replaced.
    if (m_deps.navigation != nullptr)
    {
        m_deps.navigation->setSession(nullptr);
    }
    m_run.reset();
    m_saves.reset();
    m_deps.history.setPaused(false);
    if (Result<void> restored = sceneChanged ? reopen() : m_deps.world.restore(m_snapshot); !restored)
    {
        MEOW2_LOG_ERROR(m_deps.log, "Stop: the scene from before Play can't be read back; keeping the played one: {}",
                        restored.error());
        return restored;
    }
    m_snapshot.clear();
    MEOW2_LOG_INFO(m_deps.log, "Stop: the scene is back as it was ({:.1f} s played)", m_seconds);
    return {};
}

Result<void> PlayMode::reopen()
{
    // The played game replaced the scene and its models: read them again, not only the entities.
    Result<Game::GameWorld::LoadedScenePtr> loaded =
        m_deps.world.loadSceneText(m_snapshot, "the scene from before Play");
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    Game::GameWorld::readModels(**loaded, m_deps.world.assets(), m_deps.log, &m_deps.jobs);
    static_cast<void>(m_deps.world.showScene(std::move(*loaded), m_deps.freshGpu)); // its warnings are logged
    return {};
}

Result<void> PlayMode::setPaused(bool paused)
{
    if (!playing())
    {
        return fail(ErrorCode::InvalidArgument, "not playing");
    }
    m_run->session()->setPaused(paused);
    return {};
}

std::string PlayMode::playedScene() const
{
    const std::string& path = m_run->scene();
    return path.substr(path.find('/') + 1); // without the project's mount
}

void PlayMode::fixedUpdate(float seconds)
{
    if (playing())
    {
        m_run->fixedUpdate(seconds);
        // No markChanged(): the docks would rebuild every step. The viewports gather transforms every frame anyway.
    }
    // The fixed-step key presses are used up (techstack §9): a Space pressed before Play mustn't jump at its start.
    // Not in a freeze frame: no step ran, so a press waits for the next one that does.
    const Game::GameSession* session = m_run ? m_run->session() : nullptr;
    if (m_deps.input != nullptr && (session == nullptr || !session->frozen()))
    {
        m_deps.input->endFixedStep();
    }
}

void PlayMode::update(float seconds)
{
    if (playing())
    {
        m_run->update(seconds);
        if (m_run->ended())
        {
            // game.quit, or a scene that couldn't start: the same Stop as the button's, so the UI follows it.
            if (const Result<QJsonValue> stopped = m_deps.commands.execute(u"play.stop"_s); !stopped)
            {
                MEOW2_LOG_ERROR(m_deps.log, "The game ended, but Stop failed: {}", stopped.error());
            }
        }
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
            return CommandOutcome{.result = QJsonObject{{u"bodies"_s, static_cast<qint64>(m_run->session()->bodies())},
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
             u"Whether the scene is playing and paused, for how many seconds, which scene it's in (scripts can change "
             u"it), how many physics bodies and script "
             u"instances it has (and how many stopped after an error), how many behaviour trees run, the scripts' "
             u"errors with file and line, and "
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
                    {u"seconds"_s, playing() ? m_run->seconds() : m_seconds},
                    {u"scene"_s, playing() ? QString::fromStdString(playedScene()) : QString{}},
                    {u"bodies"_s, playing() ? static_cast<qint64>(m_run->session()->bodies()) : qint64{0}},
                    {u"bodies2D"_s, static_cast<qint64>(bodies2D())},
                    {u"scripts"_s, static_cast<qint64>(playing() ? m_run->session()->scriptInstances() : 0)},
                    {u"behaviorTrees"_s, static_cast<qint64>(playing() ? m_run->session()->behaviorTrees() : 0)},
                    {u"scriptsStopped"_s, static_cast<qint64>(playing() ? m_run->session()->stoppedScripts() : 0)},
                    {u"scriptErrors"_s, playing() ? jsonStrings(m_run->session()->scriptErrors()) : QJsonArray{}},
                    {u"voices"_s, static_cast<qint64>(m_deps.audio != nullptr ? m_deps.audio->stats().voices : 0)},
                    {u"warnings"_s, warnings}}};
        });
}

void PlayMode::registerBehaviorState()
{
    [[maybe_unused]] const Result<void> listed = m_deps.commands.add(
        {.name = u"behaviorTree.characters"_s,
         .description = u"The playing entities that run a behaviour tree, also as a sub-tree of theirs: ID and name, "
                        u"sorted by name. Empty when not playing."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"behaviorTree"_s,
                                      .schema = propertySchema(u"string"_s, u"The tree's asset ID; any tree if "
                                                                            u"missing."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            AssetId wanted;
            if (parameters.contains(u"behaviorTree"))
            {
                const Result<Uuid> uuid = Uuid::parse(parameters.value(u"behaviorTree").toString().toStdString());
                const Result<AssetId> id =
                    uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
                if (!id)
                {
                    return Unexpected<Error>{id.error()};
                }
                wanted = *id;
            }
            std::vector<std::pair<QString, QString>> found; // name, ID
            const Scene::Scene& scene = m_deps.world.scene();
            for (const entt::entity entity : scene.registry().view<Ai::BehaviorTreeComponent>())
            {
                const Ai::BehaviorRunner* runner = playing() ? m_run->session()->behaviorOf(entity) : nullptr;
                if (runner == nullptr || (wanted.isValid() && std::ranges::find(runner->tree()->trees, wanted) ==
                                                                  runner->tree()->trees.end()))
                {
                    continue;
                }
                const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
                found.emplace_back(name != nullptr ? QString::fromStdString(name->name) : QString{},
                                   QString::fromStdString(scene.idOf(entity).uuid().toString()));
            }
            std::ranges::sort(found);
            QJsonArray characters;
            for (const auto& [name, id] : found)
            {
                characters.append(QJsonObject{{u"id"_s, id}, {u"name"_s, name}});
            }
            return CommandOutcome{.result = QJsonObject{{u"characters"_s, characters}}};
        });
    [[maybe_unused]] const Result<void> added = m_deps.commands.add(
        {.name = u"behaviorTree.state"_s,
         .description =
             u"What a playing entity's behaviour tree does: its blackboard; every node (the root first, sub-trees "
             u"included) with its file's asset ID and node ID, the indices of its children, its status (inactive, "
             u"running, success, failure, interrupted: how it stands or last ended), when it last ran and how often; "
             u"and the latest events (a node started or ended), oldest first. Times are the tree's seconds."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema(
             {{.name = u"id"_s, .schema = propertySchema(u"string"_s, u"The entity's ID."_s), .required = true}}),
         .isEnabled =
             [this]
         {
             return playing();
         }},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::string text = parameters.value(u"id").toString().toStdString();
            const Result<Uuid> uuid = Uuid::parse(text);
            const Result<EntityId> id =
                uuid ? EntityId::fromUuid(*uuid) : Result<EntityId>{Unexpected<Error>{uuid.error()}};
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            const Scene::Scene& scene = m_deps.world.scene();
            const std::optional<entt::entity> entity = scene.find(*id);
            if (!entity)
            {
                return fail(ErrorCode::NotFound, std::format("no entity {} in the scene", text));
            }
            const Ai::BehaviorRunner* runner = m_run->session()->behaviorOf(*entity);
            if (runner == nullptr)
            {
                return fail(ErrorCode::NotFound, "the entity runs no behaviour tree (play.state lists the errors)");
            }
            const Ai::CompiledTree& tree = *runner->tree();
            const auto idText = [](const auto& typed)
            {
                return QString::fromStdString(typed.uuid().toString());
            };
            QJsonObject blackboard;
            for (const Ai::BlackboardKey& key : runner->blackboard().values())
            {
                QJsonValue value = behaviorValueJson(key.value);
                if (const auto* held = std::get_if<Scripting::ScriptEntity>(&key.value);
                    held != nullptr && scene.contains(held->entity))
                {
                    value = idText(scene.idOf(held->entity));
                }
                blackboard.insert(QString::fromStdString(key.name), value);
            }
            QJsonArray nodes;
            for (std::size_t index = 0; index < tree.nodes.size(); ++index)
            {
                const Ai::CompiledNode& node = tree.nodes[index];
                const Ai::NodeTrace& trace = runner->trace()[index];
                QJsonArray children;
                for (std::uint32_t child = 0; child < node.childCount; ++child)
                {
                    children.append(static_cast<qint64>(tree.children[node.firstChild + child]));
                }
                nodes.append(QJsonObject{{u"tree"_s, idText(tree.trees[node.tree])},
                                         {u"node"_s, node.node.id},
                                         {u"kind"_s, QString::fromUtf8(Ai::nodeKindName(node.node.kind))},
                                         {u"children"_s, children},
                                         {u"status"_s, QString::fromUtf8(Ai::nodeStatusName(trace.status))},
                                         {u"time"_s, trace.time},
                                         {u"runs"_s, static_cast<qint64>(trace.runs)}});
            }
            QJsonArray events;
            for (const Ai::BehaviorEvent& event : runner->events())
            {
                events.append(QJsonObject{{u"time"_s, event.time},
                                          {u"index"_s, static_cast<qint64>(event.node)},
                                          {u"status"_s, QString::fromUtf8(Ai::nodeStatusName(event.status))}});
            }
            return CommandOutcome{.result = QJsonObject{{u"tree"_s, idText(tree.trees.front())},
                                                        {u"seconds"_s, runner->time()},
                                                        {u"blackboard"_s, blackboard},
                                                        {u"nodes"_s, nodes},
                                                        {u"events"_s, events}}};
        });
}
} // namespace Meow2::Editor
