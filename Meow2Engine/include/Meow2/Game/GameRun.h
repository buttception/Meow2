#pragma once

/// @file
/// @brief GameRun: a whole game from its start scene to its end: scenes one after another, a loading screen between
///        them, and the values and saved games scripts keep across them.

#include <Meow2/Core/Result.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Game/GpuLoading.h>
#include <Meow2/Scripting/SaveFiles.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Game
{
/// @brief What a GameRun uses. Plain data; everything must outlive the run.
struct GameRunDeps
{
    GameSessionDeps session;               ///< What each scene is played with; `game` is the run's to fill in.
    GameWorld::FreshGpu freshGpu{};        ///< Empties the GPU scene for the next scene; unset without a GPU.
    GpuLoading gpuLoading{};               ///< Prepares GPU scenes ahead; unset without a GPU.
    Scripting::SaveFiles* saves = nullptr; ///< The player's saved games; null: `save.*` fails.
    std::string project{};                 ///< The project's virtual folder, which scripts' scene paths start from.
    std::string startScene{};              ///< The virtual path of the scene the world shows; "" if never saved.
    /// @brief The start scene as text, for one with unsaved edits (the editor's Play): opening it again reads this
    ///        rather than its file. Unset: the file.
    std::optional<std::string> startText{};
    std::string loadingScene{}; ///< As scripts name it: shown when `scene.open` names none; "" for none.
    /// @brief Told before a scene's session goes (null) and when the next one has started.
    std::function<void(GameSession* session)> sessionChanged{};
};

/// @brief A running game: plays the world's scene, and changes it when a script asks (`scene.open`).
///
/// - **Changing scenes** waits for the end of the frame, since the scripts asking run in the scene that goes. The new
///   scene is read first, so one that's damaged is an error in the log and the old one plays on. Then the old scene's
///   session ends (`onDestroy`), the world and the GPU scene are replaced, and a new session starts.
/// - **With a loading scene** nothing slow happens on the main thread. Another thread reads the next scene's file and
///   prepares the loading scene, while the old scene plays on; then the loading scene plays like any other while the
///   thread reads and prepares the next one (models, textures, meshes, fonts) in a GPU scene of its own, whose textures
///   are copied to the GPU over several frames. Then it's shown, unless a script holds it back. Asking for the same
///   scene again meanwhile changes nothing; asking for another one drops the one being loaded.
/// - **Kept across scenes:** `game.set`'s values, the saved games, the input actions with the player's controls. Not
///   kept: entities, sounds, a locked mouse and `time.seconds`, which belong to a scene.
/// - **Its end:** `game.quit` only sets ended(); the app closes its window, or stops playing.
/// @par Thread safety
/// Not thread-safe; the main thread. It has a thread of its own only while a scene loads behind a loading screen; that
/// one touches only the scenes being loaded, which nothing else uses until it's done.
/// @par Lifetime
/// While it lives, nothing else may replace the world's scene. Destroying it ends the session and waits for a model
/// being read.
class GameRun
{
    /// @brief Lets only start() call the public constructor (std::make_unique needs a public one).
    class Passkey
    {
        friend class GameRun;
        Passkey() = default;
    };

public:
    /// @brief Starts playing the world's current scene.
    /// @param deps What it uses.
    /// @return The game, or why GameSession::start() failed.
    [[nodiscard]] static Result<std::unique_ptr<GameRun>> start(GameRunDeps deps);

    /// @brief For start() only.
    /// @param key  Only GameRun can make one.
    /// @param deps What it uses.
    GameRun(Passkey key, GameRunDeps deps);

    /// @brief Ends the session, and drops a scene being loaded.
    ~GameRun();

    GameRun(const GameRun&) = delete;            ///< Not copyable: owns the session.
    GameRun& operator=(const GameRun&) = delete; ///< Not copyable.

    /// @brief One fixed step of the game.
    /// @param seconds The step.
    void fixedUpdate(float seconds);

    /// @brief One frame of the game, then the scene change asked for, if any (not while paused).
    /// @param seconds The frame's time.
    void update(float seconds);

    /// @brief The scene being played.
    /// @return Its session; null after a scene that couldn't start (ended() is true then). It changes with the scene.
    [[nodiscard]] GameSession* session() const
    {
        return m_session.get();
    }

    /// @brief Whether the game is over: a script quit, or a scene couldn't start.
    /// @return True once it is; the app then ends the run.
    [[nodiscard]] bool ended() const
    {
        return m_ended;
    }

    /// @brief The playing scene.
    /// @return Its virtual path; "" for one that was never saved.
    [[nodiscard]] const std::string& scene() const
    {
        return m_scene;
    }

    /// @brief How much of the next scene is loaded.
    /// @return 0 to 1; 1 when none is loading.
    [[nodiscard]] double loadingProgress() const;

    /// @brief How long the game has been played, over all its scenes, not counting pauses.
    /// @return Seconds of fixed steps.
    [[nodiscard]] double seconds() const;

    /// @brief How many times the scene has changed.
    /// @return The count, loading scenes included.
    [[nodiscard]] std::size_t sceneChanges() const
    {
        return m_sceneChanges;
    }

private:
    struct Loading;

    /// @brief A change of scene a script asked for. Plain data.
    struct Request
    {
        std::string scene;   ///< The scene's virtual path.
        std::string loading; ///< The loading scene's; "" for none.
        friend bool operator==(const Request&, const Request&) = default;
    };

    /// @brief `scene.open`: finds the scenes, so a wrong name is an error where the script asks.
    [[nodiscard]] Result<void> request(std::string_view scene, const std::optional<std::string>& loading);

    /// @brief A scene as scripts name it (`Scenes/Level2.m2scene`, `Level2`) as a virtual path.
    [[nodiscard]] Result<std::string> findScene(std::string_view name) const;

    /// @brief Starts a session on the world's scene.
    [[nodiscard]] Result<void> startSession();

    /// @brief Does what `m_request` asks, and goes on with the scene being loaded.
    void changeScene();

    /// @brief The next step of the scene being loaded, if the last one is finished.
    void advanceLoading();

    /// @brief Gives the scene being loaded up without waiting for its thread.
    void dropLoading();

    /// @brief A scene for another thread to read (the start scene from its text, if there is one).
    [[nodiscard]] GameWorld::LoadedScenePtr begin(const std::string& path) const;

    /// @brief Reads a scene (the start scene from its text, if there is one).
    [[nodiscard]] Result<GameWorld::LoadedScenePtr> load(const std::string& path) const;

    /// @brief Replaces the playing scene by a loaded one.
    void show(GameWorld::LoadedScenePtr loaded, const std::string& path);

    GameRunDeps m_deps;
    Scripting::ScriptRecord m_values;                ///< `game.set`.
    std::string m_scene;                             ///< scene().
    std::optional<Request> m_request;                ///< Asked for, not done yet; the last one asked for wins.
    std::unique_ptr<Loading> m_loading;              ///< The scene being loaded behind a loading screen.
    std::vector<std::unique_ptr<Loading>> m_dropped; ///< Given up; each goes once its thread has noticed.
    bool m_hold = false;                             ///< `scene.holdLoading`, for the scene being played.
    double m_seconds = 0.0;                          ///< Of the scenes before this one.
    std::size_t m_sceneChanges = 0;                  ///< sceneChanges().
    bool m_ended = false;                            ///< ended().
    std::unique_ptr<Audio::KeptSounds> m_keptSounds; ///< Sounds that play on between scenes; null without sound.
    std::unique_ptr<GameSession> m_session;          ///< Last: its scripts' onDestroy may use everything above.
};
} // namespace Meow2::Game
