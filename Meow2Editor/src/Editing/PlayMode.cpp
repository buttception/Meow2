/// @file
/// @brief PlayMode (PlayMode.h).

#include "Editing/PlayMode.h"

#include "Editing/TilemapCommands.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Camera.h>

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
/// @brief How often a playing scene's script files are checked for changes, in seconds.
constexpr double c_scriptReloadSeconds = 0.5;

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
    Result<std::unique_ptr<Physics::PhysicsWorld>> world =
        Physics::PhysicsWorld::create({.library = *m_deps.physics, .jobs = m_deps.jobs, .log = m_deps.log}, {});
    if (!world)
    {
        return Unexpected<Error>{world.error()};
    }
    m_snapshot = std::move(*snapshot);
    m_physicsWorld = std::move(*world);
    m_physicsScene = std::make_unique<Physics::PhysicsScene>(Physics::PhysicsSceneDeps{
        .scene = m_deps.world.scene(),
        .transforms = m_deps.world.hierarchy(),
        .world = *m_physicsWorld,
        .meshes = m_deps.world.collisionMeshes(),
        // A mesh Collider uses what the entity shows (the renderer's MeshRenderer: Physics doesn't know about it).
        .meshOf = [](const Scene::Scene& scene, entt::entity entity) -> std::optional<AssetId>
        {
            const auto* renderer = scene.registry().try_get<Renderer::MeshRenderer>(entity);
            return renderer != nullptr ? std::optional<AssetId>{renderer->mesh} : std::nullopt;
        },
        .log = m_deps.log,
        // Height-field Colliders: a grayscale texture of the project, decoded once per build.
        .heightMapOf = [this](AssetId texture) -> std::optional<Physics::HeightMap>
        {
            Assets::AssetManager& assets = m_deps.world.assets();
            const std::optional<Assets::AssetRecord> record = assets.find(texture);
            Result<std::vector<std::byte>> bytes =
                record ? assets.files().readFile(record->sourcePath)
                       : Result<std::vector<std::byte>>{fail(ErrorCode::NotFound, "no such texture")};
            Result<Assets::Image> image =
                bytes ? Assets::decodeImage(*bytes) : Result<Assets::Image>{Unexpected<Error>{bytes.error()}};
            if (!image)
            {
                return std::nullopt;
            }
            return Physics::heightMapFromImage(*image);
        }});
    m_warnings = m_physicsScene->build();
    // 2D bodies (RigidBody2D, Collider2D) in their own world, when the scene has any.
    auto& registry = m_deps.world.scene().registry();
    if (m_deps.physics2D != nullptr &&
        (!registry.view<Physics2D::RigidBody2D>().empty() || !registry.view<Physics2D::Collider2D>().empty()))
    {
        Result<std::unique_ptr<Physics2D::PhysicsWorld2D>> world2D = Physics2D::PhysicsWorld2D::create(
            {.library = *m_deps.physics2D, .jobs = m_deps.jobs, .log = m_deps.log}, {});
        if (world2D)
        {
            m_physicsWorld2D = std::move(*world2D);
            m_physicsScene2D = std::make_unique<Physics2D::PhysicsScene2D>(Physics2D::PhysicsScene2DDeps{
                .scene = m_deps.world.scene(),
                .transforms = m_deps.world.hierarchy(),
                .world = *m_physicsWorld2D,
                .log = m_deps.log,
                // Tilemap colliders: the renderer's Tilemap, its non-empty cells solid.
                .tilesOf = [](const Scene::Scene& scene, entt::entity entity) -> std::optional<Physics2D::TileGrid>
                {
                    const auto* map = scene.registry().try_get<Renderer::Tilemap>(entity);
                    if (map == nullptr)
                    {
                        return std::nullopt;
                    }
                    return tileGridOf(*map);
                }});
            std::vector<std::string> warnings2D = m_physicsScene2D->build();
            m_warnings.insert(m_warnings.end(), warnings2D.begin(), warnings2D.end());
        }
        else
        {
            m_warnings.push_back(std::format("2D physics: {}", world2D.error().message));
        }
    }
    // Sound before the scripts, which use it; the files are read again, so edits since the last Play are heard.
    if (m_deps.audio != nullptr && m_deps.sounds != nullptr)
    {
        m_deps.sounds->clear();
        m_audioScene = std::make_unique<Audio::AudioScene>(Audio::AudioSceneDeps{
            .scene = m_deps.world.scene(), .audio = *m_deps.audio, .sounds = *m_deps.sounds, .log = m_deps.log});
        m_audioScene->start();
    }
    // Scripts last, so their onStart sees the bodies; a script that can't load is a warning, not a refusal to play.
    m_scripts = std::make_unique<Scripting::ScriptScene>(Scripting::ScriptSceneDeps{
        .scene = m_deps.world.scene(),
        .transforms = m_deps.world.hierarchy(),
        .components = m_deps.world.components(),
        .log = m_deps.log,
        .sourceOf = [this](AssetId script) -> Result<Scripting::ScriptSource>
        {
            Assets::AssetManager& assets = m_deps.world.assets();
            const std::optional<Assets::AssetRecord> record = assets.find(script);
            if (!record)
            {
                return fail(ErrorCode::NotFound, std::format("no script asset {}", script.uuid()));
            }
            Result<std::string> text = assets.files().readText(record->sourcePath);
            if (!text)
            {
                return Unexpected<Error>{text.error()};
            }
            return Scripting::ScriptSource{.path = record->sourcePath, .text = std::move(*text)};
        },
        .input = m_deps.input,
        .physics = Scripting::ScriptPhysics{.scene = m_physicsScene.get(),
                                            .world = m_physicsWorld.get(),
                                            .scene2D = m_physicsScene2D.get(),
                                            .world2D = m_physicsWorld2D.get()},
        .audio = Scripting::ScriptAudio{.scene = m_audioScene.get(), .system = m_deps.audio},
        // Scripts come from the project, and a required path never leaves its requiring file's mount (LuaRuntime),
        // so everything read here is the project's.
        .readFile = [this](std::string_view path) -> Result<std::string>
        { return m_deps.world.assets().files().readText(path); },
        .dotnet = m_deps.dotnet,
        .projectLanguage = m_deps.projectLanguage ? m_deps.projectLanguage() : std::nullopt});
    std::vector<std::string> scriptWarnings = m_scripts->build();
    m_warnings.insert(m_warnings.end(), scriptWarnings.begin(), scriptWarnings.end());
    m_sinceReload = 0.0;
    m_seconds = 0.0;
    m_paused = false;
    m_deps.history.setPaused(true);
    m_deps.world.setPlaying(true);
    MEOW2_LOG_INFO(m_deps.log, "Play: {} bodies, {} 2D bodies, {} script instances", m_physicsScene->bodyCount(),
                   bodies2D(), m_scripts->instanceCount());
    return {};
}

Result<void> PlayMode::stop()
{
    if (!playing())
    {
        return fail(ErrorCode::InvalidArgument, "not playing");
    }
    // The scripts' onDestroy runs on the played scene, before anything goes.
    m_scripts.reset();
    m_audioScene.reset(); // its voices stop (after the scripts, whose onDestroy may still play one)
    if (m_deps.audio != nullptr)
    {
        m_deps.audio->setPaused(false);
    }
    // The bodies point into the scene that's about to be replaced: they go first.
    m_physicsScene2D.reset();
    m_physicsWorld2D.reset();
    m_physicsScene.reset();
    m_physicsWorld.reset();
    m_paused = false;
    m_deps.world.setPlaying(false);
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
    if (m_paused != paused)
    {
        m_paused = paused;
        if (m_deps.audio != nullptr)
        {
            m_deps.audio->setPaused(paused);
        }
        MEOW2_LOG_INFO(m_deps.log, "Play: {} at {:.1f} s", paused ? "paused" : "resumed", m_seconds);
    }
    return {};
}

void PlayMode::fixedUpdate(float seconds)
{
    if (playing() && !m_paused)
    {
        if (m_deps.input != nullptr)
        {
            feedPlayerInput();
        }
        m_scripts->fixedUpdate(seconds); // gameplay before the physics step, as Unity's FixedUpdate
        m_physicsScene->step(seconds);
        if (m_physicsScene2D)
        {
            m_physicsScene2D->step(seconds);
        }
        m_scripts->dispatchPhysicsEvents(); // the contacts of this step, before the next one replaces them
        m_seconds += static_cast<double>(seconds);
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
    if (!playing() || m_paused)
    {
        // Paused, the UI's clicks are dropped: they'd all arrive at once on resuming.
        static_cast<void>(m_deps.world.takeUiEvents());
        return;
    }
    // The game UI's clicks and value changes of this frame, before onUpdate, as Unity's EventSystem runs first.
    const std::vector<GameUi::UiEvent> uiEvents = m_deps.world.takeUiEvents();
    for (const GameUi::UiEvent& event : uiEvents)
    {
        // An input field's Ctrl+C and Ctrl+X: the game UI has no clipboard of its own, so the editor's is used.
        if (event.kind == GameUi::UiEventKind::Copy)
        {
            QGuiApplication::clipboard()->setText(QString::fromStdString(event.text));
        }
    }
    m_scripts->dispatchUiEvents(uiEvents);
    m_scripts->update(seconds);
    if (m_audioScene)
    {
        m_audioScene->update(); // after the scripts: sources and the listener where this frame left them
    }
    // Hot reload: reading every script file twice a second is cheap next to a frame, and needs no file watcher.
    m_sinceReload += static_cast<double>(seconds);
    if (m_sinceReload >= c_scriptReloadSeconds)
    {
        m_sinceReload = 0.0;
        static_cast<void>(m_scripts->reloadChanged()); // what went wrong is logged, and listed by play.state
    }
}

void PlayMode::feedPlayerInput()
{
    using Input::Key;
    const Input::InputSystem& input = *m_deps.input;
    // Relative to the game camera: W walks where it looks (on the ground), D to its right.
    Scene::Scene& scene = m_deps.world.scene();
    DirectX::XMVECTOR forward = DirectX::XMVectorSet(0.0F, 0.0F, 1.0F, 0.0F);
    DirectX::XMVECTOR right = DirectX::XMVectorSet(1.0F, 0.0F, 0.0F, 0.0F);
    for (const auto [entity, camera] : scene.registry().view<Scene::Camera>().each())
    {
        const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity);
        if (!camera.main || world == nullptr)
        {
            continue;
        }
        const DirectX::XMMATRIX matrix = DirectX::XMLoadFloat4x4(&world->matrix);
        forward = DirectX::XMVector3TransformNormal(forward, matrix);
        right = DirectX::XMVector3TransformNormal(right, matrix);
        break;
    }
    const auto flat = [](DirectX::XMVECTOR v)
    {
        return DirectX::XMVector3Normalize(DirectX::XMVectorSetY(v, 0.0F));
    };
    forward = flat(forward);
    right = flat(right);
    const float ahead = (input.isDown(Key::W) ? 1.0F : 0.0F) - (input.isDown(Key::S) ? 1.0F : 0.0F);
    const float aside = (input.isDown(Key::D) ? 1.0F : 0.0F) - (input.isDown(Key::A) ? 1.0F : 0.0F);
    Math::Vec3 move;
    DirectX::XMStoreFloat3(
        &move, DirectX::XMVectorAdd(DirectX::XMVectorScale(forward, ahead), DirectX::XMVectorScale(right, aside)));
    const bool jump = input.fixedWasPressed(Key::Space);
    for (const auto [entity, controller] : scene.registry().view<Physics::CharacterController>().each())
    {
        if (controller.playerInput)
        {
            m_physicsScene->setCharacterInput(entity, move, jump);
        }
    }
    // 2D characters walk along X: A or Left, D or Right.
    if (m_physicsScene2D)
    {
        const float walk = (input.isDown(Key::D) || input.isDown(Key::Right) ? 1.0F : 0.0F) -
                           (input.isDown(Key::A) || input.isDown(Key::Left) ? 1.0F : 0.0F);
        for (const auto [entity, controller] : scene.registry().view<Physics2D::CharacterController2D>().each())
        {
            if (controller.playerInput)
            {
                m_physicsScene2D->setCharacterInput(entity, walk, jump);
            }
        }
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
            return CommandOutcome{.result = QJsonObject{{u"bodies"_s, static_cast<qint64>(m_physicsScene->bodyCount())},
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
                    {u"seconds"_s, m_seconds},
                    {u"bodies"_s, playing() ? static_cast<qint64>(m_physicsScene->bodyCount()) : qint64{0}},
                    {u"bodies2D"_s, static_cast<qint64>(bodies2D())},
                    {u"scripts"_s, static_cast<qint64>(m_scripts ? m_scripts->instanceCount() : 0)},
                    {u"scriptsStopped"_s, static_cast<qint64>(m_scripts ? m_scripts->stoppedCount() : 0)},
                    {u"scriptErrors"_s, m_scripts ? jsonStrings(m_scripts->errors()) : QJsonArray{}},
                    {u"voices"_s, static_cast<qint64>(m_deps.audio != nullptr ? m_deps.audio->stats().voices : 0)},
                    {u"warnings"_s, warnings}}};
        });
}
} // namespace Meow2::Editor
