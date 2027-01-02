/// @file
/// @brief A game from scene to scene (GameRun.h).

#include "Meow2/Game/GameRun.h"

#include "Meow2/Audio/KeptSounds.h"
#include "Meow2/Core/Jobs/JobSystem.h"
#include "Meow2/Core/Memory/MemTag.h"
#include "Meow2/Graphics/Renderer/GpuScene.h"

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
constexpr std::uint32_t c_stalledUpdates = 10; ///< Updates without a texture copied before a scene is shown anyway.
constexpr double c_preparedShare = 0.9;        ///< Of the progress, before textures are copied.
} // namespace

/// @brief A scene on its way, and the loading screen before it, filled by a thread. Step by step: the main thread does
///        what only it may between the thread's two parts.
struct GameRun::Loading
{
    /// @brief What's going on.
    enum class Step : std::uint8_t
    {
        Reading,   ///< The thread reads the scene's file and prepares the loading screen.
        Waiting,   ///< For the main thread to start the second part, in a frame after the loading screen's first.
        Preparing, ///< The thread reads and prepares everything the scene draws.
        Copying,   ///< Its textures go to the GPU, some in each frame.
        Ready      ///< Shown as soon as nobody holds it.
    };

    Loading(Request asked, const GpuLoading& loadingGpu)
        : request(std::move(asked))
        , gpu(loadingGpu)
    {
    }

    ~Loading()
    {
        cancelled = true; // checked between models, textures and meshes; the ones being worked on are finished
        if (thread.joinable())
        {
            thread.join();
        }
        stopCopying();
    }

    Loading(const Loading&) = delete;
    Loading& operator=(const Loading&) = delete;

    /// @brief Runs `work` on the thread, with jobs of its own.
    template <typename Work>
    void run(Log::Logger& log, std::uint32_t threads, Work work)
    {
        done = false;
        thread = std::thread{[this, &log, threads, work = std::move(work)]
                             {
                                 const Memory::MemTagScope tag{Memory::MemTag::Assets};
                                 // Its own job system: the game's belongs to the main thread, which goes on using it.
                                 // Half the threads, so what's playing keeps its frame rate.
                                 Jobs::JobSystem jobs{{.threadCount = threads}, log};
                                 work(jobs);
                                 done = true;
                             }};
    }

    /// @brief Whether the thread has finished; joins it then.
    bool finished()
    {
        if (!done)
        {
            return false;
        }
        if (thread.joinable())
        {
            thread.join();
        }
        return true;
    }

    /// @brief Nobody copies textures of a scene that goes.
    void stopCopying()
    {
        if (std::exchange(copying, false))
        {
            gpu.copyAhead(nullptr);
        }
    }

    Request request;                    ///< What was asked for.
    const GpuLoading& gpu;              ///< The run's.
    Step step = Step::Reading;          ///< Main thread only.
    GameWorld::LoadedScenePtr screen;   ///< The loading screen; null once shown, or if it can't be.
    GameWorld::LoadedScenePtr next;     ///< The scene.
    std::optional<Error> screenError{}; ///< Why there's no loading screen. Written by the thread, as the next one is.
    std::optional<Error> error{};       ///< Why the scene can't be opened.
    bool copying = false;               ///< copyAhead() has been given the scene.
    std::uint64_t copyTotal = 0;        ///< Bytes of textures to copy.
    std::uint64_t copyLeft = 0;         ///< Of those, not copied yet.
    std::uint32_t stalled = 0;          ///< Updates in a row in which nothing was copied.
    std::atomic<double> progress = 0.0; ///< Of Preparing, 0 to 1.
    std::atomic<bool> cancelled = false;
    std::atomic<bool> done = true; ///< The thread is finished with everything above.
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
        Scripting::ScriptGame{.openScene = [this](std::string_view scene, const std::optional<std::string>& loading)
                              { return request(scene, loading); },
                              .holdLoading = [this](bool hold) { m_hold = hold; },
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

Result<void> GameRun::request(std::string_view scene, const std::optional<std::string>& loading)
{
    // Found now, so a wrong name is an error where the script asks; read at the end of the frame.
    Result<std::string> path = findScene(scene);
    if (!path)
    {
        return Unexpected<Error>{path.error()};
    }
    std::string screen;
    if (loading && !loading->empty())
    {
        Result<std::string> named = findScene(*loading);
        if (!named)
        {
            return Unexpected<Error>{named.error()};
        }
        screen = std::move(*named);
    }
    else if (!loading && !m_deps.loadingScene.empty())
    {
        // The project's: not the script's mistake if it's gone.
        if (Result<std::string> named = findScene(m_deps.loadingScene))
        {
            screen = std::move(*named);
        }
        else
        {
            MEOW2_LOG_WARN(m_deps.session.log, "The project's loading scene: {}", named.error());
        }
    }
    if (screen == *path)
    {
        screen.clear(); // the loading screen itself needs none
    }
    m_request = Request{.scene = std::move(*path), .loading = std::move(screen)};
    return {};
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
    m_dropped.clear();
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

GameWorld::LoadedScenePtr GameRun::begin(const std::string& path) const
{
    return m_deps.session.world.beginLoading(path, path == m_deps.startScene ? m_deps.startText : std::nullopt);
}

void GameRun::dropLoading()
{
    if (m_loading)
    {
        m_loading->cancelled = true;
        m_loading->stopCopying();
        m_dropped.push_back(std::move(m_loading));
    }
}

void GameRun::changeScene()
{
    std::erase_if(m_dropped, [](const std::unique_ptr<Loading>& loading) { return loading->finished(); });
    if (!m_request)
    {
        advanceLoading();
        return;
    }
    const Request request = std::move(*m_request);
    m_request.reset();
    if (m_loading && m_loading->request == request)
    {
        advanceLoading(); // a script that asks every frame until it happens
        return;
    }
    dropLoading(); // the last scene asked for wins
    Assets::AssetManager& assets = m_deps.session.world.assets();
    Log::Logger& log = m_deps.session.log;
    Jobs::JobSystem& jobs = m_deps.session.jobs;
    if (!request.loading.empty())
    {
        m_loading = std::make_unique<Loading>(request, m_deps.gpuLoading);
        m_loading->next = begin(request.scene);
        m_loading->screen = begin(request.loading);
        if (m_deps.gpuLoading.make)
        {
            GameWorld::giveGpu(*m_loading->screen, m_deps.gpuLoading.make());
        }
        m_loading->run(log, std::max(jobs.threadCount() / 2, 1U),
                       [&loading = *m_loading](Jobs::JobSystem& own)
                       {
                           // The scene first: a damaged file leaves the player where they are.
                           if (Result<void> read = GameWorld::readFile(*loading.next, own); !read)
                           {
                               loading.error = std::move(read.error());
                               return;
                           }
                           if (Result<void> read = GameWorld::readFile(*loading.screen, own); !read)
                           {
                               loading.screenError = std::move(read.error());
                               return;
                           }
                           GameWorld::prepare(*loading.screen, own, [&loading](double) { return !loading.cancelled; });
                       });
        return;
    }
    // Without a loading screen everything happens now. Read before anything goes, for the same reason.
    Result<GameWorld::LoadedScenePtr> next = load(request.scene);
    if (!next)
    {
        MEOW2_LOG_ERROR(log, "The scene stays: {} can't be opened: {}", request.scene, next.error());
        return;
    }
    GameWorld::readModels(**next, assets, log, &jobs);
    show(std::move(*next), request.scene);
}

void GameRun::advanceLoading()
{
    if (!m_loading)
    {
        return;
    }
    Loading& loading = *m_loading;
    Log::Logger& log = m_deps.session.log;
    if (loading.step == Loading::Step::Reading)
    {
        if (!loading.finished())
        {
            return;
        }
        if (loading.error)
        {
            MEOW2_LOG_ERROR(log, "The scene stays: {} can't be opened: {}", loading.request.scene, *loading.error);
            m_loading.reset();
            return;
        }
        loading.step = Loading::Step::Waiting;
        if (!loading.screenError)
        {
            show(std::move(loading.screen), loading.request.loading);
            return; // its first frame before anything else
        }
        MEOW2_LOG_ERROR(log, "No loading screen: {} can't be opened: {}", loading.request.loading,
                        *loading.screenError);
        loading.screen.reset();
    }
    if (loading.step == Loading::Step::Waiting)
    {
        if (m_deps.gpuLoading.make)
        {
            GameWorld::giveGpu(*loading.next, m_deps.gpuLoading.make());
        }
        loading.step = Loading::Step::Preparing;
        loading.run(log, std::max(m_deps.session.jobs.threadCount() / 2, 1U),
                    [&loading](Jobs::JobSystem& own)
                    {
                        GameWorld::prepare(*loading.next, own,
                                           [&loading](double part)
                                           {
                                               // Jobs report in any order: only ever upwards.
                                               double before = loading.progress;
                                               while (part > before &&
                                                      !loading.progress.compare_exchange_weak(before, part))
                                               {
                                               }
                                               return !loading.cancelled;
                                           });
                    });
        return;
    }
    Renderer::GpuScene* const gpu = loading.finished() ? GameWorld::gpuOf(*loading.next) : nullptr;
    if (loading.step == Loading::Step::Preparing && loading.finished())
    {
        loading.copyLeft = loading.copyTotal = gpu != nullptr ? gpu->pendingTextureBytes() : 0;
        loading.step = Loading::Step::Copying;
        if (loading.copyTotal > 0)
        {
            loading.copying = true;
            m_deps.gpuLoading.copyAhead(gpu);
            return;
        }
    }
    if (loading.step == Loading::Step::Copying)
    {
        const std::uint64_t left = gpu != nullptr ? gpu->pendingTextureBytes() : 0;
        loading.stalled = left < loading.copyLeft ? 0 : loading.stalled + 1;
        loading.copyLeft = left;
        // Nothing is copied while nothing is drawn (a hidden window): the scene then copies the rest when it's seen.
        if (left > 0 && loading.stalled < c_stalledUpdates)
        {
            return;
        }
        loading.stopCopying();
        loading.step = Loading::Step::Ready;
    }
    if (loading.step == Loading::Step::Ready && !m_hold)
    {
        const std::unique_ptr<Loading> loaded = std::move(m_loading);
        show(std::move(loaded->next), loaded->request.scene);
    }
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
    m_hold = false;
    static_cast<void>(m_deps.session.world.showScene(std::move(loaded), m_deps.freshGpu,
                                                     m_deps.gpuLoading.show)); // its warnings are logged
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
    if (!m_loading || m_loading->step == Loading::Step::Ready)
    {
        return 1.0;
    }
    if (m_loading->step != Loading::Step::Copying)
    {
        return m_loading->progress * c_preparedShare;
    }
    const double left = static_cast<double>(m_loading->copyLeft) / static_cast<double>(m_loading->copyTotal);
    return c_preparedShare + (1.0 - left) * (1.0 - c_preparedShare);
}

double GameRun::seconds() const
{
    return m_seconds + (m_session ? m_session->seconds() : 0.0);
}
} // namespace Meow2::Game
