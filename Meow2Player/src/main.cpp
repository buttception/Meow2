/// @file
/// @brief Meow2Player entry point (composition root): runs a game package (`.m2pak`, techstack.md §15).
///
/// Sets up logging, crash dumps and settings, prints its name and the engine version (checked by the smoke tests),
/// opens the package given by `--package <file>` (else the one `.m2pak` next to the exe) and plays its start scene
/// with physics, scripts, sound and the game UI, drawn from the scene's main camera. Without a package, or with one
/// it can't open, it says why and shows an empty window. `player.render = false` (or the offscreen video driver)
/// runs the game without drawing (smoke tests).

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Config/Config.h>
#include <Meow2/Core/CpuFeatures.h>
#include <Meow2/Core/Crash/CrashHandler.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/AssertLogging.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/LeakCheck.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Process.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Core/Time/FrameClock.h>
#include <Meow2/Core/Time/GameLoop.h>
#include <Meow2/Core/Time/GameLoopConfig.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Game/GameInput.h>
#include <Meow2/Game/GameRenderer.h>
#include <Meow2/Game/GameRun.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Graphics/Renderer/PerformanceOverlay.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Packaging/GamePackage.h>
#include <Meow2/Packaging/PlayerBuild.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputEvents.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Platform/Input/SdlGamepadSource.h>
#include <Meow2/Platform/Input/SdlInputSource.h>
#include <Meow2/Platform/Platform.h>
#include <Meow2/Platform/Window/Window.h>
#include <Meow2/Platform/Window/WindowConfig.h>
#include <Meow2/Platform/Window/WindowEvents.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
/// @brief The package named by `--package <file>`, if any.
std::optional<std::filesystem::path> packageArgument(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::string_view{argv[i]} == "--package")
        {
            return std::filesystem::path{argv[i + 1]};
        }
    }
    return std::nullopt;
}

/// @brief UTF-8 text as a path (a plain std::string would be read in Windows' ANSI code page).
std::filesystem::path utf8Path(std::string_view text)
{
    return std::filesystem::path{std::u8string{text.begin(), text.end()}};
}

/// @brief A whole file's bytes; empty when it can't be read.
std::vector<std::byte> readFileBytes(const std::filesystem::path& path)
{
    std::ifstream file{path, std::ios::binary};
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(chars.size());
    std::transform(chars.begin(), chars.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
    return bytes;
}
} // namespace

int main(int argc, char** argv)
{
    // First: a CPU without this build's instruction sets (AVX2) gets a clear message instead of a crash.
    if (!Meow2::checkCpuFeatures("Meow2Player"))
    {
        return 1;
    }

    // Composition root (techstack.md §18): everything is created here, in dependency order.
    const std::filesystem::path logDirectory =
        Meow2::Log::logDirectoryFromArguments(argc, argv).value_or(Meow2::Log::defaultLogDirectory());
    Meow2::Log::LogSystem logSystem{{.appName = "Player", .directory = logDirectory}};
    Meow2::Log::Logger engineLog = logSystem.createLogger("Engine");
    Meow2::Log::Logger appLog = logSystem.createLogger("Player");
    const Meow2::Log::ScopedAssertLogging assertLogging{engineLog};
    MEOW2_PROFILE_THREAD_NAME("Main");
    std::filesystem::path dumpPath =
        logSystem.filePath().empty() ? logDirectory / "Meow2Player_crash.dmp" : logSystem.filePath();
    dumpPath.replace_extension(".dmp"); // a crash writes Meow2Player_<date>_<time>.dmp next to the log
    const Meow2::Crash::CrashHandler crashHandler{{.dumpPath = dumpPath}, engineLog};
    // The scripts' API table is built once, on first use, and freed after main returns: built here, before the
    // leak check takes its baseline, so it isn't reported as a leak.
    static_cast<void>(Meow2::Scripting::scriptApi());
    // Last of the infrastructure: everything created after it is gone when it checks for leaks at the end of main.
    const Meow2::Memory::ScopedLeakCheck leakCheck{Meow2::Memory::globalTracker(), engineLog};
    // Settings (techstack.md §3): Meow2Player.toml next to the exe (or --config <path>), --set key=value overrides.
    Meow2::Config::Config config = Meow2::Config::openAppConfig("Player", argc, argv, engineLog);
    // Work on all cores (techstack.md §19). jobs.threadCount = 0: one thread per hardware thread.
    const std::int64_t jobThreads = config.getInt("jobs.threadCount", 0);
    Meow2::Jobs::JobSystem jobs{
        {.threadCount = static_cast<std::uint32_t>(std::clamp<std::int64_t>(jobThreads, 0, 256))}, engineLog};
    // Things that happen (window and input events) are delivered through it (techstack.md §22).
    Meow2::Events::EventBus events{Meow2::Memory::globalTracker()};
    // Keyboard, mouse and gamepads (techstack.md §9), fed by the SDL input sources below.
    Meow2::Input::InputSystem input{events};

    std::printf("Meow2Player (Meow2 Engine %s, %s/%s/%s)\n", Meow2::getVersionString(), Meow2::c_platformName,
                Meow2::c_compilerName, Meow2::c_configName);
    // Which build this is, readable from the file too: the editor picks the player to export a game with by it.
    std::printf("%s\n", Meow2::Packaging::playerBuildMarker());
    MEOW2_LOG_INFO(appLog, "Meow2Player started: engine {}, {} / {} / {}", Meow2::getVersionString(),
                   Meow2::c_platformName, Meow2::c_compilerName, Meow2::c_configName);
    MEOW2_LOG_INFO(appLog, "Log file: {}", logSystem.filePath().string());

    // One window (techstack.md §9). platform.videoDriver = "offscreen" runs without a desktop (tests, CI).
    Meow2::Result<Meow2::Platform::Platform> platform = Meow2::Platform::Platform::create(
        {.videoDriver = config.getString("platform.videoDriver", "")}, engineLog, events);
    if (!platform)
    {
        MEOW2_LOG_ERROR(appLog, "Can't start the windowing layer: {}", platform.error());
        return 1;
    }
    const Meow2::Platform::WindowDesc windowDesc =
        Meow2::Platform::windowDescFromConfig(config, {.title = "Meow2Player"}, engineLog);
    Meow2::Result<Meow2::Platform::Window> window = Meow2::Platform::Window::create(*platform, engineLog, windowDesc);
    if (!window)
    {
        MEOW2_LOG_ERROR(appLog, "Can't open the window: {}", window.error());
        return 1;
    }
    // SDL keyboard, mouse and text → input (techstack.md §9). Destroyed before the Platform: declared after it.
    const Meow2::Input::SdlInputSource keyboardAndMouse{*platform, input};
    // Gamepads are optional: without them (no gamepad support on this machine) the app still runs.
    Meow2::Result<Meow2::Input::SdlGamepadSource> gamepads =
        Meow2::Input::SdlGamepadSource::create(*platform, input, engineLog);
    if (!gamepads)
    {
        MEOW2_LOG_WARN(appLog, "Gamepads unavailable: {}", gamepads.error());
    }

    // The game (techstack.md §15): a package's project mounted at game/, its cooked shaders at cooked/.
    const std::filesystem::path exeFolder = Meow2::executablePath().parent_path();
    Meow2::UuidGenerator ids;
    Meow2::FileSystem::FileSystem files{engineLog};
    Meow2::Assets::AssetManager assets{files, ids, engineLog};
    // What scene files hold: every component the engine knows.
    Meow2::Scene::ComponentRegistry components;
    Meow2::Scene::registerSceneComponents(components);
    Meow2::Renderer::registerRenderComponents(components);
    Meow2::Physics::registerPhysicsComponents(components);
    Meow2::Physics2D::registerPhysics2DComponents(components);
    Meow2::Scripting::registerScriptComponents(components);
    Meow2::Audio::registerAudioComponents(components);
    Meow2::Ai::registerAiComponents(components);
    Meow2::Navigation::registerNavigationComponents(components);
    Meow2::Animation::registerAnimationComponents(components);
    Meow2::Effects::registerEffectComponents(components);
    Meow2::GameUi::registerUiComponents(components);
    std::optional<Meow2::Packaging::OpenedGame> game;
    {
        const std::optional<std::filesystem::path> named = packageArgument(argc, argv);
        Meow2::Result<std::filesystem::path> packagePath =
            named ? Meow2::Result<std::filesystem::path>{*named} : Meow2::Packaging::findGamePackage(exeFolder);
        Meow2::Result<Meow2::Packaging::OpenedGame> opened =
            packagePath
                ? Meow2::Packaging::openGame(files, *packagePath, engineLog)
                : Meow2::Result<Meow2::Packaging::OpenedGame>{Meow2::Unexpected<Meow2::Error>{packagePath.error()}};
        if (opened)
        {
            game = std::move(*opened);
        }
        else
        {
            // Not fatal: the window stays open and empty, and says why (in the log and on stdout).
            MEOW2_LOG_ERROR(appLog, "No game to run: {}", opened.error());
            std::printf("No game to run: %s\n", opened.error().message.c_str());
        }
    }
    if (game)
    {
        window->setTitle(game->manifest.name);
        std::printf("Game: %s (%s scripts)\n", game->manifest.name.c_str(),
                    std::string{Meow2::Scripting::scriptLanguageName(game->manifest.scriptLanguage)}.c_str());
    }
    // Process-wide library state for physics; .NET for C# scripts, with the compiled scripts' API from the package, so
    // the compiler is never loaded.
    Meow2::Physics::PhysicsLibrary physics{engineLog};
    Meow2::Physics2D::PhysicsLibrary2D physics2D{engineLog};
    Meow2::Scripting::DotNetLibrary dotnet{engineLog, Meow2::Scripting::DotNetLibrary::defaultFolder(),
                                           game ? game->apiImage : std::vector<std::byte>{}};
    // Sound: the default device, or a silent output on the offscreen driver (tests) or with audio.output = "silent".
    const bool offscreen = window->nativeHandle().type == Meow2::Platform::NativeWindowType::None;
    std::unique_ptr<Meow2::Audio::AudioSystem> audio;
    std::unique_ptr<Meow2::Audio::SoundBank> sounds;
    if (game && Meow2::Audio::audioAvailable())
    {
        const bool silent = offscreen || config.getString("audio.output", "device") == "silent";
        Meow2::Result<std::unique_ptr<Meow2::Audio::AudioSystem>> made = Meow2::Audio::AudioSystem::create(
            engineLog, {.output = silent ? Meow2::Audio::AudioOutput::Silent : Meow2::Audio::AudioOutput::Device});
        if (made)
        {
            audio = std::move(*made);
            sounds = std::make_unique<Meow2::Audio::SoundBank>(*audio, assets, engineLog);
        }
        else
        {
            MEOW2_LOG_WARN(appLog, "No sound: {}", made.error());
        }
    }
    // The game UI's default font, from fonts/ next to the exe.
    const std::vector<std::byte> uiFont =
        readFileBytes(exeFolder / "fonts" / "BarlowSemiCondensed" / "BarlowSemiCondensed-Regular.ttf");
    if (uiFont.empty())
    {
        MEOW2_LOG_WARN(appLog, "Game UI font not found next to the exe");
    }
    Meow2::Game::GameWorld world{
        {.ids = ids, .jobs = jobs, .components = components, .assets = assets, .log = engineLog, .uiFont = uiFont}};
    // Drawn into the window, unless there's nothing to draw into (the offscreen driver) or player.render = false.
    std::unique_ptr<Meow2::Game::GameRenderer> renderer;
    std::optional<Meow2::Game::ViewportId> viewport;
    if (game && !offscreen && config.getBool("player.render", true))
    {
        const std::string backend = config.getString("rhi.backend", "vulkan");
        Meow2::Result<std::unique_ptr<Meow2::Game::GameRenderer>> made = Meow2::Game::GameRenderer::create(
            {.assets = assets, .events = events, .jobs = jobs, .log = engineLog},
            {.backend = backend == "d3d12" ? Meow2::Rhi::RhiBackend::D3D12 : Meow2::Rhi::RhiBackend::Vulkan,
             .validation = config.getBool("rhi.validation", false),
             .appName = "Meow2Player"});
        Meow2::Result<Meow2::Game::ViewportId> added =
            made ? (*made)->addWindowViewport(window->nativeHandle(), static_cast<std::uint32_t>(window->pixelWidth()),
                                              static_cast<std::uint32_t>(window->pixelHeight()), "Game")
                 : Meow2::Result<Meow2::Game::ViewportId>{Meow2::Unexpected<Meow2::Error>{made.error()}};
        if (added)
        {
            renderer = std::move(*made);
            viewport = *added;
            renderer->setParallax(*viewport, true); // the game's view moves parallax layers with its camera
            const std::string smoothing = config.getString("player.antiAliasing", "off");
            const std::optional<Meow2::Renderer::AntiAliasing> antiAliasing =
                Meow2::Renderer::parseAntiAliasing(smoothing);
            if (!antiAliasing)
            {
                MEOW2_LOG_WARN(appLog, "player.antiAliasing = \"{}\" isn't off, fxaa, msaa2, msaa4 or msaa8; using off",
                               smoothing);
            }
            renderer->setAntiAliasing(*viewport, antiAliasing.value_or(Meow2::Renderer::AntiAliasing::Off));
            renderer->setUpscaling(
                *viewport,
                {.method = Meow2::Renderer::parseUpscalingMethod(config.getString("player.upscaling", "off"))
                               .value_or(Meow2::Renderer::UpscalingMethod::Off),
                 .quality =
                     Meow2::Renderer::parseUpscalingQuality(config.getString("player.upscalingQuality", "quality"))
                         .value_or(Meow2::Renderer::UpscalingQuality::Quality),
                 .sharpness =
                     std::clamp(static_cast<float>(config.getFloat("player.upscalingSharpness", 0.0)), 0.0F, 1.0F)});
        }
        else
        {
            MEOW2_LOG_ERROR(appLog, "The game can't be drawn: {}", added.error());
        }
    }
    // The start scene, then the session that plays it: physics, scripts (compiled at pack time), sound.
    // The game's named input actions, with the controls the player chose in an earlier run.
    Meow2::Input::InputActions actions{game ? game->actions : std::vector<Meow2::Input::InputAction>{}};
    Meow2::Game::loadPlayerControls(config, actions, appLog);
    std::uint64_t savedControls = actions.revision();
    std::unique_ptr<Meow2::Scripting::SaveFiles> saves;
    std::unique_ptr<Meow2::Game::GameRun> run;
    if (game)
    {
        if (const Meow2::Result<std::size_t> scanned = assets.scan(Meow2::Packaging::c_gameMount); !scanned)
        {
            MEOW2_LOG_ERROR(appLog, "The game's assets can't be read: {}", scanned.error());
        }
        const auto freshGpu = [&renderer]() -> Meow2::Renderer::GpuScene*
        {
            if (renderer == nullptr || !renderer->resetScene())
            {
                return nullptr;
            }
            return &renderer->scene();
        };
        Meow2::Result<Meow2::Assets::SceneReadReport> opened = world.openScene(game->startScene, freshGpu);
        // The player's saved games: in the system's folder for them, or where player.saveFolder says (the tests).
        const std::string saveFolder = config.getString("player.saveFolder", "");
        const std::filesystem::path savedGames = Meow2::savedGamesDirectory();
        const std::filesystem::path folder =
            !saveFolder.empty() ? utf8Path(saveFolder)
                                : (savedGames.empty() ? savedGames : savedGames / utf8Path(game->manifest.name));
        saves = std::make_unique<Meow2::Scripting::SaveFiles>(files, folder);
        Meow2::Result<std::unique_ptr<Meow2::Game::GameRun>> started =
            opened
                ? Meow2::Game::GameRun::start({.session = {.world = world,
                                                           .jobs = jobs,
                                                           .log = engineLog,
                                                           .physics = &physics,
                                                           .physics2D = &physics2D,
                                                           .input = &input,
                                                           .actions = &actions,
                                                           .collisionLayers = game->collisionLayers,
                                                           .dotnet = &dotnet,
                                                           .audio = audio.get(),
                                                           .sounds = sounds.get(),
                                                           .projectLanguage = game->manifest.scriptLanguage,
                                                           .compiledScripts = game->compiledScripts,
                                                           .reloadScripts = false,
                                                           .copyText =
                                                               [&platform](std::string_view text)
                                                           {
                                                               platform->setClipboardText(text);
                                                           }},
                                               .freshGpu = freshGpu,
                                               .saves = saves.get(),
                                               .project = std::string{Meow2::Packaging::c_gameMount},
                                               .startScene = game->startScene})
                : Meow2::Result<std::unique_ptr<Meow2::Game::GameRun>>{Meow2::Unexpected<Meow2::Error>{opened.error()}};
        if (started)
        {
            run = std::move(*started);
        }
        else
        {
            MEOW2_LOG_ERROR(appLog, "The game can't start: {}", started.error());
            std::printf("The game can't start: %s\n", started.error().message.c_str());
        }
    }
    bool mouseLocked = false;                          // whether the window holds the mouse for the game
    std::vector<Meow2::GameUi::UiPointerEdge> uiEdges; // this frame's clicks, read by the game UI

    // Closing the window (or Ctrl+C, logoff) ends the loop. Declared after the window and the bus: destroyed first.
    bool running = true;
    const Meow2::Events::Subscription onClose = events.subscribe<Meow2::Platform::WindowCloseRequested>(
        [&running](const Meow2::Platform::WindowCloseRequested&) { running = false; });
    const Meow2::Events::Subscription onQuit = events.subscribe<Meow2::Platform::QuitRequested>(
        [&running](const Meow2::Platform::QuitRequested&) { running = false; });
    const Meow2::Events::Subscription onResize = events.subscribe<Meow2::Platform::WindowResized>(
        [&appLog]([[maybe_unused]] const Meow2::Platform::WindowResized& e) // unused in Release: no debug log
        {
            MEOW2_LOG_DEBUG(appLog, "Window resized: {}x{} ({}x{} pixels)", e.width, e.height, e.pixelWidth,
                            e.pixelHeight);
        });
    // Keys let go while another window has focus never send a release: release everything on focus loss.
    const Meow2::Events::Subscription onFocus = events.subscribe<Meow2::Platform::WindowFocusChanged>(
        [&input](const Meow2::Platform::WindowFocusChanged& e)
        {
            if (!e.focused)
            {
                input.releaseAll();
            }
        });

    // The performance overlay (F3: a counter, everything, off). In Release, what games are exported with, F3 is the
    // game's own unless overlay.key says otherwise.
    Meow2::Renderer::PerformanceOverlay overlay;
    overlay.setMode(
        Meow2::Renderer::overlayModeFromName(config.getString("overlay.mode", "off")).value_or(overlay.mode()));
    const bool overlayKey = config.getBool("overlay.key", MEOW2_CONFIG_RELEASE == 0);
    float workMilliseconds = 0.0F; // the loop's last turn
    const Meow2::Events::Subscription onOverlayKey = events.subscribe<Meow2::Input::KeyPressed>(
        [&overlay, &config, overlayKey](const Meow2::Input::KeyPressed& e)
        {
            if (overlayKey && e.key == Meow2::Input::Key::F3 && !e.repeat)
            {
                overlay.setMode(Meow2::Renderer::nextOverlayMode(overlay.mode()));
                config.setString("overlay.mode", Meow2::Renderer::overlayModeName(overlay.mode())); // saved at exit
            }
        });

    // The game loop (techstack.md §23): events, fixedUpdate × n (physics, scripts), update (scripts, UI, sound),
    // render. app.quitAfterFrames ends a smoke run.
    const std::int64_t quitAfterFrames = config.getInt("app.quitAfterFrames", 0);
    Meow2::Time::FrameClock clock;
    Meow2::Time::GameLoop loop{
        clock,
        events,
        Meow2::Time::gameLoopDescFromConfig(config, engineLog),
        {// Sleeps up to 16 ms while nothing is being drawn, instead of spinning a core. A game that's drawn is paced
         // by the display (vsync): sleeping on top of that would cost it frames. Input is applied right after the
         // pump, so its events are in the loop's first dispatch.
         .pumpEvents =
             [&platform, &input, &window, &renderer, &gamepads]
         {
             const bool drawing = renderer != nullptr && !window->minimized();
             platform->pumpEvents(std::chrono::milliseconds{drawing ? 0 : 16});
             if (gamepads)
             {
                 gamepads->update();
             }
             input.beginFrame();
         },
         // Gameplay's fixed step goes before endFixedStep(), which ends this step's latched presses.
         .fixedUpdate =
             [&input, &run](double seconds)
         {
             if (run)
             {
                 run->fixedUpdate(static_cast<float>(seconds));
             }
             if (const Meow2::Game::GameSession* session = run ? run->session() : nullptr;
                 session == nullptr || !session->frozen())
             {
                 input.endFixedStep(); // in a freeze frame no step ran, so a press waits for the next one that does
             }
         },
         .update =
             [&](double seconds)
         {
             const auto width = static_cast<std::uint32_t>(std::max(window->pixelWidth(), 1));
             const auto height = static_cast<std::uint32_t>(std::max(window->pixelHeight(), 1));
             if (run)
             {
                 // The UI is clicked on the layout the last frame drew, so what's clicked is what was seen. The SDL
                 // window reports the mouse in its units: scaled to pixels.
                 const float ratio =
                     static_cast<float>(width) / std::max(static_cast<float>(window->bounds().width), 1.0F);
                 const std::string pasted =
                     Meow2::Game::uiPasteRequested(input) ? platform->clipboardText() : std::string{};
                 world.interactUi(Meow2::Game::uiPointerInput(input, ratio, width, height, uiEdges),
                                  Meow2::Game::uiNavigationInput(input, pasted), static_cast<float>(seconds));
                 run->update(static_cast<float>(seconds));
                 if (run->ended())
                 {
                     running = false; // game.quit, or a scene that couldn't start
                 }
             }
             // What the scripts asked for this frame: the mouse, and controls to remember (saved at exit).
             if (input.mouseLockWanted() != mouseLocked)
             {
                 mouseLocked = input.mouseLockWanted();
                 window->setMouseLocked(mouseLocked);
             }
             if (actions.revision() != savedControls)
             {
                 savedControls = actions.revision();
                 Meow2::Game::savePlayerControls(actions, config);
             }
             world.setViewers(std::vector{
                 Meow2::Game::Viewer{.width = static_cast<float>(width), .height = static_cast<float>(height)}});
             world.setViewSize(width, height);
             world.update(renderer ? &renderer->scene() : nullptr);
             std::vector<Meow2::GameUi::UiQuad> ui = world.buildUi(width, height);
             std::vector<Meow2::GameUi::UiPanelPicture> worldUi = world.buildWorldUi();
             if (renderer && viewport)
             {
                 renderer->setEnvironment(world.environment().value_or(Meow2::Scene::Environment{}));
                 renderer->setSprites(world.sprites());
                 renderer->setSpriteLighting(world.spriteLighting());
                 renderer->setEffects(world.effects().frame());
                 world.compute().setResults(renderer->takeComputeResults());
                 renderer->setCompute(world.compute().runs());
                 renderer->setStars(world.stars());
                 renderer->setNebulas(world.nebulas().volumes(), world.nebulas().noise());
                 renderer->resize(*viewport, width, height);
                 renderer->setVisible(*viewport, !window->minimized());
                 renderer->updateOverlay(overlay, *viewport, clock.deltaSecondsFloat() * 1000.0F, workMilliseconds);
                 if (const std::optional<Meow2::GameUi::UiFont> font = world.defaultUiFont())
                 {
                     overlay.build(*font, width, height, window->displayScale(), Meow2::Renderer::OverlayCorner::Left,
                                   ui);
                 }
                 renderer->setUi(*viewport, std::move(ui));
                 renderer->setWorldUi(std::move(worldUi));
                 std::array<std::optional<Meow2::Game::ViewportCamera>, 1> cameras{};
                 cameras.at(*viewport) = world.gameCamera();
                 if (const Meow2::Result<void> drawn = renderer->renderFrame(cameras); !drawn)
                 {
                     MEOW2_LOG_ERROR(appLog, "Drawing the game failed: {}", drawn.error());
                 }
             }
             MEOW2_PROFILE_MEMORY(Meow2::Memory::globalTracker()); // memory plots in Tracy
         }}};
    while (running && (quitAfterFrames <= 0 || static_cast<std::int64_t>(clock.frameCount()) < quitAfterFrames))
    {
        const auto start = std::chrono::steady_clock::now();
        loop.tick();
        workMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    // Printed too, not only logged: the smoke tests read stdout, and Release logs to the file only.
    std::printf("Ran %llu frames\n", static_cast<unsigned long long>(clock.frameCount()));
    if (const Meow2::Game::GameSession* session = run ? run->session() : nullptr)
    {
        std::printf("Scene: %s after %zu changes\n", run->scene().c_str(), run->sceneChanges());
        // What the smoke tests check: the scripts ran without stopping, and a C# game never loaded the compiler.
        std::printf("Scripts: %zu running, %zu stopped\n", session->scriptInstances() - session->stoppedScripts(),
                    session->stoppedScripts());
        for (const std::string& error : session->scriptErrors())
        {
            std::printf("Script error: %s\n", error.c_str());
        }
        std::printf("C# compiler loaded: %s\n", dotnet.compilerLoaded() ? "yes" : "no");
        if (!dotnet.runtimeFolder().empty())
        {
            std::printf("C# runtime: %s\n", dotnet.runtimeFolder().generic_string().c_str());
        }
        if (dotnet.compilerLoaded())
        {
            MEOW2_LOG_WARN(appLog, "The C# compiler was loaded: a packed game should run its compiled scripts");
        }
    }
    MEOW2_LOG_INFO(appLog, "Ran {} frames ({} fixed steps) in {:.2f} s", clock.frameCount(), loop.fixedStepCount(),
                   clock.totalSeconds());

    Meow2::Platform::storeWindowState(config, *window); // reopen where the user left it
    if (const Meow2::Result<void> saved = config.save(); !saved)
    {
        MEOW2_LOG_WARN(appLog, "Settings not saved: {}", saved.error());
    }
    MEOW2_LOG_INFO(appLog, "Meow2Player exiting");
    return 0;
}
