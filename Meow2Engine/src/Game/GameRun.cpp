/// @file
/// @brief A game from scene to scene (GameRun.h).

#include "Meow2/Game/GameRun.h"

#include "Meow2/Audio/KeptSounds.h"
#include "Meow2/Core/Jobs/JobSystem.h"
#include "Meow2/Core/Memory/MemTag.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <thread>
#include <utility>

namespace Meow2::Game
{
namespace
{
constexpr std::string_view c_sceneExtension = ".m2scene";
} // namespace

/// @brief A scene whose models another thread reads. Stops and joins the thread when it goes.
struct GameRun::Loading
{
    Loading(GameWorld::LoadedScenePtr loadedScene, std::string scenePath)
        : scene(std::move(loadedScene))
        , path(std::move(scenePath))
    {
    }

    ~Loading()
    {
        cancelled = true; // checked before each model; the one being read is finished
        if (thread.joinable())
        {
            thread.join();
        }
    }

    Loading(const Loading&) = delete;
    Loading& operator=(const Loading&) = delete;

    /// @brief Starts reading the models. `scene` is the thread's until `done`.
    void start(Assets::AssetManager& assets, Log::Logger& log, std::uint32_t threads)
    {
        thread = std::thread{[this, &assets, &log, threads]
                             {
                                 const Memory::MemTagScope tag{Memory::MemTag::Assets};
                                 // Its own job system: the game's belongs to the main thread, which goes on using it.
                                 // Half the threads, so the loading screen keeps its frame rate.
                                 Jobs::JobSystem jobs{{.threadCount = threads}, log};
                                 GameWorld::readModels(*scene, assets, log, &jobs,
                                                       [this](double done01)
                                                       {
                                                           progress = done01;
                                                           return !cancelled;
                                                       });
                                 done = true;
                             }};
    }

    GameWorld::LoadedScenePtr scene;    ///< What's being loaded.
    std::string path;                   ///< Its virtual path.
    std::atomic<double> progress = 0.0; ///< 0 to 1.
    std::atomic<bool> cancelled = false;
    std::atomic<bool> done = false; ///< The thread is finished with `scene`.
    std::thread thread;
};

GameRun::GameRun(Passkey /*key*/, GameRunDeps deps)
    : m_deps(std::move(deps))
    , m_scene(m_deps.startScene)
{
    if (m_deps.session.audio != nullptr)
    {
        m_keptSounds = std::make_unique<Audio::KeptSounds>(*m_deps.session.audio);
        m_deps.session.keptSounds = m_keptSounds.get();
    }
    m_deps.session.game =
        Scripting::ScriptGame{.openScene = [this](std::string_view scene, std::string_view loading) -> Result<void>
                              {
                                  // Found now, so a wrong name is an error where the script asks; read at the end of
                                  // the frame.
                                  Result<std::string> path = findScene(scene);
                                  if (!path)
                                  {
                                      return Unexpected<Error>{path.error()};
                                  }
                                  Result<std::string> screen =
                                      loading.empty() ? Result<std::string>{std::string{}} : findScene(loading);
                                  if (!screen)
                                  {
                                      return Unexpected<Error>{screen.error()};
                                  }
                                  m_request = Request{.scene = std::move(*path), .loading = std::move(*screen)};
                                  return {};
                              },
                              .currentScene =
                                  [this]
                              {
                                  const std::string prefix = m_deps.project + "/";
                                  return m_scene.starts_with(prefix) ? m_scene.substr(prefix.size()) : m_scene;
                              },
                              .loadingProgress = [this] { return loadingProgress(); },
                              .quit = [this] { m_ended = true; },
                              .values = &m_values,
                              .saves = m_deps.saves};
}

Result<std::unique_ptr<GameRun>> GameRun::start(GameRunDeps deps)
{
    auto run = std::make_unique<GameRun>(Passkey{}, std::move(deps));
    if (Result<void> started = run->startSession(); !started)
    {
        return Unexpected<Error>{started.error()};
    }
    return run;
}

GameRun::~GameRun()
{
    m_loading.reset(); // before the session: its thread logs, and what onDestroy asks for won't happen anyway
    m_session.reset();
}

Result<void> GameRun::startSession()
{
    Result<std::unique_ptr<GameSession>> session = GameSession::start(m_deps.session);
    if (!session)
    {
        return Unexpected<Error>{session.error()};
    }
    m_session = std::move(*session);
    if (m_deps.sessionChanged)
    {
        m_deps.sessionChanged(m_session.get());
    }
    return {};
}

Result<std::string> GameRun::findScene(std::string_view name) const
{
    std::string file{name};
    if (!file.ends_with(c_sceneExtension))
    {
        file += c_sceneExtension;
    }
    const FileSystem::FileSystem& files = m_deps.session.world.assets().files();
    // Where scenes are first, folders in there too ("Boss/Arena"); then the whole path in the project.
    for (const std::string_view folder : {"Scenes/", ""})
    {
        std::string path = std::format("{}/{}{}", m_deps.project, folder, file);
        if (!name.empty() && files.fileSize(path))
        {
            return path;
        }
    }
    return fail(ErrorCode::NotFound, std::format("there's no scene '{}' in the project", name));
}

void GameRun::fixedUpdate(float seconds)
{
    if (m_session)
    {
        m_session->fixedUpdate(seconds);
    }
}

void GameRun::update(float seconds)
{
    if (!m_session)
    {
        return;
    }
    m_session->update(seconds);
    if (!m_session->paused() && !m_ended)
    {
        changeScene();
    }
}

Result<GameWorld::LoadedScenePtr> GameRun::load(const std::string& path) const
{
    GameWorld& world = m_deps.session.world;
    return m_deps.startText && path == m_deps.startScene ? world.loadSceneText(*m_deps.startText, path)
                                                         : world.loadScene(path);
}

void GameRun::changeScene()
{
    Assets::AssetManager& assets = m_deps.session.world.assets();
    Log::Logger& log = m_deps.session.log;
    Jobs::JobSystem& jobs = m_deps.session.jobs;
    if (!m_request)
    {
        if (m_loading && m_loading->done)
        {
            const std::unique_ptr<Loading> loaded = std::move(m_loading);
            loaded->thread.join();
            show(std::move(loaded->scene), loaded->path);
        }
        return;
    }
    const Request request = std::move(*m_request);
    m_request.reset();
    m_loading.reset(); // the last scene asked for wins
    // Read before anything goes: a damaged file leaves the player where they are.
    Result<GameWorld::LoadedScenePtr> next = load(request.scene);
    if (!next)
    {
        MEOW2_LOG_ERROR(log, "The scene stays: {} can't be opened: {}", request.scene, next.error());
        return;
    }
    if (!request.loading.empty())
    {
        Result<GameWorld::LoadedScenePtr> screen = load(request.loading);
        if (screen)
        {
            GameWorld::readModels(**screen, assets, log, &jobs);
            m_loading = std::make_unique<Loading>(std::move(*next), request.scene);
            m_loading->start(assets, log, std::max(jobs.threadCount() / 2, 1U));
            show(std::move(*screen), request.loading);
            return;
        }
        MEOW2_LOG_ERROR(log, "No loading screen: {} can't be opened: {}", request.loading, screen.error());
    }
    GameWorld::readModels(**next, assets, log, &jobs);
    show(std::move(*next), request.scene);
}

void GameRun::show(GameWorld::LoadedScenePtr loaded, const std::string& path)
{
    if (m_deps.sessionChanged)
    {
        m_deps.sessionChanged(nullptr);
    }
    m_seconds += m_session->seconds();
    m_session.reset(); // onDestroy, while its scene is still there
    m_request.reset(); // what an onDestroy asked for comes too late
    static_cast<void>(m_deps.session.world.showScene(std::move(loaded), m_deps.freshGpu)); // its warnings are logged
    m_scene = path;
    ++m_sceneChanges;
    if (const Result<void> started = startSession(); !started)
    {
        MEOW2_LOG_ERROR(m_deps.session.log, "The game ends: {} can't start: {}", path, started.error());
        m_ended = true;
    }
}

double GameRun::loadingProgress() const
{
    return m_loading ? m_loading->progress.load() : 1.0;
}

double GameRun::seconds() const
{
    return m_seconds + (m_session ? m_session->seconds() : 0.0);
}
} // namespace Meow2::Game
