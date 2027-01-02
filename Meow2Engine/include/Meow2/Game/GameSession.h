#pragma once

/// @file
/// @brief GameSession: a scene being played: its physics (3D and 2D), scripts, sound and player input. What the
///        editor's Play runs and what Meow2Player runs for a whole game.

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Core/Time/TimeScale.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Audio
{
class AudioSystem;
class KeptSounds;
class SoundBank;
} // namespace Meow2::Audio

namespace Meow2::Input
{
class InputActions;
class InputSystem;
} // namespace Meow2::Input

namespace Meow2::Ai
{
class BehaviorRunner;
} // namespace Meow2::Ai

namespace Meow2::Navigation
{
class FlightScene;
class NavigationScene;
} // namespace Meow2::Navigation

namespace Meow2::Physics
{
class PhysicsLibrary;
} // namespace Meow2::Physics

namespace Meow2::Physics2D
{
class PhysicsLibrary2D;
} // namespace Meow2::Physics2D

namespace Meow2::Renderer
{
struct Tilemap;
} // namespace Meow2::Renderer

namespace Meow2::Game
{
/// @brief A tilemap's cells as a grid for 2D physics: a cell is solid when it holds a tile. At most 4096 cells a side.
/// @param map The tilemap.
/// @return The grid, width × height cells, row by row.
[[nodiscard]] Physics2D::TileGrid tileGridOf(const Renderer::Tilemap& map);

/// @brief What a GameSession uses. Plain data; everything must outlive the session.
struct GameSessionDeps
{
    GameWorld& world;      ///< The scene that plays.
    Jobs::JobSystem& jobs; ///< Runs the physics steps.
    Log::Logger& log;      ///< Receives what couldn't be built or run.
    /// @brief The physics library; null: the scene's RigidBody and Collider components don't simulate.
    Physics::PhysicsLibrary* physics = nullptr;
    /// @brief 2D physics (RigidBody2D, Collider2D, Joint2D, CharacterController2D); null: they don't move.
    Physics2D::PhysicsLibrary2D* physics2D = nullptr;
    /// @brief Drives `playerInput` characters (W, A, S, D and Space; in 2D A and D or the arrows, and Space) and
    ///        scripts' input; null: nothing does.
    Input::InputSystem* input = nullptr;
    /// @brief The project's named input actions, for scripts; null: none. The app's, so that it can load and save the
    ///        controls the player chose (loadPlayerControls()).
    Input::InputActions* actions = nullptr;
    /// @brief The project's collision layers besides "Default", for both kinds of physics and scripts' queries.
    std::vector<Physics::CollisionLayerDesc> collisionLayers{};
    Scripting::DotNetLibrary* dotnet = nullptr; ///< Runs C# scripts; null: they fail to load.
    Audio::AudioSystem* audio = nullptr;        ///< Plays AudioSources and scripts' sounds; null: silence.
    Audio::SoundBank* sounds = nullptr;         ///< The sound assets; null: silence, as without `audio`.
    /// @brief Sounds that play on when the scene changes (GameRun sets it); null: they end with this scene.
    Audio::KeptSounds* keptSounds = nullptr;
    /// @brief The project's script language: scripts in the other one are reported and not run. Empty: every language
    ///        runs.
    std::optional<Scripting::ScriptLanguage> projectLanguage{};
    /// @brief Where scripts compiled when the game was packed are (`<folder>/<script id>.dll`, a virtual path); empty:
    ///        every script is compiled from its source. A C# script with an assembly there isn't compiled, so its
    ///        source needn't exist (packed games leave it out).
    std::string compiledScripts{};
    /// @brief Whether changed script and behaviour tree files are reloaded while playing (checked twice a second): the
    /// editor's hot
    ///        reload. A packed game doesn't change.
    bool reloadScripts = true;
    /// @brief The game this scene is part of, for scripts' `game.*`, `save.*` and `scene.open` (GameRun sets it);
    ///        unset: they fail.
    Scripting::ScriptGame game{};
    /// @brief Receives text a game UI input field copies or cuts (Ctrl+C, Ctrl+X): the app's clipboard. Null: dropped.
    std::function<void(std::string_view text)> copyText{};
};

/// @brief A scene being played: made by start(), it builds the scene's physics (3D and 2D), plays its sound and runs
///        its scripts until it's destroyed.
///
/// - **start():** a PhysicsWorld and PhysicsScene from the RigidBody, Collider, Joint and CharacterController
///   components, a 2D world when the scene is 2D or has 2D bodies, an AudioScene that plays the `playOnStart` sources,
///   then the scripts (each `onStart`, after the bodies exist). What can't be built is a warning (warnings()), not a
///   refusal: a game with a broken script still runs.
/// - **fixedUpdate():** player input to `playerInput` characters, the scripts' `onFixedUpdate`, the behaviour trees,
///   the characters finding their way (NavigationScene, FlightScene), the physics steps, then the steps' contact and
///   sensor events to the scripts.
/// - **update():** the game UI's events (clicks, value changes) to the scripts, `onUpdate`, the sound sources and
///   listener moved where the frame left them, and (with `reloadScripts`) changed scripts reloaded.
/// - **Slow motion** (Time::TimeScale, set by scripts through `time`): both are given real seconds and pass on fewer.
///   Below Time::TimeScale::c_frozenBelow the fixed steps are left out and update() goes on with 0 seconds. The game
///   UI, the sounds' own speed and the camera's shake keep real time.
/// - **Paused** (setPaused()): nothing steps or runs, the voices pause, and the UI's events are dropped.
/// - **Destroyed:** the scripts' `onDestroy` first (while the bodies and sounds still exist), then the voices stop and
///   the physics goes. The scene itself stays as the session left it: the editor puts it back from its snapshot.
/// @par Thread safety
/// Not thread-safe; the main thread (the physics steps run jobs internally).
/// @par Lifetime
/// The world's scene must not be replaced while a session plays it: the bodies and scripts point into it.
class GameSession
{
public:
    /// @brief Starts playing the world's current scene.
    /// @param deps What it uses.
    /// @return The session, or why not (the physics library can't make a world).
    [[nodiscard]] static Result<std::unique_ptr<GameSession>> start(const GameSessionDeps& deps);

    /// @brief Ends playing: the scripts' `onDestroy`, the voices stopped, the physics gone.
    ~GameSession();

    GameSession(const GameSession&) = delete;            ///< Not copyable: owns the scene's physics and scripts.
    GameSession& operator=(const GameSession&) = delete; ///< Not copyable.

    /// @brief One fixed step of the game (nothing while paused or frozen()).
    /// @param realSeconds The step (the game loop's fixed step), before slow motion.
    void fixedUpdate(float realSeconds);

    /// @brief One frame of the game (nothing but dropping the UI's events while paused).
    /// @param realSeconds The frame's time (the game loop's clamped delta), before slow motion.
    void update(float realSeconds);

    /// @brief Pauses or resumes: nothing steps or runs, and the voices pause.
    /// @param paused True to pause.
    void setPaused(bool paused);

    /// @brief Makes a copy of a prefab in the running game (`scene.spawn`): its bodies and sounds at once, its scripts
    ///        before the next step or frame; behaviour trees and agents pick it up in theirs.
    /// @param prefab The `.m2prefab` asset.
    /// @param place  Where it goes.
    /// @return Its root; or GameWorld::spawnPrefab()'s error, or ErrorCode::Cancelled while the session ends.
    Result<entt::entity> spawnPrefab(AssetId prefab, const Scripting::PrefabPlace& place = {});

    /// @brief Loads what a prefab's copies need (`scene.preload`): its models, scripts and sounds.
    /// @param prefab The `.m2prefab` asset.
    /// @return Nothing, or why the prefab can't be read.
    Result<void> preloadPrefab(AssetId prefab);

    /// @brief Whether it's paused.
    /// @return True after setPaused(true).
    [[nodiscard]] bool paused() const
    {
        return m_paused;
    }

    /// @brief How fast it runs (1 is normal), as its scripts left it.
    /// @return The scale; starts at 1 with every session.
    [[nodiscard]] float timeScale() const
    {
        return m_time.scale();
    }

    /// @brief Whether slow motion is so slow that fixedUpdate() does nothing: the app then leaves the fixed step's key
    ///        presses for the next step that runs (Input::InputSystem::endFixedStep()).
    /// @return True in a freeze frame; false while paused.
    [[nodiscard]] bool frozen() const
    {
        return !m_paused && m_time.frozen();
    }

    /// @brief How long it has played, not counting pauses.
    /// @return Seconds of fixed steps, as the game sees them: slow motion counts for less.
    [[nodiscard]] double seconds() const
    {
        return m_seconds;
    }

    /// @brief How many 3D bodies play.
    /// @return The count; 0 without physics.
    [[nodiscard]] std::size_t bodies() const;

    /// @brief How many 2D bodies play.
    /// @return The count; 0 without 2D bodies.
    [[nodiscard]] std::size_t bodies2D() const;

    /// @brief How many script instances run.
    /// @return The count.
    [[nodiscard]] std::size_t scriptInstances() const;

    /// @brief How many script instances stopped after an error.
    /// @return The count.
    [[nodiscard]] std::size_t stoppedScripts() const;

    /// @brief What couldn't be built at start(): physics, sound and scripts.
    /// @return One message per problem.
    [[nodiscard]] const std::vector<std::string>& warnings() const
    {
        return m_warnings;
    }

    /// @brief The scripts' errors so far, with file and line, then the behaviour trees' (a tree that can't run, a
    ///        function no script has) and the navigation's.
    /// @return One message per error.
    [[nodiscard]] std::vector<std::string> scriptErrors() const;

    /// @brief How many entities run a behaviour tree.
    /// @return The count.
    [[nodiscard]] std::size_t behaviorTrees() const;

    /// @brief An entity's behaviour tree at work: its blackboard, and which nodes ran and how they ended.
    /// @param entity The entity.
    /// @return The runner, until the session next steps; null when it runs no tree.
    [[nodiscard]] const Ai::BehaviorRunner* behaviorOf(entt::entity entity) const;

    /// @brief The scene's navigation at work: its mesh, and where its agents are going.
    /// @return It, while the session lives; without a mesh when nothing has needed one.
    [[nodiscard]] const Navigation::NavigationScene& navigation() const;

    /// @brief What flies through the scene, and where to.
    /// @return It, while the session lives.
    [[nodiscard]] const Navigation::FlightScene& flight() const;

private:
    /// @brief Only start() can make one: the constructor needs a value of this private type.
    struct Passkey
    {
    };

public:
    /// @brief An empty session; use start().
    /// @param passkey Proves the caller is start().
    /// @param deps    What it uses.
    GameSession(Passkey passkey, const GameSessionDeps& deps);

private:
    /// @brief The parts of the session (physics, sound, scripts); private to GameSession.cpp.
    struct Parts;

    /// @brief Destroys the entities whose effects are over and that asked for it (ParticleEmitter::destroyWhenDone).
    void destroyFinishedEffects();

    /// @brief Hands the keyboard (W, A, S, D relative to the main camera, Space) to the `playerInput` characters.
    void feedPlayerInput();

    GameSessionDeps m_deps;
    std::unique_ptr<Parts> m_parts;      ///< Physics, sound and scripts.
    std::vector<std::string> m_warnings; ///< From start().
    Time::TimeScale m_time;              ///< Slow motion, set by the scripts.
    double m_seconds = 0.0;              ///< Played so far.
    double m_sinceReload = 0.0;          ///< Seconds since the scripts were last checked for changes.
    bool m_said2D = false;               ///< Said once that a spawned copy's 2D bodies can't move here.
    bool m_paused = false;               ///< setPaused().
};
} // namespace Meow2::Game
