#pragma once

/// @file
/// @brief PlayMode: the editor's Play and Stop. Physics runs on a snapshot's worth of scene, and Stop puts it back.

#include "Commands/EditorCommandRegistry.h"
#include "Commands/UndoStack.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Game/GameRun.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/Input/InputActions.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Meow2::Editor
{
class NavigationCommands;

/// @brief Where the project and the scene being played are. Plain data.
struct PlayedProject
{
    std::string mount;            ///< The project folder's mount.
    std::filesystem::path folder; ///< The project folder; games save in its Saves folder.
    std::string scene;            ///< The scene's path in the project; empty when it was never saved.
    std::string loadingScene{};   ///< The project's loading scene; empty for none.
};

/// @brief What PlayMode works with. Plain data; everything must outlive it.
struct PlayModeDeps
{
    EditorCommandRegistry& commands;  ///< Where `play.*` are registered.
    UndoStack& history;               ///< Paused while playing.
    GameWorld& world;                 ///< The scene that plays.
    Jobs::JobSystem& jobs;            ///< Runs the physics step.
    Physics::PhysicsLibrary* physics; ///< The physics library; null: Play is refused (no physics in this run).
    Log::Logger& log;                 ///< Receives what couldn't be simulated.
    /// @brief Drives `playerInput` characters (W, A, S, D and Space; in 2D A and D or the arrows, and Space); null:
    ///        nothing does.
    Input::InputSystem* input = nullptr;
    Physics2D::PhysicsLibrary2D* physics2D =
        nullptr; ///< 2D physics (RigidBody2D, Collider2D, Joint2D, CharacterController2D); null: they don't move.
    Scripting::DotNetLibrary* dotnet =
        nullptr;                         ///< Runs C# scripts (started at the first Play with one); null: they fail.
    Audio::AudioSystem* audio = nullptr; ///< Plays the scene's AudioSources and scripts' sounds; null: silence.
    Audio::SoundBank* sounds = nullptr;  ///< The sound assets (shared with the asset commands); null as with audio.
    /// @brief The open project's script language, asked at each Play (scripts in another are reported and skipped);
    ///        empty, or returning nothing: every language runs.
    std::function<std::optional<Scripting::ScriptLanguage>()> projectLanguage{};
    /// @brief The open project's input actions, asked at each Play; empty: the game has none.
    std::function<std::vector<Input::InputAction>()> inputActions{};
    /// @brief The open project's collision layers, asked at each Play; empty: everything is in "Default".
    std::function<std::vector<Physics::CollisionLayerDesc>()> collisionLayers{};
    NavigationCommands* navigation = nullptr; ///< Shows the playing game's navigation; null: nothing does.
    /// @brief Empties the GPU scene when a script changes the scene; unset: without a GPU.
    Game::GameWorld::FreshGpu freshGpu{};
    Game::GpuLoading gpuLoading{}; ///< Prepares GPU scenes ahead (GameRunDeps::gpuLoading); unset without a GPU.
    /// @brief The file system the game's saves go through; null: scripts can't save.
    FileSystem::FileSystem* files = nullptr;
    /// @brief Where the project and the open scene are, asked at each Play; empty: scripts can't open scenes.
    std::function<PlayedProject()> project{};
};

/// @brief Play and Stop (owner decision 2026-11-27: Stop restores the scene, like Unity and Unreal).
///
/// - **Play** (`play.start`, Ctrl+P): the scene is written to text (GameWorld::snapshot()), a PhysicsWorld and a
///   PhysicsScene are made from its RigidBody and Collider components, and from then on every fixed step
///   (fixedUpdate(), called by the game loop) steps the physics, which moves the dynamic bodies' entities.
/// - **While playing:** the undo history is paused (nothing recorded, nothing undone: whatever happens is thrown
///   away), and the scene file commands are off (GameWorld::playing()). Selecting, moving the camera, inspecting and
///   even editing still work; edits are dropped at Stop like everything else.
/// - **Scripts** (Script components, M10): made when Play starts (after the physics bodies), each `onStart` called;
///   then `onFixedUpdate` before each physics step and `onUpdate` every frame (update()); a changed script file is
///   reloaded while playing, keeping its instances' state; `onDestroy` at Stop. Their errors are logged with file and
///   line and listed by `play.state`.
/// - **Sound** (M11): an AudioScene plays the AudioSources marked `playOnStart` when Play starts (sound files are
///   read again, so edits are heard), follows their entities and the listener every frame, and is what scripts'
///   sound functions use; Pause pauses every voice, and Stop silences them.
/// - **Pause** (`play.pause`, `play.resume`, Ctrl+Shift+P): the physics stops stepping and the scene stays as it is,
///   still playing, so it can be looked at and inspected; Stop still restores it.
/// - **The game is a Game::GameRun**, so scripts change scenes (`scene.open`), keep values between them, save games (in
///   the project's Saves folder) and end the game (`game.quit`, which is a Stop). Opening the scene Play started with
///   opens it as it was then, unsaved edits included.
/// - **Stop** (`play.stop`): the physics goes, and the scene is read back from the snapshot, with the same entity IDs,
///   so the selection survives. The GPU keeps its meshes, unless a script changed the scene.
/// - `behaviorTree.characters` (query): the playing entities that run a behaviour tree.
/// - `behaviorTree.state` (query): a playing entity's behaviour tree: its blackboard, and how each node stands.
/// - `play.state` (query): whether it's playing and paused, for how long, how many bodies, and what couldn't be built.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class PlayMode
{
public:
    /// @brief Registers `play.*`.
    /// @param deps What it works with.
    explicit PlayMode(const PlayModeDeps& deps);

    /// @brief Stops if playing, and removes its commands.
    ~PlayMode();

    PlayMode(const PlayMode&) = delete;            ///< Not copyable: registers commands.
    PlayMode& operator=(const PlayMode&) = delete; ///< Not copyable.

    /// @brief Starts playing.
    /// @return Nothing, or why not (already playing, no physics in this run, the scene can't be written).
    [[nodiscard]] Result<void> start();

    /// @brief Stops playing and restores the scene.
    /// @return Nothing, or why not (not playing; the snapshot can't be read, which keeps the played scene).
    Result<void> stop();

    /// @brief Whether it's playing.
    /// @return True between start() and stop().
    [[nodiscard]] bool playing() const
    {
        return m_run != nullptr;
    }

    /// @brief How many 2D bodies are playing (RigidBody2D and Collider2D).
    /// @return The count; 0 when not playing, or without 2D physics.
    [[nodiscard]] std::size_t bodies2D() const
    {
        return playing() ? m_run->session()->bodies2D() : 0;
    }

    /// @brief Whether playing is paused: the scene stays as it is, still playing (Stop still restores it).
    /// @return True between pause() and resume() or stop().
    [[nodiscard]] bool paused() const
    {
        return playing() && m_run->session()->paused();
    }

    /// @brief Pauses or resumes playing.
    /// @param paused True to pause, false to resume.
    /// @return Nothing, or why not (not playing).
    Result<void> setPaused(bool paused);

    /// @brief One fixed step of the game while playing and not paused (nothing otherwise): steps the physics.
    /// @param seconds The step (the game loop's fixed step).
    void fixedUpdate(float seconds);

    /// @brief One frame while playing and not paused (nothing otherwise): the scripts' `onUpdate`, and every half
    ///        second a check for changed script files, which are reloaded.
    /// @param seconds The frame's time (the game loop's clamped delta).
    void update(float seconds);

private:
    /// @brief Puts the scene from before Play back after a script changed the scene.
    Result<void> reopen();
    /// @brief The playing scene's path in the project; empty when it was never saved.
    [[nodiscard]] std::string playedScene() const;
    /// @brief Registers `play.start`, `play.stop`, `play.pause`, `play.resume` and `play.state`.
    void registerCommands();
    /// @brief Registers `behaviorTree.characters` and `behaviorTree.state`: who runs a tree, and what it does.
    void registerBehaviorState();

    PlayModeDeps m_deps;
    std::string m_snapshot;                        ///< The scene as it was at Play.
    Input::InputActions m_actions;                 ///< The playing game's; controls its scripts change last until Stop.
    std::unique_ptr<Scripting::SaveFiles> m_saves; ///< The playing game's saves; null when not playing.
    std::unique_ptr<Game::GameRun> m_run;          ///< The game while playing: its scene's physics, sound and scripts.
    std::vector<std::string> m_warnings;           ///< From the last start, kept for play.state after Stop.
    double m_seconds = 0.0;                        ///< How long the last Play ran (kept after Stop).
};
} // namespace Meow2::Editor
