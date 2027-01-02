/// @file
/// @brief GameSession (GameSession.h): the editor's Play and the Player's game, built and stepped the same way.

#include <Meow2/Ai/AiScene.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Audio/AudioScene.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/KeptSounds.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/SceneShapes.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Navigation/NavigationScene.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/Camera.h>

#include <algorithm>
#include <format>
#include <utility>

namespace Meow2::Game
{
namespace
{
/// @brief How often a playing scene's script files are checked for changes, in seconds.
constexpr double c_scriptReloadSeconds = 0.5;

/// @brief The most cells a tilemap's side has for physics (the editor's tilemap commands keep maps within it too).
constexpr std::int32_t c_maxTileSide = 4096;
} // namespace

Physics2D::TileGrid tileGridOf(const Renderer::Tilemap& map)
{
    Physics2D::TileGrid grid{.width = std::clamp(map.width, 0, c_maxTileSide),
                             .height = std::clamp(map.height, 0, c_maxTileSide),
                             .cellSize = map.cellSize,
                             .solid = {}};
    grid.solid.resize(static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height));
    for (std::int32_t row = 0; row < grid.height; ++row)
    {
        for (std::int32_t column = 0; column < grid.width; ++column)
        {
            grid.solid[static_cast<std::size_t>(row) * static_cast<std::size_t>(grid.width) +
                       static_cast<std::size_t>(column)] = Renderer::tileAt(map, column, row) >= 0 ? 1 : 0;
        }
    }
    return grid;
}

/// @brief The session's parts. Members are destroyed in reverse order: the scripts first (their onDestroy still
///        sees bodies and sounds), then the sound, then the 2D and 3D physics, each scene before its world.
struct GameSession::Parts
{
    Physics::CollisionLayers layers;                           ///< The project's; the physics and scripts point at it.
    std::unique_ptr<Physics::PhysicsWorld> physicsWorld;       ///< With physics.
    std::unique_ptr<Physics::PhysicsScene> physicsScene;       ///< With physics; goes before its world.
    std::unique_ptr<Physics2D::PhysicsWorld2D> physicsWorld2D; ///< With 2D bodies.
    std::unique_ptr<Physics2D::PhysicsScene2D> physicsScene2D; ///< With 2D bodies; goes before its world.
    std::unique_ptr<Navigation::NavigationScene> navigation;   ///< Always; makes its mesh when it's first needed.
    std::unique_ptr<Navigation::FlightScene> flight;           ///< Always; moves what flies.
    std::unique_ptr<Audio::AudioScene> audioScene;             ///< With sound.
    std::unique_ptr<Ai::AiScene> ai;                           ///< Always; its trees call the scripts.
    std::unique_ptr<Scripting::ScriptScene> scripts;           ///< Always (a scene without scripts runs none).
};

GameSession::GameSession(Passkey /*passkey*/, const GameSessionDeps& deps)
    : m_deps(deps)
    , m_parts(std::make_unique<Parts>())
{
}

GameSession::~GameSession()
{
    // The scripts' onDestroy runs on the played scene, before anything goes.
    m_parts->scripts.reset();
    if (m_deps.input != nullptr)
    {
        // What the game asked for ends with it.
        m_deps.input->setMouseLockWanted(false);
        m_deps.input->stopRumble();
    }
    m_parts->ai.reset();         // after the scripts, whose onDestroy may still read a blackboard
    m_parts->audioScene.reset(); // its voices stop (after the scripts, whose onDestroy may still play one)
    if (m_deps.audio != nullptr)
    {
        m_deps.audio->setPaused(false);
    }
    m_parts->flight.reset();     // as the navigation
    m_parts->navigation.reset(); // before the physics, which moves its agents
    m_parts->physicsScene2D.reset();
    m_parts->physicsWorld2D.reset();
    m_parts->physicsScene.reset();
    m_parts->physicsWorld.reset();
    m_deps.world.setPlaying(false);
}

Result<std::unique_ptr<GameSession>> GameSession::start(const GameSessionDeps& deps)
{
    auto session = std::make_unique<GameSession>(Passkey{}, deps);
    Parts& parts = *session->m_parts;
    GameWorld& world = deps.world;
    std::vector<std::string>& warnings = session->m_warnings;
    Result<Physics::CollisionLayers> layers = Physics::CollisionLayers::create(deps.collisionLayers);
    if (!layers)
    {
        return Unexpected<Error>{layers.error()};
    }
    parts.layers = std::move(*layers);
    world.animations().setPreview(entt::null, {}, 0.0F); // bodies are made where the scene has them
    world.hierarchy().update();
    const Navigation::NavGeometrySource shapes = shapesOf(world);
    if (deps.physics != nullptr)
    {
        Result<std::unique_ptr<Physics::PhysicsWorld>> physicsWorld =
            Physics::PhysicsWorld::create({.library = *deps.physics, .jobs = deps.jobs, .log = deps.log},
                                          {.layerCount = parts.layers.count(), .layerMasks = parts.layers.masks()});
        if (!physicsWorld)
        {
            return Unexpected<Error>{physicsWorld.error()};
        }
        parts.physicsWorld = std::move(*physicsWorld);
        parts.physicsScene =
            std::make_unique<Physics::PhysicsScene>(Physics::PhysicsSceneDeps{.scene = world.scene(),
                                                                              .transforms = world.hierarchy(),
                                                                              .world = *parts.physicsWorld,
                                                                              .meshes = world.collisionMeshes(),
                                                                              .meshOf = shapes.meshOf,
                                                                              .log = deps.log,
                                                                              .heightMapOf = shapes.heightMapOf,
                                                                              .layers = &parts.layers});
        warnings = parts.physicsScene->build();
    }
    // 2D bodies (RigidBody2D, Collider2D) in their own world: in a 2D scene, where a script may spawn some, or when
    // there are any.
    auto& registry = world.scene().registry();
    const std::optional<Scene::Environment> environment = world.environment();
    const bool is2D = environment && environment->mode == Scene::SceneMode::TwoD;
    if (deps.physics2D != nullptr &&
        (is2D || !registry.view<Physics2D::RigidBody2D>().empty() || !registry.view<Physics2D::Collider2D>().empty()))
    {
        Result<std::unique_ptr<Physics2D::PhysicsWorld2D>> world2D =
            Physics2D::PhysicsWorld2D::create({.library = *deps.physics2D, .jobs = deps.jobs, .log = deps.log},
                                              {.layerCount = parts.layers.count(), .layerMasks = parts.layers.masks()});
        if (world2D)
        {
            parts.physicsWorld2D = std::move(*world2D);
            parts.physicsScene2D = std::make_unique<Physics2D::PhysicsScene2D>(
                Physics2D::PhysicsScene2DDeps{.scene = world.scene(),
                                              .transforms = world.hierarchy(),
                                              .world = *parts.physicsWorld2D,
                                              .log = deps.log,
                                              .tilesOf = shapes.tilesOf,
                                              .layers = &parts.layers});
            std::vector<std::string> warnings2D = parts.physicsScene2D->build();
            warnings.insert(warnings.end(), warnings2D.begin(), warnings2D.end());
        }
        else
        {
            warnings.push_back(std::format("2D physics: {}", world2D.error().message));
        }
    }
    // Navigation before the scripts, whose onStart may send characters off. A scene without agents gets its mesh only
    // when a script asks for one: building it takes time, and most scenes don't need it.
    parts.navigation = std::make_unique<Navigation::NavigationScene>(Navigation::NavigationSceneDeps{
        .scene = world.scene(),
        .transforms = world.hierarchy(),
        .jobs = deps.jobs,
        .log = deps.log,
        .source = shapes,
        .physics = parts.physicsScene.get(),
        .world = parts.physicsWorld.get(),
        .physics2D = parts.physicsScene2D.get(),
        .world2D = parts.physicsWorld2D.get(),
        .readBaked = [&world](AssetId id) -> Result<std::vector<std::byte>>
        {
            const std::optional<Assets::AssetRecord> record = world.assets().find(id);
            return record ? world.assets().files().readFile(record->sourcePath)
                          : Result<std::vector<std::byte>>{fail(ErrorCode::NotFound, "the file isn't in the project")};
        }});
    if (!registry.view<Navigation::NavAgent>().empty())
    {
        if (const Result<void> built = parts.navigation->prepare(); !built)
        {
            warnings.push_back(std::format("navigation: {}", built.error().message));
        }
    }
    parts.flight =
        std::make_unique<Navigation::FlightScene>(Navigation::FlightSceneDeps{.scene = world.scene(),
                                                                              .transforms = world.hierarchy(),
                                                                              .jobs = deps.jobs,
                                                                              .physics = parts.physicsScene.get(),
                                                                              .world = parts.physicsWorld.get()});
    // Sound before the scripts, which use it; the files are read again, so edits since the last Play are heard;
    // but for those still playing from the scene before, which unloading would stop.
    if (deps.audio != nullptr && deps.sounds != nullptr)
    {
        deps.sounds->clear(deps.keptSounds != nullptr ? deps.keptSounds->sounds() : std::vector<Audio::SoundId>{});
        parts.audioScene = std::make_unique<Audio::AudioScene>(Audio::AudioSceneDeps{.scene = world.scene(),
                                                                                     .audio = *deps.audio,
                                                                                     .sounds = *deps.sounds,
                                                                                     .log = deps.log,
                                                                                     .kept = deps.keptSounds});
        parts.audioScene->start();
    }
    // Behaviour trees before the scripts, whose onStart may write to blackboards; they call the scripts as they step.
    const auto pathOf = [&world](AssetId id)
    {
        const std::optional<Assets::AssetRecord> record = world.assets().find(id);
        return record ? record->sourcePath : id.uuid().toString();
    };
    parts.ai = std::make_unique<Ai::AiScene>(Ai::AiSceneDeps{
        .scene = world.scene(),
        .log = deps.log,
        .treeOf = [&world](AssetId id) -> Result<std::shared_ptr<const Ai::BehaviorTree>>
        {
            Assets::AssetManager& assets = world.assets();
            const std::optional<Assets::AssetRecord> record = assets.find(id);
            if (!record)
            {
                return fail(ErrorCode::NotFound, "there's no such behaviour tree");
            }
            const Result<std::string> text = assets.files().readText(record->sourcePath);
            if (!text)
            {
                return Unexpected<Error>{text.error()};
            }
            Result<Ai::BehaviorTree> tree = Ai::parseBehaviorTree(*text, record->sourcePath);
            if (!tree)
            {
                return Unexpected<Error>{tree.error()};
            }
            return std::make_shared<const Ai::BehaviorTree>(std::move(*tree));
        },
        .pathOf = pathOf,
        .call =
            [&parts](entt::entity entity, std::string_view function, std::span<const Ai::Value> arguments, float step)
        {
            return parts.scripts->callFunction(entity, function, arguments, step);
        }});
    const std::vector<std::string> aiWarnings = parts.ai->build();
    warnings.insert(warnings.end(), aiWarnings.begin(), aiWarnings.end());
    world.effects().clear(); // what the editor previewed starts from the beginning
    world.nebulas().clear();
    world.compute().clear();
    // Scripts last, so their onStart sees the bodies; a script that can't load is a warning, not a refusal to play.
    parts.scripts = std::make_unique<Scripting::ScriptScene>(Scripting::ScriptSceneDeps{
        .scene = world.scene(),
        .transforms = world.hierarchy(),
        .components = world.components(),
        .log = deps.log,
        .sourceOf = [&world, folder = deps.compiledScripts](AssetId script) -> Result<Scripting::ScriptSource>
        {
            Assets::AssetManager& assets = world.assets();
            const std::optional<Assets::AssetRecord> record = assets.find(script);
            if (!record)
            {
                return fail(ErrorCode::NotFound, std::format("no script asset {}", script.uuid()));
            }
            // A script compiled when the game was packed: its assembly, and no source to read (packs leave it out).
            if (!folder.empty() && record->sourcePath.ends_with(".cs"))
            {
                const std::string compiled = std::format("{}/{}.dll", folder, script.uuid());
                if (assets.files().exists(compiled))
                {
                    Result<std::vector<std::byte>> image = assets.files().readFile(compiled);
                    if (!image)
                    {
                        return Unexpected<Error>{image.error()};
                    }
                    return Scripting::ScriptSource{.path = record->sourcePath, .text = {}, .image = std::move(*image)};
                }
            }
            Result<std::string> text = assets.files().readText(record->sourcePath);
            if (!text)
            {
                return Unexpected<Error>{text.error()};
            }
            return Scripting::ScriptSource{.path = record->sourcePath, .text = std::move(*text), .image = {}};
        },
        .input = deps.input,
        .actions = deps.actions,
        .physics = Scripting::ScriptPhysics{.scene = parts.physicsScene.get(),
                                            .world = parts.physicsWorld.get(),
                                            .scene2D = parts.physicsScene2D.get(),
                                            .world2D = parts.physicsWorld2D.get(),
                                            .layers = &parts.layers},
        .audio = Scripting::ScriptAudio{.scene = parts.audioScene.get(), .system = deps.audio},
        .animation = Scripting::ScriptAnimation{.system = &world.animations(), .library = &world.animationLibrary()},
        .effects = &world.effects(),
        .compute = &world.compute(),
        .nebulas = &world.nebulas(),
        .time = &session->m_time,
        .cameraShake = &world.cameraShake(),
        .viewAspect = [&world] { return world.viewAspect(); },
        .ai = parts.ai.get(),
        .navigation = parts.navigation.get(),
        .flight = parts.flight.get(),
        .prefabs =
            Scripting::
                ScriptPrefabs{.spawn = [playing = session.get()](AssetId prefab, const Scripting::PrefabPlace& place)
                              { return playing->spawnPrefab(prefab, place); },
                              .preload =
                                  [playing = session.get()](AssetId prefab)
                              {
                                  return playing->preloadPrefab(prefab);
                              }},
        .game = deps.game,
        // Scripts come from the project, and a required path never leaves its requiring file's mount (LuaRuntime),
        // so everything read here is the project's.
        .readFile = [&world](std::string_view path) -> Result<std::string>
        { return world.assets().files().readText(path); },
        .dotnet = deps.dotnet,
        .projectLanguage = deps.projectLanguage});
    std::vector<std::string> scriptWarnings = parts.scripts->build();
    warnings.insert(warnings.end(), scriptWarnings.begin(), scriptWarnings.end());
    world.setPlaying(true);
    MEOW2_LOG_INFO(deps.log, "Playing: {} bodies, {} 2D bodies, {} script instances", session->bodies(),
                   session->bodies2D(), session->scriptInstances());
    return session;
}

Result<entt::entity> GameSession::spawnPrefab(AssetId prefab, const Scripting::PrefabPlace& place)
{
    Parts& parts = *m_parts;
    if (parts.scripts == nullptr)
    {
        return fail(ErrorCode::Cancelled, "the game is ending"); // an onDestroy: what it makes would be left behind
    }
    const Result<std::vector<entt::entity>> made =
        m_deps.world.spawnPrefab(prefab, place.position, place.rotation, place.parent);
    if (!made)
    {
        return Unexpected<Error>{made.error()};
    }
    auto& registry = m_deps.world.scene().registry();
    bool solid = false;
    bool solid2D = false;
    for (const entt::entity entity : *made)
    {
        solid = solid ||
                registry.any_of<Physics::RigidBody, Physics::Collider, Physics::Joint, Physics::CharacterController>(
                    entity);
        solid2D = solid2D || registry.any_of<Physics2D::RigidBody2D, Physics2D::Collider2D, Physics2D::Joint2D,
                                             Physics2D::CharacterController2D>(entity);
    }
    // Now rather than before the next step, so the script can push what it spawned at once.
    if (solid && parts.physicsScene)
    {
        static_cast<void>(parts.physicsScene->add(*made)); // what was skipped is logged
    }
    if (solid2D && parts.physicsScene2D)
    {
        static_cast<void>(parts.physicsScene2D->add(*made));
    }
    else if (solid2D && !m_said2D)
    {
        m_said2D = true;
        MEOW2_LOG_WARN(m_deps.log, "A spawned prefab has 2D bodies, but this scene isn't 2D and started without any: "
                                   "they won't move");
    }
    if (parts.audioScene)
    {
        parts.audioScene->startNew(*made);
    }
    parts.scripts->add(*made);
    return made->front();
}

Result<void> GameSession::preloadPrefab(AssetId prefab)
{
    if (const Result<void> ready = m_deps.world.preparePrefab(prefab); !ready)
    {
        return ready;
    }
    const Result<std::shared_ptr<const Assets::Prefab>> loaded = m_deps.world.prefabs().load(prefab);
    if (!loaded || m_parts->scripts == nullptr)
    {
        return {};
    }
    std::vector<AssetId> scripts;
    const auto assetOf = [](std::string_view text)
    {
        const Result<Uuid> id = Uuid::parse(text);
        return id && id->kind() == IdKind::Asset ? AssetId{*id} : AssetId{};
    };
    for (const Scene::EntityRecord& record : (*loaded)->entities)
    {
        for (const auto& [name, fields] : record.components)
        {
            if (name == "Script")
            {
                const auto found = fields.find("scripts");
                const auto* ids =
                    found != fields.end() ? std::get_if<std::vector<std::string>>(&found->second) : nullptr;
                for (const std::string& id : ids != nullptr ? *ids : std::vector<std::string>{})
                {
                    if (const AssetId script = assetOf(id); script.isValid())
                    {
                        scripts.push_back(script);
                    }
                }
            }
            else if (name == "AudioSource" && m_deps.sounds != nullptr)
            {
                const auto found = fields.find("sound");
                const auto* id = found != fields.end() ? std::get_if<std::string>(&found->second) : nullptr;
                if (const AssetId sound = id != nullptr ? assetOf(*id) : AssetId{}; sound.isValid())
                {
                    static_cast<void>(m_deps.sounds->get(sound)); // a sound group or a missing file: said when played
                }
            }
        }
    }
    m_parts->scripts->preload(scripts);
    return {};
}

std::size_t GameSession::bodies() const
{
    return m_parts->physicsScene ? m_parts->physicsScene->bodyCount() : 0;
}

std::size_t GameSession::bodies2D() const
{
    return m_parts->physicsScene2D ? m_parts->physicsScene2D->bodyCount() : 0;
}

std::size_t GameSession::scriptInstances() const
{
    return m_parts->scripts->instanceCount();
}

std::size_t GameSession::stoppedScripts() const
{
    return m_parts->scripts->stoppedCount();
}

std::vector<std::string> GameSession::scriptErrors() const
{
    const std::span<const std::string> errors = m_parts->scripts->errors();
    std::vector<std::string> all{errors.begin(), errors.end()};
    const std::span<const std::string> aiErrors = m_parts->ai->errors();
    all.insert(all.end(), aiErrors.begin(), aiErrors.end());
    const std::vector<std::string>& navigationErrors = m_parts->navigation->errors();
    all.insert(all.end(), navigationErrors.begin(), navigationErrors.end());
    return all;
}

std::size_t GameSession::behaviorTrees() const
{
    return m_parts->ai->characterCount();
}

const Ai::BehaviorRunner* GameSession::behaviorOf(entt::entity entity) const
{
    return m_parts->ai->runnerOf(entity);
}

const Navigation::NavigationScene& GameSession::navigation() const
{
    return *m_parts->navigation;
}

const Navigation::FlightScene& GameSession::flight() const
{
    return *m_parts->flight;
}

void GameSession::setPaused(bool paused)
{
    if (m_paused != paused)
    {
        m_paused = paused;
        if (m_deps.audio != nullptr)
        {
            m_deps.audio->setPaused(paused);
        }
    }
}

void GameSession::fixedUpdate(float realSeconds)
{
    if (m_paused || m_time.frozen())
    {
        return; // frozen, a step would be too short for the physics
    }
    // Shorter steps rather than fewer: each frame still moves everything, so slow motion stays smooth.
    const float seconds = m_time.scaled(realSeconds);
    if (m_deps.input != nullptr)
    {
        feedPlayerInput();
    }
    m_parts->scripts->fixedUpdate(seconds);    // gameplay before the physics step, as Unity's FixedUpdate
    m_parts->ai->fixedUpdate(seconds);         // after the scripts, which write what they noticed to the blackboards
    m_parts->navigation->fixedUpdate(seconds); // after both, which say where to go, and before the physics that move
    m_parts->flight->fixedUpdate(seconds);     // the same, for what flies
    if (m_parts->physicsScene)
    {
        m_parts->physicsScene->step(seconds);
    }
    if (m_parts->physicsScene2D)
    {
        m_parts->physicsScene2D->step(seconds);
    }
    m_parts->scripts->dispatchPhysicsEvents(); // the contacts of this step, before the next one replaces them
    m_seconds += static_cast<double>(seconds);
}

void GameSession::update(float realSeconds)
{
    if (m_paused)
    {
        // Paused, the UI's clicks are dropped: they'd all arrive at once on resuming.
        static_cast<void>(m_deps.world.takeUiEvents());
        return;
    }
    m_time.advance(realSeconds);
    m_deps.world.cameraShake().advance(realSeconds); // before the scripts, so a new shake is drawn from its start
    const float seconds = m_time.scaled(realSeconds);
    destroyFinishedEffects();
    // The game UI's clicks and value changes of this frame, before onUpdate, as Unity's EventSystem runs first.
    const std::vector<GameUi::UiEvent> uiEvents = m_deps.world.takeUiEvents();
    for (const GameUi::UiEvent& event : uiEvents)
    {
        // An input field's Ctrl+C and Ctrl+X: the game UI has no clipboard of its own, so the app's is used.
        if (event.kind == GameUi::UiEventKind::Copy && m_deps.copyText)
        {
            m_deps.copyText(event.text);
        }
    }
    m_parts->scripts->dispatchUiEvents(uiEvents);
    m_parts->scripts->dispatchLightning(); // what the last frame's storms hit
    m_parts->scripts->update(seconds);
    m_deps.world.updateAnimations(seconds); // after the scripts, which choose what plays
    m_parts->scripts->dispatchAnimationEvents(m_deps.world.animations().events());
    m_deps.world.advanceEffects(seconds); // drawn at the world's next update(), which follows
    if (m_parts->audioScene)
    {
        m_parts->audioScene->update(); // after the scripts: sources and the listener where this frame left them
    }
    if (!m_deps.reloadScripts)
    {
        return;
    }
    // Hot reload: reading every script file twice a second is cheap next to a frame, and needs no file watcher.
    m_sinceReload += static_cast<double>(realSeconds);
    if (m_sinceReload >= c_scriptReloadSeconds)
    {
        m_sinceReload = 0.0;
        static_cast<void>(m_parts->scripts->reloadChanged()); // what went wrong is logged, and listed by scriptErrors()
        m_parts->ai->reloadChanged();
    }
}

void GameSession::destroyFinishedEffects()
{
    // With what's under each, children first, as entity:destroy() does. A copy: destroying one may be the end of
    // others.
    const std::span<const entt::entity> finished = m_deps.world.effects().finished();
    const std::vector<entt::entity> roots{finished.begin(), finished.end()};
    Scene::Scene& scene = m_deps.world.scene();
    for (const entt::entity root : roots)
    {
        if (!scene.registry().valid(root))
        {
            continue; // under one that went before it, or destroyed by a script
        }
        std::vector<entt::entity> doomed{root};
        for (std::size_t i = 0; i < doomed.size(); ++i)
        {
            for (const auto [child, parent] : scene.registry().view<const Scene::Parent>().each())
            {
                if (parent.entity == doomed[i])
                {
                    doomed.push_back(child);
                }
            }
        }
        for (auto entity = doomed.rbegin(); entity != doomed.rend(); ++entity)
        {
            scene.destroy(*entity);
        }
    }
}

void GameSession::feedPlayerInput()
{
    using Input::Key;
    const Input::InputSystem& input = *m_deps.input;
    // Relative to the main camera: W walks where it looks (on the ground), D to its right.
    Scene::Scene& scene = m_deps.world.scene();
    DirectX::XMVECTOR forward = DirectX::XMVectorSet(0.0F, 0.0F, 1.0F, 0.0F);
    DirectX::XMVECTOR right = DirectX::XMVectorSet(1.0F, 0.0F, 0.0F, 0.0F);
    for (const auto [entity, camera] : scene.registry().view<Scene::Camera>().each())
    {
        const auto* worldTransform = scene.registry().try_get<Scene::WorldTransform>(entity);
        if (!camera.main || worldTransform == nullptr)
        {
            continue;
        }
        const DirectX::XMMATRIX matrix = DirectX::XMLoadFloat4x4(&worldTransform->matrix);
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
    if (m_parts->physicsScene)
    {
        for (const auto [entity, controller] : scene.registry().view<Physics::CharacterController>().each())
        {
            if (controller.playerInput)
            {
                m_parts->physicsScene->setCharacterInput(entity, move, jump);
            }
        }
    }
    // 2D characters walk along X: A or Left, D or Right.
    if (m_parts->physicsScene2D)
    {
        const float walk = (input.isDown(Key::D) || input.isDown(Key::Right) ? 1.0F : 0.0F) -
                           (input.isDown(Key::A) || input.isDown(Key::Left) ? 1.0F : 0.0F);
        for (const auto [entity, controller] : scene.registry().view<Physics2D::CharacterController2D>().each())
        {
            if (controller.playerInput)
            {
                m_parts->physicsScene2D->setCharacterInput(entity, walk, jump);
            }
        }
    }
}
} // namespace Meow2::Game
