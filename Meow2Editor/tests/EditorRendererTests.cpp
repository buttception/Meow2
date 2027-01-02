/// @file
/// @brief Tests for GameRenderer on a real GPU: two offscreen viewports of one scene, the render scale, a hidden
///        viewport, picking and the selection outline (label gpu; `MEOW2_GPU_TESTS=ON`).

#include "Viewports/GameTypes.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Game/GpuLoading.h>
#include <Meow2/Graphics/Renderer/FontLibrary.h>
#include <Meow2/Graphics/Renderer/PerformanceOverlay.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Math/CameraRig.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Platform.h>
#include <Meow2/Platform/Window/Window.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>

#if MEOW2_SHADER_TOOLS
#include "Assets/SkinnedBar.h"
#include "Graphics/Renderer/ComputeTestProgram.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <QByteArray>
#include <string>
#include <thread>
#include <vector>

namespace
{
namespace Math = Meow2::Math;
using Meow2::Editor::ViewportCamera;
using Meow2::Editor::ViewportId;

/// @brief A headless GameRenderer with the test scene, and an editor and a game viewport drawing offscreen.
class EditorRendererTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Meow2::Result<std::unique_ptr<Meow2::Editor::GameRenderer>> renderer = Meow2::Editor::GameRenderer::create(
            {.assets = m_assets, .events = m_events, .jobs = m_jobs, .log = m_log},
            {.validation = true, .presentation = presents(), .instanceCapacity = 64, .readBackOffscreen = true});
        ASSERT_TRUE(renderer) << renderer.error().message;
        m_renderer = std::move(*renderer);
        ASSERT_TRUE(m_world.buildDefaultScene(&m_renderer->scene()));
        Meow2::Result<ViewportId> editor = m_renderer->addOffscreenViewport(c_size, c_size, "Editor");
        Meow2::Result<ViewportId> game = m_renderer->addOffscreenViewport(c_size, c_size, "Game");
        ASSERT_TRUE(editor && game);
        m_editor = *editor;
        m_game = *game;
    }

    /// @brief Whether the device can present to windows; only tests with a window viewport need it.
    [[nodiscard]] virtual bool presents() const
    {
        return false;
    }

    void TearDown() override
    {
        if (m_renderer)
        {
            m_renderer->device().device().waitIdle();
            EXPECT_EQ(m_renderer->device().device().validationErrorCount(), 0U);
        }
        m_renderer.reset();
    }

    /// @brief One frame: the editor viewport from an orbit around the scene (or `editorCamera`), the game one from
    ///        its main camera.
    void runFrame(std::optional<ViewportCamera> editorCamera = std::nullopt)
    {
        m_world.update(&m_renderer->scene(), m_selection);
        m_renderer->setHasSelection(m_world.anySelectedInstance());
        const Math::Sphere bounds = m_world.bounds();
        std::array<std::optional<ViewportCamera>, 2> cameras{};
        cameras.at(m_editor) = editorCamera.value_or(
            ViewportCamera{.transform = Math::orbitTransform(Math::frameScene(bounds.center, bounds.radius)),
                           .lens = Math::sceneLens(bounds.radius)});
        const std::optional<entt::entity> main = Meow2::Scene::findMainCamera(m_world.scene());
        ASSERT_TRUE(main);
        cameras.at(m_game) =
            ViewportCamera{.transform = *Meow2::Scene::cameraTransform(m_world.scene(), *main), .lens = {}};
        ASSERT_TRUE(m_renderer->renderFrame(cameras));
        m_renderer->device().device().waitIdle();
    }

    /// @brief A copy of a viewport's last image (RGBA8).
    std::vector<std::uint8_t> copyPixels(ViewportId viewport)
    {
        const auto pixels = m_renderer->offscreenTarget(viewport)->pixels();
        return {reinterpret_cast<const std::uint8_t*>(pixels.data()),
                reinterpret_cast<const std::uint8_t*>(pixels.data()) + pixels.size()};
    }

    /// @brief How many pixels differ between two images of one size.
    static std::uint32_t changedPixels(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b)
    {
        std::uint32_t changed = 0;
        for (std::size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4)
        {
            changed += (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2]) ? 1U : 0U;
        }
        return changed;
    }

    /// @brief How many pixels of a viewport's image aren't black.
    std::uint32_t litPixels(ViewportId viewport)
    {
        const auto pixels = m_renderer->offscreenTarget(viewport)->pixels();
        std::uint32_t lit = 0;
        for (std::size_t i = 0; i + 3 < pixels.size(); i += 4)
        {
            lit += (static_cast<int>(pixels[i]) + static_cast<int>(pixels[i + 1]) + static_cast<int>(pixels[i + 2])) > 0
                       ? 1U
                       : 0U;
        }
        return lit;
    }

    static constexpr std::uint32_t c_size = 64;
    Meow2::Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Meow2::Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Meow2::Events::EventBus m_events{Meow2::Memory::globalTracker()};
    Meow2::FileSystem::FileSystem m_files{m_log};
    Meow2::UuidGenerator m_ids;
    Meow2::Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Meow2::Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    /// @brief The engine's and the renderer's components.
    Meow2::Scene::ComponentRegistry m_components = []
    {
        Meow2::Scene::ComponentRegistry registry;
        Meow2::Scene::registerSceneComponents(registry);
        Meow2::Renderer::registerRenderComponents(registry);
        return registry;
    }();
    Meow2::Editor::GameWorld m_world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log}};
    std::unique_ptr<Meow2::Editor::GameRenderer> m_renderer;
    ViewportId m_editor = 0;
    ViewportId m_game = 0;
    std::vector<Meow2::EntityId> m_selection; ///< Outlined (in viewports with setOutline()).
};

/// @brief The same, on a device that can present: for window viewports.
class EditorRendererWindowTest : public EditorRendererTest
{
protected:
    [[nodiscard]] bool presents() const override
    {
        return true;
    }
};
} // namespace

TEST_F(EditorRendererTest, TwoViewportsAndRenderScale)
{
    runFrame();
    EXPECT_TRUE(m_renderer->wasDrawn(m_editor));
    EXPECT_TRUE(m_renderer->wasDrawn(m_game));
    EXPECT_GT(litPixels(m_editor), c_size * c_size / 2) << "the scene and the sky fill the editor view";
    EXPECT_GT(litPixels(m_game), c_size * c_size / 2) << "and the game view, through its main camera";
    EXPECT_EQ(m_renderer->sceneSize(m_game), (std::pair{c_size, c_size}));

    // At 50 % the game's scene is drawn at half size, then scaled up to fill the whole viewport.
    m_renderer->setRenderScale(m_game, 0.5F);
    runFrame();
    EXPECT_EQ(m_renderer->sceneSize(m_game), (std::pair{c_size / 2, c_size / 2}));
    EXPECT_GT(litPixels(m_game), c_size * c_size / 2) << "still fills the viewport";
    EXPECT_EQ(m_renderer->sceneSize(m_editor), (std::pair{c_size, c_size})) << "the editor view keeps full size";

    // A hidden viewport isn't drawn at all.
    m_renderer->setVisible(m_editor, false);
    runFrame();
    EXPECT_FALSE(m_renderer->wasDrawn(m_editor));
    EXPECT_TRUE(m_renderer->wasDrawn(m_game));
}

// #323: the game view drawn at half size and rebuilt, by our own filter and by FSR (or ours where FSR can't run).
TEST_F(EditorRendererTest, UpscalesTheGameView)
{
    const auto far = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b)
    {
        std::uint32_t count = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            count += std::abs(int{a[i]} - int{b[i]}) > 40 ? 1U : 0U;
        }
        return count;
    };
    runFrame();
    const std::vector<std::uint8_t> native = copyPixels(m_game);
    const std::vector<std::uint8_t> editor = copyPixels(m_editor);
    EXPECT_EQ(m_renderer->upscalerRunning(m_game), "");
    for (const Meow2::Renderer::UpscalingMethod method :
         {Meow2::Renderer::UpscalingMethod::Taa, Meow2::Renderer::UpscalingMethod::Fsr})
    {
        m_renderer->setUpscaling(
            m_game, {.method = method, .quality = Meow2::Renderer::UpscalingQuality::Performance, .sharpness = 0.2F});
        for (int frame = 0; frame < 24; ++frame)
        {
            runFrame();
        }
        EXPECT_EQ(m_renderer->sceneSize(m_game), (std::pair{c_size / 2, c_size / 2}));
        EXPECT_NE(m_renderer->upscalerRunning(m_game), "");
        EXPECT_GT(litPixels(m_game), c_size * c_size / 2) << "fills the viewport";
        EXPECT_LT(far(native, copyPixels(m_game)), c_size * c_size * 4 / 12) << "the same picture, but for its edges";
        EXPECT_EQ(m_renderer->sceneSize(m_editor), (std::pair{c_size, c_size}));
        EXPECT_EQ(changedPixels(editor, copyPixels(m_editor)), 0U) << "the editor view isn't touched";
    }
    // Off again: exactly the picture from before.
    m_renderer->setUpscaling(m_game, {});
    runFrame();
    EXPECT_EQ(m_renderer->upscalerRunning(m_game), "");
    EXPECT_EQ(changedPixels(native, copyPixels(m_game)), 0U);
}

// #339: the game view gets the scene's grading and camera effects; the editor's own view only the grading.
TEST_F(EditorRendererTest, CameraEffectsBelongToTheGameView)
{
    m_renderer->setCameraEffects(m_editor, false);
    // A fixed exposure and no bloom, which follow the picture by themselves.
    Meow2::Scene::Environment plain;
    plain.autoExposure = false;
    plain.bloom = false;
    m_renderer->setEnvironment(plain);
    runFrame();
    runFrame();
    const std::vector<std::uint8_t> editor = copyPixels(m_editor);
    const std::vector<std::uint8_t> game = copyPixels(m_game);

    Meow2::Scene::Environment environment = plain;
    environment.vignette = 1.0F;
    environment.depthOfField = true;
    environment.focusDistance = 0.5F;
    environment.focusBlur = 5.0F;
    environment.motionBlur = true;
    m_renderer->setEnvironment(environment);
    runFrame();
    runFrame(); // the textures' second frame starts from the first one's states
    EXPECT_EQ(changedPixels(editor, copyPixels(m_editor)), 0U);
    EXPECT_GT(changedPixels(game, copyPixels(m_game)), c_size * c_size / 8);
    EXPECT_LT(copyPixels(m_game)[0], 8) << "a black corner";

    environment = plain;
    environment.saturation = 0.0F;
    m_renderer->setEnvironment(environment);
    runFrame();
    for (const ViewportId viewport : {m_editor, m_game})
    {
        const std::vector<std::uint8_t> grey = copyPixels(viewport);
        for (std::size_t i = 0; i + 3 < grey.size(); i += 4)
        {
            ASSERT_NEAR(grey[i], grey[i + 2], 2) << "black and white in both";
        }
    }

    // Off again: exactly the picture from before.
    m_renderer->setEnvironment(plain);
    runFrame();
    EXPECT_EQ(changedPixels(editor, copyPixels(m_editor)), 0U);
    EXPECT_EQ(changedPixels(game, copyPixels(m_game)), 0U);
}

// #216: a window viewport whose size changed was resized inside the frame, which the RHI forbids (an assert).
TEST_F(EditorRendererWindowTest, WindowViewportResizes)
{
    Meow2::Result<Meow2::Platform::Platform> platform = Meow2::Platform::Platform::create({}, m_log, m_events);
    ASSERT_TRUE(platform) << platform.error().message;
    // Unfocused and on a secondary display when there is one, so it doesn't get in the way of whoever uses the PC.
    Meow2::Platform::WindowDesc desc{.title = "EditorRendererTests", .width = 160, .height = 120, .focusable = false};
    for (const Meow2::Platform::DisplayInfo& display : platform->displays())
    {
        if (!display.primary)
        {
            desc.x = display.usable.x + 32;
            desc.y = display.usable.y + 32;
            break;
        }
    }
    Meow2::Result<Meow2::Platform::Window> window = Meow2::Platform::Window::create(*platform, m_log, desc);
    ASSERT_TRUE(window) << window.error().message;
    const auto pixels = [&]
    {
        return std::pair{static_cast<std::uint32_t>(window->pixelWidth()),
                         static_cast<std::uint32_t>(window->pixelHeight())};
    };
    const auto [width, height] = pixels();
    Meow2::Result<ViewportId> viewport = m_renderer->addWindowViewport(window->nativeHandle(), width, height, "Window");
    ASSERT_TRUE(viewport) << viewport.error().message;

    const auto drawFrame = [&]
    {
        m_world.update(&m_renderer->scene());
        const Math::Sphere bounds = m_world.bounds();
        std::array<std::optional<ViewportCamera>, 3> cameras{};
        cameras.at(*viewport) =
            ViewportCamera{.transform = Math::orbitTransform(Math::frameScene(bounds.center, bounds.radius)),
                           .lens = Math::sceneLens(bounds.radius)};
        const Meow2::Result<void> drawn = m_renderer->renderFrame(cameras);
        ASSERT_TRUE(drawn) << drawn.error().message;
    };
    drawFrame();
    EXPECT_TRUE(m_renderer->wasDrawn(*viewport));

    // The window grows; the editor tells the renderer the viewport's new size, and the next frame resizes its
    // swapchain before recording.
    window->setSize(240, 180);
    platform->pumpEvents();
    const std::pair<std::uint32_t, std::uint32_t> grown = pixels();
    m_renderer->resize(*viewport, grown.first, grown.second);
    drawFrame();
    EXPECT_TRUE(m_renderer->wasDrawn(*viewport));
    EXPECT_EQ(m_renderer->sceneSize(*viewport), grown);

    m_renderer->device().device().waitIdle();
    EXPECT_EQ(m_renderer->device().device().validationErrorCount(), 0U);
    m_renderer.reset(); // its swapchain goes before the window
}

// #383: a scene is filled on another thread while this one is drawn, its textures are copied over several frames, and
// it then looks exactly as if it had been opened on the main thread.
TEST_F(EditorRendererTest, PreparesASceneWhileAnotherIsDrawn)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::format("meow2-editor-prepare-{}", Meow2::c_configName);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder);
    ASSERT_TRUE(m_files.mountDirectory("project", folder, Meow2::FileSystem::MountAccess::ReadWrite).has_value());
    const Meow2::Game::GameWorld::FreshGpu freshGpu = [this]
    {
        return m_renderer->resetScene() ? &m_renderer->scene() : nullptr;
    };

    // A model, and three pictures side by side in front of the camera.
    ASSERT_TRUE(m_files.writeText("project/Bar.gltf", Meow2::Assets::Testing::skinnedBarGltf()).has_value());
    m_world.newScene(freshGpu);
    ASSERT_TRUE(m_world.importModel("project/Bar.gltf", &m_renderer->scene()));
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        Meow2::Assets::Image image{.width = 16, .height = 16, .pixels = {}};
        for (std::uint32_t pixel = 0; pixel < 16U * 16U; ++pixel)
        {
            for (std::uint32_t channel = 0; channel < 4; ++channel)
            {
                image.pixels.push_back(channel == i || channel == 3 ? std::byte{255} : std::byte{0});
            }
        }
        const Meow2::Result<std::vector<std::byte>> png = Meow2::Assets::encodePng(image);
        ASSERT_TRUE(png);
        const std::string path = std::format("project/Picture{}.png", i);
        ASSERT_TRUE(m_files.writeFile(path, *png));
        const Meow2::Result<Meow2::AssetId> texture = m_assets.importSource(path);
        ASSERT_TRUE(texture);
        const entt::entity sprite = m_world.scene().create(std::format("Picture {}", i));
        m_world.hierarchy().add(sprite, {.position = {static_cast<float>(i) - 1.0F, 0.0F, 0.0F}, .rotation = {}});
        Meow2::Renderer::SpriteRenderer look;
        look.texture = *texture;
        m_world.scene().registry().emplace<Meow2::Renderer::SpriteRenderer>(sprite, look);
    }
    ASSERT_TRUE(m_world.saveScene("project/Main.m2scene"));
    ASSERT_TRUE(m_world.openScene("project/Main.m2scene", freshGpu));
    runFrame();
    runFrame();
    const std::vector<std::uint8_t> opened = copyPixels(m_game);
    const std::size_t meshes = m_renderer->scene().meshCount();

    m_world.newScene(freshGpu);
    runFrame();
    runFrame();
    const std::vector<std::uint8_t> empty = copyPixels(m_game);
    EXPECT_GT(changedPixels(opened, empty), 0U);

    const Meow2::Game::GpuLoading gpu = Meow2::Game::gpuLoading([this] { return m_renderer.get(); }, m_log);
    Meow2::Game::GameWorld::LoadedScenePtr next = m_world.beginLoading("project/Main.m2scene");
    Meow2::Game::GameWorld::giveGpu(*next, gpu.make());
    std::atomic<bool> done = false;
    std::atomic<double> progress = 0.0;
    std::thread thread{[&]
                       {
                           Meow2::Jobs::JobSystem jobs{{.threadCount = 2}, m_log};
                           EXPECT_TRUE(Meow2::Game::GameWorld::readFile(*next, jobs));
                           Meow2::Game::GameWorld::prepare(*next, jobs,
                                                           [&](double part)
                                                           {
                                                               progress = part;
                                                               return true;
                                                           });
                           done = true;
                       }};
    while (!done)
    {
        runFrame(); // what's drawn doesn't notice
    }
    thread.join();
    EXPECT_EQ(progress, 1.0);
    runFrame();
    EXPECT_EQ(changedPixels(copyPixels(m_game), empty), 0U);

    Meow2::Renderer::GpuScene* const scene = Meow2::Game::GameWorld::gpuOf(*next);
    ASSERT_NE(scene, nullptr);
    ASSERT_GT(scene->pendingTextureBytes(), 0U);
    m_renderer->copyAhead(scene, 1); // one texture a frame
    int frames = 0;
    for (std::uint64_t left = scene->pendingTextureBytes(); left > 0 && frames < 100; ++frames)
    {
        runFrame();
        EXPECT_LT(scene->pendingTextureBytes(), left);
        left = scene->pendingTextureBytes();
    }
    EXPECT_GE(frames, 3);
    EXPECT_EQ(scene->pendingTextureBytes(), 0U);

    static_cast<void>(m_world.showScene(std::move(next), freshGpu, gpu.show));
    EXPECT_EQ(&m_renderer->scene(), scene) << "the one the thread filled";
    EXPECT_EQ(scene->meshCount(), meshes);
    runFrame();
    EXPECT_EQ(scene->pendingTextureBytes(), 0U) << "nothing left to load in the first frame";
    runFrame();
    EXPECT_EQ(changedPixels(copyPixels(m_game), opened), 0U);

    // One that's dropped half way leaves nothing behind.
    next = m_world.beginLoading("project/Main.m2scene");
    Meow2::Game::GameWorld::giveGpu(*next, gpu.make());
    Meow2::Jobs::JobSystem jobs{{.threadCount = 2}, m_log};
    ASSERT_TRUE(Meow2::Game::GameWorld::readFile(*next, jobs));
    Meow2::Game::GameWorld::prepare(*next, jobs, [](double part) { return part < 0.5; });
    next.reset();
    runFrame();
    std::filesystem::remove_all(folder, ignored);
}

// #222: a scene with a model, saved and opened again, is drawn from a fresh GPU scene through the model's stable mesh
// IDs.
TEST_F(EditorRendererTest, OpensASavedScene)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::format("meow2-editor-scene-{}", Meow2::c_configName);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder);
    ASSERT_TRUE(m_files.mountDirectory("project", folder, Meow2::FileSystem::MountAccess::ReadWrite).has_value());
    const std::array<float, 9> positions{0.0F, 0.0F, 3.0F, 1.0F, 0.0F, 3.0F, 0.0F, 1.0F, 3.0F};
    const std::array<std::uint16_t, 3> indices{0, 1, 2};
    QByteArray buffer(42, '\0');
    std::memcpy(buffer.data(), positions.data(), sizeof(positions));
    std::memcpy(buffer.data() + sizeof(positions), indices.data(), sizeof(indices));
    ASSERT_TRUE(m_files
                    .writeText("project/Triangle.gltf", std::format(R"({{"asset": {{"version": "2.0"}},
  "buffers": [{{"byteLength": 42, "uri": "data:application/octet-stream;base64,{}"}}],
  "bufferViews": [{{"buffer": 0, "byteOffset": 0, "byteLength": 36}}, {{"buffer": 0, "byteOffset": 36, "byteLength": 6}}],
  "accessors": [{{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 3], "max": [1, 1, 3]}},
                {{"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}}],
  "meshes": [{{"primitives": [{{"attributes": {{"POSITION": 0}}, "indices": 1}}]}}],
  "nodes": [{{"name": "Child", "mesh": 0}}], "scenes": [{{"nodes": [0]}}], "scene": 0}})",
                                                                    buffer.toBase64().toStdString()))
                    .has_value());

    // A new scene with the model in it, saved.
    m_world.newScene([this] { return m_renderer->resetScene() ? &m_renderer->scene() : nullptr; });
    ASSERT_TRUE(m_world.importModel("project/Triangle.gltf", &m_renderer->scene()));
    ASSERT_TRUE(m_world.saveScene("project/Main.m2scene"));

    // Opened again: an empty GPU scene, filled with the model the scene's mesh IDs point to.
    ASSERT_TRUE(m_world.openScene("project/Main.m2scene",
                                  [this] { return m_renderer->resetScene() ? &m_renderer->scene() : nullptr; }));
    EXPECT_EQ(m_renderer->scene().meshCount(), 1U) << "only the opened scene's model";
    runFrame();
    EXPECT_EQ(m_renderer->scene().instanceCount(), 1U) << "the triangle is drawn";
    EXPECT_TRUE(m_renderer->wasDrawn(m_editor));
    EXPECT_TRUE(m_renderer->wasDrawn(m_game)) << "both viewports have a view in the new GPU scene";

    // #302: a mesh named after the scene was opened, as the Inspector, an agent or a script does, is loaded and drawn
    // without opening the scene again.
    const Meow2::AssetId mesh = m_world.scene()
                                    .registry()
                                    .get<Meow2::Renderer::MeshRenderer>(
                                        *m_world.scene().registry().view<Meow2::Renderer::MeshRenderer>().begin())
                                    .mesh;
    m_world.newScene([this] { return m_renderer->resetScene() ? &m_renderer->scene() : nullptr; });
    EXPECT_EQ(m_renderer->scene().meshCount(), 0U);
    const entt::entity added = m_world.scene().create("Added");
    m_world.hierarchy().add(added);
    m_world.scene().registry().emplace<Meow2::Renderer::MeshRenderer>(added, Meow2::Renderer::MeshRenderer{mesh});
    runFrame();
    EXPECT_EQ(m_renderer->scene().meshCount(), 1U);
    EXPECT_EQ(m_renderer->scene().instanceCount(), 1U) << "drawn in the same frame";
    // One that no model has is tried once and doesn't stop the rest.
    m_world.scene().registry().emplace<Meow2::Renderer::MeshRenderer>(
        m_world.scene().create("Broken"), Meow2::Renderer::MeshRenderer{m_ids.next<Meow2::IdKind::Asset>()});
    runFrame();
    runFrame();
    EXPECT_EQ(m_renderer->scene().instanceCount(), 1U);
    std::filesystem::remove_all(folder, ignored);
}

namespace
{
/// @brief The name of the entity a picked instance was drawn for, or "" for none.
std::string nameOf(Meow2::Editor::GameWorld& world, std::uint32_t instance)
{
    const entt::entity entity = world.instanceEntity(instance);
    if (entity == entt::null || !world.scene().registry().valid(entity))
    {
        return {};
    }
    const auto* name = world.scene().registry().try_get<Meow2::Scene::NameComponent>(entity);
    return name != nullptr ? name->name : std::string{};
}
} // namespace

// #226: a pick at a pixel lists every surface under it (and a couple of pixels around), what covers the pixel and is
// nearest first; the readback comes a frame or two later.
TEST_F(EditorRendererTest, PicksWhatIsUnderTheCursor)
{
    const auto pick = [this](std::uint32_t x, std::uint32_t y)
    {
        m_renderer->requestPick(m_editor, x, y);
        EXPECT_TRUE(m_renderer->pickPending());
        std::optional<Meow2::Editor::PickResult> result;
        for (int frame = 0; frame < 4 && !result; ++frame)
        {
            runFrame();
            result = m_renderer->takePickResult();
        }
        EXPECT_FALSE(m_renderer->pickPending());
        return result;
    };

    // The editor view frames the scene around the origin, looking a little down: the middle cube is in the centre,
    // with the ground behind it.
    runFrame();
    const std::optional<Meow2::Editor::PickResult> centre = pick(c_size / 2, c_size / 2);
    ASSERT_TRUE(centre) << "the result came back";
    EXPECT_EQ(centre->viewport, m_editor);
    EXPECT_EQ(centre->x, c_size / 2);
    ASSERT_GE(centre->hits.size(), 2U) << "the cube and the ground behind it";
    EXPECT_EQ(nameOf(m_world, centre->hits[0].instance), "Cube") << "nearest first";
    EXPECT_EQ(centre->hits[0].distance, 0U) << "it covers the cursor's pixel";
    const entt::entity cube = m_world.instanceEntity(centre->hits[0].instance);
    EXPECT_NEAR(m_world.scene().registry().get<Meow2::Scene::LocalTransform>(cube).value.position.x, 0.0F, 1e-4F)
        << "the middle one";
    bool ground = false;
    for (std::size_t i = 1; i < centre->hits.size(); ++i)
    {
        const Meow2::Editor::PickHit& before = centre->hits[i - 1];
        const Meow2::Editor::PickHit& hit = centre->hits[i];
        EXPECT_TRUE(before.distance < hit.distance || (before.distance == hit.distance && before.depth >= hit.depth))
            << "what covers the cursor first, then nearest (reversed Z)";
        EXPECT_NE(centre->hits[i].instance, centre->hits[i - 1].instance) << "each instance once";
        ground = ground || nameOf(m_world, centre->hits[i].instance) == "Ground";
    }
    EXPECT_TRUE(ground);

    // The top row is sky: nothing there.
    const std::optional<Meow2::Editor::PickResult> sky = pick(c_size / 2, 1);
    ASSERT_TRUE(sky);
    EXPECT_TRUE(sky->hits.empty());
}

#if MEOW2_SHADER_TOOLS
// #366: clicking a mesh that a compute shader placed picks the entity that runs it.
TEST_F(EditorRendererTest, PicksWhatAComputeShaderDraws)
{
    Meow2::Renderer::ComputeTestProject project{m_files, m_assets, m_jobs, m_log};
    static_cast<void>(project.compile("Lone", R"(
[[buffer]]
name = "cubes"
stride = 32
count = 3
[[step]]
entry = "csPlace"
over = "cubes"
[draw]
buffer = "cubes"
)",
                                      R"(
[numthreads(1, 1, 1)]
void csPlace(uint3 id : SV_DispatchThreadID)
{
    Instance cube;
    cube.position = inputs().origin + float3(id.x * 20.0, 30.0, 0.0);
    cube.scale = 1.0;
    cube.rotation = float4(0, 0, 0, 1);
    cubes.write(id.x, cube);
}
)"));
    const std::optional<Meow2::AssetId> program = m_assets.findBySource("game/Lone.m2compute");
    ASSERT_TRUE(program);
    auto& registry = m_world.scene().registry();
    entt::entity cube = entt::null;
    for (const auto [entity, name] : registry.view<Meow2::Scene::NameComponent>().each())
    {
        cube = name.name == "Cube" ? entity : cube;
    }
    ASSERT_TRUE(registry.valid(cube));
    registry.get<Meow2::Scene::NameComponent>(cube).name = "Flock";
    registry.emplace<Meow2::Effects::ComputeEffect>(cube, Meow2::Effects::ComputeEffect{.program = *program});
    m_world.setPlaying(true);

    // Right in front of the second one, high above the rest of the scene.
    Math::Vec3 at = registry.get<Meow2::Scene::LocalTransform>(cube).value.position;
    at.x += 20.0F;
    at.y += 30.0F;
    ViewportCamera camera{};
    camera.transform.position = {at.x, at.y, at.z - 4.0F};
    std::optional<Meow2::Editor::PickResult> result;
    for (int frame = 0; frame < 8 && !result; ++frame)
    {
        if (frame == 3)
        {
            m_renderer->requestPick(m_editor, c_size / 2, c_size / 2);
        }
        m_world.advanceEffects(0.01F);
        runFrame(camera);
        m_renderer->setCompute(m_world.compute().runs());
        result = m_renderer->takePickResult();
    }
    ASSERT_TRUE(result);
    ASSERT_FALSE(result->hits.empty());
    EXPECT_EQ(nameOf(m_world, result->hits[0].instance), "Flock");
}
#endif

// #226: a selected instance gets an outline in a viewport with the outline on (the editor's), and nowhere else.
TEST_F(EditorRendererTest, OutlinesTheSelection)
{
    m_renderer->setOutline(m_editor, true);
    runFrame();
    runFrame(); // settled: the shadow caches and the sky are made by the first frame
    const auto copy = [this](ViewportId viewport)
    {
        const auto pixels = m_renderer->offscreenTarget(viewport)->pixels();
        return std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pixels.data()),
                                         reinterpret_cast<const std::uint8_t*>(pixels.data()) + pixels.size());
    };
    const std::vector<std::uint8_t> editorBefore = copy(m_editor);
    const std::vector<std::uint8_t> gameBefore = copy(m_game);

    // Select the middle cube.
    for (const auto [entity, local] : m_world.scene().registry().view<Meow2::Scene::LocalTransform>().each())
    {
        const auto* name = m_world.scene().registry().try_get<Meow2::Scene::NameComponent>(entity);
        if (name != nullptr && name->name == "Cube" && local.value.position.x == 0.0F)
        {
            m_selection.push_back(m_world.scene().registry().get<Meow2::Scene::IdComponent>(entity).id);
        }
    }
    ASSERT_EQ(m_selection.size(), 1U);
    runFrame();
    EXPECT_TRUE(m_world.anySelectedInstance());
    const std::vector<std::uint8_t> editorAfter = copy(m_editor);
    const std::vector<std::uint8_t> gameAfter = copy(m_game);

    // Pixels that changed in the editor view are the outline: orange (red above green above blue).
    std::uint32_t changed = 0;
    std::uint32_t orange = 0;
    for (std::size_t i = 0; i + 3 < editorAfter.size(); i += 4)
    {
        if (editorAfter[i] != editorBefore[i] || editorAfter[i + 1] != editorBefore[i + 1] ||
            editorAfter[i + 2] != editorBefore[i + 2])
        {
            ++changed;
            orange += (editorAfter[i] > editorAfter[i + 1] && editorAfter[i + 1] > editorAfter[i + 2]) ? 1U : 0U;
        }
    }
    EXPECT_GT(changed, 8U) << "an edge around the cube";
    EXPECT_LT(changed, c_size * c_size / 4) << "an outline, not the whole view";
    EXPECT_EQ(orange, changed);
    EXPECT_EQ(gameAfter, gameBefore) << "the game view has no outline";

    // Nothing selected: the outline goes.
    m_selection.clear();
    runFrame();
    EXPECT_FALSE(m_world.anySelectedInstance());
    EXPECT_EQ(copy(m_editor), editorBefore);
}

// #228: lines given to a viewport (the gizmo) are drawn over its scene, and only there.
TEST_F(EditorRendererTest, DrawsLines)
{
    runFrame();
    runFrame(); // settled
    const auto copy = [this](ViewportId viewport)
    {
        const auto pixels = m_renderer->offscreenTarget(viewport)->pixels();
        return std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pixels.data()),
                                         reinterpret_cast<const std::uint8_t*>(pixels.data()) + pixels.size());
    };
    const std::vector<std::uint8_t> editorBefore = copy(m_editor);
    const std::vector<std::uint8_t> gameBefore = copy(m_game);

    // A yellow cross through the middle of the scene, as the gizmo draws its handles.
    const Math::Color yellow{.r = 1.0F, .g = 0.85F, .b = 0.1F, .a = 1.0F};
    Meow2::Editor::ViewportOverlay overlay;
    overlay.lines = {{.from = {-3.0F, 0.0F, 0.0F}, .to = {3.0F, 0.0F, 0.0F}, .color = yellow},
                     {.from = {0.0F, -3.0F, 0.0F}, .to = {0.0F, 3.0F, 0.0F}, .color = yellow}};
    // A filled square in the corner, in viewport pixels (the view-axis gizmo's way).
    overlay.screenTriangles = {
        {.corners = {Math::Vec3{2.0F, 2.0F, 0.5F}, Math::Vec3{12.0F, 2.0F, 0.5F}, Math::Vec3{12.0F, 12.0F, 0.5F}},
         .color = yellow},
        {.corners = {Math::Vec3{2.0F, 2.0F, 0.5F}, Math::Vec3{12.0F, 12.0F, 0.5F}, Math::Vec3{2.0F, 12.0F, 0.5F}},
         .color = yellow}};
    m_renderer->setOverlay(m_editor, std::move(overlay));
    runFrame();
    const std::vector<std::uint8_t> editorAfter = copy(m_editor);
    std::uint32_t changed = 0;
    for (std::size_t i = 0; i + 3 < editorAfter.size(); i += 4)
    {
        changed += (editorAfter[i] != editorBefore[i] || editorAfter[i + 2] != editorBefore[i + 2]) ? 1U : 0U;
    }
    EXPECT_GT(changed, c_size / 2) << "two lines across the view";
    const std::size_t corner = (std::size_t{7} * c_size + 7) * 4;
    EXPECT_GT(editorAfter[corner], 150) << "the screen-space square in the corner is filled yellow";
    EXPECT_LT(editorAfter[corner + 2], 100);
    EXPECT_LT(changed, c_size * c_size / 4) << "lines, not a fill";
    EXPECT_EQ(copy(m_game), gameBefore) << "the game view has no gizmo";

    // No lines: gone again.
    m_renderer->setOverlay(m_editor, {});
    runFrame();
    EXPECT_EQ(copy(m_editor), editorBefore);
}

// Owner request (#230): the debug tools are for the editor viewport; the game view keeps showing the game.
TEST_F(EditorRendererTest, DebugViewOnlyInEditorViewport)
{
    m_renderer->setDebugViewport(m_editor);
    runFrame();
    runFrame(); // settled (shadow cache, sky tables)
    const std::vector<std::uint8_t> editorShaded = copyPixels(m_editor);
    const std::vector<std::uint8_t> gameShaded = copyPixels(m_game);

    m_renderer->debugState().view = static_cast<int>(MEOW2_DEBUG_VIEW_BASE_COLOR);
    runFrame();
    EXPECT_GT(changedPixels(editorShaded, copyPixels(m_editor)), c_size * c_size / 8) << "the editor view shows it";
    EXPECT_EQ(changedPixels(gameShaded, copyPixels(m_game)), 0U) << "the game view doesn't";

    // The views with passes of their own: Position (a debug-only pass from depth) and Overdraw (additive, a heat
    // map); each draws something, and the validation layer stays quiet (TearDown()).
    for (const int view : {static_cast<int>(MEOW2_DEBUG_VIEW_POSITION), static_cast<int>(MEOW2_DEBUG_VIEW_OVERDRAW),
                           static_cast<int>(MEOW2_DEBUG_VIEW_TRIANGLES)})
    {
        m_renderer->debugState().view = view;
        runFrame();
        EXPECT_GT(litPixels(m_editor), 0U) << "view " << view;
        EXPECT_EQ(changedPixels(gameShaded, copyPixels(m_game)), 0U) << "view " << view;
    }
    EXPECT_FALSE(m_renderer->debugFailed());

    // Back to shaded: the same image as before.
    m_renderer->debugState().view = -1;
    runFrame();
    EXPECT_EQ(changedPixels(editorShaded, copyPixels(m_editor)), 0U);
}

TEST_F(EditorRendererTest, GridAndWireframeDraw)
{
    m_renderer->setDebugViewport(m_editor);
    runFrame();
    runFrame();
    const std::vector<std::uint8_t> shaded = copyPixels(m_editor);
    const std::uint32_t shadedLit = litPixels(m_editor);

    m_renderer->setGrid(true);
    runFrame();
    EXPECT_GT(changedPixels(shaded, copyPixels(m_editor)), 0U) << "grid lines on the ground";
    m_renderer->setGrid(false);

    m_renderer->debugState().wireframe = Meow2::Renderer::WireframeMode::Only;
    runFrame();
    const std::uint32_t edges = litPixels(m_editor);
    EXPECT_GT(edges, 0U) << "edges";
    EXPECT_LT(edges, shadedLit) << "on black: no sky, no filled surfaces";

    m_renderer->debugState().wireframe = Meow2::Renderer::WireframeMode::Overlay;
    runFrame();
    EXPECT_GT(changedPixels(shaded, copyPixels(m_editor)), 0U) << "edges over the shaded scene";
}

TEST_F(EditorRendererTest, FrozenCullingKeepsFrustum)
{
    m_renderer->setDebugViewport(m_editor);
    m_renderer->debugState().freezeCulling = true;
    m_renderer->debugState().showFrustum = true;
    runFrame(); // frozen with the orbit camera
    runFrame();

    const Math::Sphere bounds = m_world.bounds();
    const Math::Transform orbit = Math::orbitTransform(Math::frameScene(bounds.center, bounds.radius));
    const Math::Vec3 away{orbit.position.x - bounds.center.x, orbit.position.y - bounds.center.y,
                          orbit.position.z - bounds.center.z};
    const Math::Vec3 back{-away.x, -away.y, -away.z};
    // Further back, facing the scene: the frozen frustum is in view from outside.
    const ViewportCamera outside{
        .transform = {.position = {orbit.position.x + away.x, orbit.position.y + away.y, orbit.position.z + away.z},
                      .rotation = Math::lookRotation(back)},
        .lens = Math::sceneLens(bounds.radius)};
    runFrame(outside);
    const std::vector<std::uint8_t> withFrustum = copyPixels(m_editor);
    m_renderer->debugState().showFrustum = false;
    runFrame(outside);
    const std::vector<std::uint8_t> withoutFrustum = copyPixels(m_editor);
    EXPECT_GT(changedPixels(withFrustum, withoutFrustum), 0U) << "the frozen frustum's lines";

    // Unfrozen, the frustum is forgotten: no lines, though showFrustum is on (the orbit's frustum held the whole
    // scene, so culling with it or with this camera draws the same).
    m_renderer->debugState().freezeCulling = false;
    m_renderer->debugState().showFrustum = true;
    runFrame(outside);
    EXPECT_EQ(changedPixels(withoutFrustum, copyPixels(m_editor)), 0U);
}

// Owner request (#232): the editor captures a frame of both viewports and reads a captured texture back as a picture.
TEST_F(EditorRendererTest, CapturesAFrame)
{
    runFrame();
    Meow2::Renderer::FrameCapture& capture = m_renderer->frameCapture();
    capture.request();
    runFrame();
    ASSERT_TRUE(capture.flow());
    const Meow2::Renderer::FrameFlow& flow = *capture.flow();
    EXPECT_GT(flow.passes.size(), 10U) << "both viewports' passes";
    ASSERT_FALSE(capture.snapshots().empty());

    // The last texture snapshot of a colour texture, as a picture: not all black.
    std::optional<std::uint32_t> pick;
    for (std::uint32_t i = 0; i < capture.snapshots().size(); ++i)
    {
        if (!capture.snapshots()[i].depth)
        {
            pick = i;
        }
    }
    ASSERT_TRUE(pick);
    capture.requestImage(*pick, Meow2::Renderer::defaultDisplaySettings(false), 64);
    std::optional<Meow2::Renderer::CapturedImage> image;
    for (std::uint32_t i = 0; i < Meow2::Rhi::c_maxFramesInFlight + 2 && !image; ++i)
    {
        runFrame();
        image = capture.takeImage();
    }
    ASSERT_TRUE(image) << "came back";
    EXPECT_LE(std::max(image->width, image->height), 64U);
    std::uint32_t lit = 0;
    for (std::size_t i = 0; i + 3 < image->pixels.size(); i += 4)
    {
        lit += (static_cast<int>(image->pixels[i]) + static_cast<int>(image->pixels[i + 1]) +
                static_cast<int>(image->pixels[i + 2])) > 0
                   ? 1U
                   : 0U;
    }
    EXPECT_GT(lit, 0U);
}

// A screenshot comes back a frame or two later, at the viewport's size, with what the viewport shows.
// #320 T4: the overlay covers its corner of the picture and nothing else, and knows the frame's passes.
TEST_F(EditorRendererTest, PerformanceOverlayCoversItsCorner)
{
    constexpr std::uint32_t c_width = 640;
    constexpr std::uint32_t c_height = 480;
    std::ifstream file{MEOW2_TEST_FONT, std::ios::binary};
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    Meow2::Renderer::FontLibrary fonts{{.gpu = m_renderer->scene(), .assets = m_assets, .log = m_log}};
    ASSERT_TRUE(fonts.setDefaultFont(std::as_bytes(std::span{chars}), "Barlow"));
    const std::optional<Meow2::GameUi::UiFont> font = fonts.font({});
    ASSERT_TRUE(font);
    const Meow2::Result<ViewportId> viewport = m_renderer->addOffscreenViewport(c_width, c_height, "Large");
    ASSERT_TRUE(viewport) << viewport.error().message;
    const auto drawFrame = [&]
    {
        m_world.update(&m_renderer->scene());
        const Math::Sphere bounds = m_world.bounds();
        std::array<std::optional<ViewportCamera>, 3> cameras{}; // the others aren't drawn
        cameras.at(*viewport) =
            ViewportCamera{.transform = Math::orbitTransform(Math::frameScene(bounds.center, bounds.radius)),
                           .lens = Math::sceneLens(bounds.radius)};
        ASSERT_TRUE(m_renderer->renderFrame(cameras));
        m_renderer->device().device().waitIdle();
    };
    for (std::uint32_t i = 0; i < 4; ++i)
    {
        drawFrame();
    }
    const std::vector<std::uint8_t> without = copyPixels(*viewport);

    Meow2::Renderer::PerformanceOverlay overlay;
    overlay.setMode(Meow2::Renderer::OverlayMode::Full);
    std::vector<Meow2::GameUi::UiQuad> quads;
    for (std::uint32_t i = 0; i < 40; ++i)
    {
        m_renderer->updateOverlay(overlay, *viewport, 16.0F, 5.0F);
        quads.clear();
        overlay.build(*font, c_width, c_height, 1.0F, Meow2::Renderer::OverlayCorner::Right, quads);
        m_renderer->setUi(*viewport, quads);
        drawFrame();
    }
    EXPECT_GT(overlay.figures().gpuMilliseconds, 0.0F);
    EXPECT_FALSE(overlay.figures().passes.empty()) << "the render graph marks its passes";
    const std::vector<std::uint8_t> with = copyPixels(*viewport);
    ASSERT_EQ(with.size(), without.size());
    const Meow2::GameUi::UiBox panel = quads.front().box;
    std::uint32_t inside = 0;
    std::uint32_t outside = 0;
    for (std::uint32_t y = 0; y < c_height; ++y)
    {
        for (std::uint32_t x = 0; x < c_width; ++x)
        {
            const std::size_t i = ((std::size_t{y} * c_width) + x) * 4;
            const bool changed =
                with[i] != without[i] || with[i + 1] != without[i + 1] || with[i + 2] != without[i + 2];
            const bool covered =
                static_cast<float>(x) + 1.0F >= panel.x && static_cast<float>(x) <= panel.x + panel.width &&
                static_cast<float>(y) + 1.0F >= panel.y && static_cast<float>(y) <= panel.y + panel.height;
            (covered ? inside : outside) += changed ? 1U : 0U;
        }
    }
    EXPECT_GT(static_cast<float>(inside), panel.width * panel.height * 0.5F);
    EXPECT_EQ(outside, 0U);
}

TEST_F(EditorRendererTest, TakesAScreenshot)
{
    runFrame();
    EXPECT_FALSE(m_renderer->screenshotPending());
    m_renderer->requestScreenshot(m_game);
    EXPECT_TRUE(m_renderer->screenshotPending());
    std::optional<Meow2::Editor::ViewportImage> image;
    for (std::uint32_t i = 0; i < Meow2::Rhi::c_maxFramesInFlight + 2 && !image; ++i)
    {
        runFrame();
        image = m_renderer->takeScreenshot();
    }
    ASSERT_TRUE(image) << "came back";
    EXPECT_FALSE(m_renderer->screenshotPending());
    EXPECT_EQ(image->viewport, m_game);
    EXPECT_EQ(image->width, c_size);
    EXPECT_EQ(image->height, c_size);
    ASSERT_EQ(image->rgba.size(), std::size_t{c_size} * c_size * 4);
    // The same picture as the offscreen target's own readback of that frame, alpha aside.
    const std::vector<std::uint8_t> drawn = copyPixels(m_game);
    std::uint32_t lit = 0;
    std::uint32_t different = 0;
    for (std::size_t i = 0; i + 3 < image->rgba.size(); i += 4)
    {
        const auto channel = [&](std::size_t c)
        {
            return static_cast<std::uint8_t>(image->rgba[i + c]);
        };
        lit += (channel(0) + channel(1) + channel(2)) > 0 ? 1U : 0U;
        different += (channel(0) != drawn[i] || channel(1) != drawn[i + 1] || channel(2) != drawn[i + 2]) ? 1U : 0U;
        EXPECT_EQ(channel(3), 255) << "opaque";
    }
    EXPECT_GT(lit, 0U);
    EXPECT_EQ(different, 0U) << "nothing moved between the frames, so the last frame looks the same";
    EXPECT_FALSE(m_renderer->takeScreenshot()) << "handed out once";
}

// #260 T3 and T4: sprites are picked in the order they're drawn (the one drawn later is on top), see-through pixels
// aren't picked, and each viewport draws its sprites with its own camera even when both draw in one frame.
TEST_F(EditorRendererTest, PicksSpritesAndDrawsThemPerViewport)
{
    // A 2 × 1 texture: its left pixel opaque white, its right one see-through.
    Meow2::Assets::Image image{.width = 2, .height = 1, .pixels = {}};
    for (const int value : {255, 255, 255, 255, 255, 255, 255, 0})
    {
        image.pixels.push_back(static_cast<std::byte>(value));
    }
    const Meow2::Result<std::uint32_t> texture = m_renderer->scene().addTexture(image, true, "Sprite test");
    ASSERT_TRUE(texture) << texture.error().message;
    runFrame(); // uploads it
    const std::uint32_t heapIndex = m_renderer->scene().textureHeapIndex(*texture);

    // Far from the default scene's meshes: x 100, y 50, seen from the front by an orthographic camera 4 m high.
    const entt::entity back = m_world.scene().create("Back");
    const entt::entity front = m_world.scene().create("Front");
    const entt::entity glass = m_world.scene().create("Glass");
    const auto quad = [heapIndex](entt::entity entity, float x, float y, float z, float size, bool opaque,
                                  std::int32_t order, Math::Color color)
    {
        return Meow2::Renderer::SpriteQuad{.origin = {x, y, z},
                                           .axisX = {size, 0.0F, 0.0F},
                                           .axisY = {0.0F, size, 0.0F},
                                           .uv0 = {opaque ? 0.0F : 0.5F, 1.0F},
                                           .uv1 = {opaque ? 0.5F : 1.0F, 0.0F},
                                           .color = color,
                                           .texture = heapIndex,
                                           .filter = Meow2::Renderer::SpriteFilter::Nearest,
                                           .order = order,
                                           .entity = static_cast<std::uint32_t>(entity)};
    };
    const std::vector<Meow2::Renderer::SpriteQuad> sprites{
        quad(back, 99.0F, 49.0F, 1.0F, 2.0F, true, 0, {1.0F, 1.0F, 1.0F, 1.0F}),
        quad(front, 99.5F, 49.5F, 0.0F, 1.0F, true, 1, {1.0F, 0.0F, 0.0F, 1.0F}),
        quad(glass, 98.0F, 48.0F, -1.0F, 4.0F, false, 2, {1.0F, 1.0F, 1.0F, 1.0F})};
    Math::CameraLens lens{};
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = 4.0F;
    lens.nearZ = 0.1F;
    lens.farZ = 1000.0F;
    const ViewportCamera camera{.transform = {.position = {100.0F, 50.0F, -10.0F}}, .lens = lens};

    // Both viewports draw this frame, the game one with another camera: the editor's sprites are still its own.
    m_renderer->setSprites(Meow2::Renderer::SpriteList{.sprites = sprites, .tilemaps = {}});
    runFrame(camera);
    const std::vector<std::uint8_t> pixels = copyPixels(m_editor);
    const std::size_t centre = (std::size_t{c_size / 2} * c_size + c_size / 2) * 4;
    EXPECT_GT(pixels[centre], 150) << "the front sprite's red";
    EXPECT_LT(pixels[centre + 1], 60);

    // The debug views show sprites too, or leave them out when they say nothing about them.
    m_renderer->setDebugViewport(m_editor);
    const auto middle = [&](int view)
    {
        m_renderer->debugState().view = view;
        m_renderer->setSprites(Meow2::Renderer::SpriteList{.sprites = sprites, .tilemaps = {}});
        runFrame(camera);
        const std::vector<std::uint8_t> shown = copyPixels(m_editor);
        return std::array<int, 3>{shown[centre], shown[centre + 1], shown[centre + 2]};
    };
    EXPECT_NE(middle(static_cast<int>(MEOW2_DEBUG_VIEW_UV)), (std::array<int, 3>{0, 0, 0}));
    const std::array<int, 3> overdraw = middle(static_cast<int>(MEOW2_DEBUG_VIEW_OVERDRAW));
    EXPECT_GT(overdraw[1], overdraw[2]) << "three layers: between green and yellow";
    EXPECT_EQ(middle(static_cast<int>(MEOW2_DEBUG_VIEW_ROUGHNESS)), (std::array<int, 3>{0, 0, 0}));
    m_renderer->debugState().wireframe = Meow2::Renderer::WireframeMode::Only;
    middle(-1);
    EXPECT_GT(litPixels(m_editor), 0U) << "the sprites' edges";
    EXPECT_LT(litPixels(m_editor), c_size * c_size / 8);
    m_renderer->debugState().wireframe = Meow2::Renderer::WireframeMode::Off;
    middle(-1);
    EXPECT_FALSE(m_renderer->debugFailed());

    m_renderer->requestPick(m_editor, c_size / 2, c_size / 2);
    std::optional<Meow2::Editor::PickResult> picked;
    for (int frame = 0; frame < 4 && !picked; ++frame)
    {
        m_renderer->setSprites(
            Meow2::Renderer::SpriteList{.sprites = sprites, .tilemaps = {}}); // GameWorld::update() would, each frame
        runFrame(camera);
        picked = m_renderer->takePickResult();
    }
    ASSERT_TRUE(picked);
    std::vector<entt::entity> hits;
    for (const Meow2::Editor::PickHit& hit : picked->hits)
    {
        ASSERT_NE(hit.sprite, 0U) << "only sprites out here";
        if (hit.distance == 0)
        {
            hits.push_back(static_cast<entt::entity>(hit.instance));
        }
    }
    EXPECT_EQ(hits, (std::vector<entt::entity>{front, back}))
        << "the one drawn later first; the see-through one isn't picked although nearest and drawn last";
}

// #266 T1: a selected sprite gets the orange outline around its whole quad (its see-through half included), an
// unselected one none, the game view none; deselected, it goes.
TEST_F(EditorRendererTest, OutlinesSelectedSprites)
{
    // A 2 × 1 texture: its left pixel opaque white, its right one see-through.
    Meow2::Assets::Image image{.width = 2, .height = 1, .pixels = {}};
    for (const int value : {255, 255, 255, 255, 255, 255, 255, 0})
    {
        image.pixels.push_back(static_cast<std::byte>(value));
    }
    const Meow2::Result<std::uint32_t> texture = m_renderer->scene().addTexture(image, true, "Outline test");
    ASSERT_TRUE(texture) << texture.error().message;
    runFrame();
    const std::uint32_t heapIndex = m_renderer->scene().textureHeapIndex(*texture);

    // Seen from the front, 4 m high, centred on (100, 50): 16 pixels a metre, x = 98 at the left edge.
    const auto quad = [heapIndex](std::uint32_t entity, float x, float y, float size)
    {
        return Meow2::Renderer::SpriteQuad{.origin = {x, y, 0.0F},
                                           .axisX = {size, 0.0F, 0.0F},
                                           .axisY = {0.0F, size, 0.0F},
                                           .uv0 = {0.0F, 1.0F},
                                           .uv1 = {1.0F, 0.0F},
                                           .color = {0.2F, 0.4F, 1.0F, 1.0F}, // blue, unlike the orange outline
                                           .texture = heapIndex,
                                           .filter = Meow2::Renderer::SpriteFilter::Nearest,
                                           .entity = entity};
    };
    // The selected one covers pixels 16..32 across (x 99..100): its left half drawn, its right half (from pixel 24)
    // see-through. The other one is at pixels 51..60.
    const std::vector<Meow2::Renderer::SpriteQuad> sprites{quad(7, 99.0F, 49.0F, 1.0F), quad(8, 101.2F, 49.2F, 1.2F)};
    Math::CameraLens lens{};
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = 4.0F;
    lens.nearZ = 0.1F;
    lens.farZ = 1000.0F;
    const ViewportCamera camera{.transform = {.position = {100.0F, 50.0F, -10.0F}}, .lens = lens};
    m_renderer->setOutline(m_editor, true);
    m_renderer->setSprites(Meow2::Renderer::SpriteList{.sprites = sprites, .tilemaps = {}});
    runFrame(camera);
    runFrame(camera);
    const std::vector<std::uint8_t> before = copyPixels(m_editor);
    const std::vector<std::uint8_t> gameBefore = copyPixels(m_game);

    m_renderer->setSelectedSprites(std::vector<std::uint32_t>{7});
    runFrame(camera);
    const std::vector<std::uint8_t> after = copyPixels(m_editor);
    std::uint32_t changed = 0;
    std::uint32_t orange = 0;
    std::uint32_t rightOfTheQuad = 0;
    std::uint32_t farther = 0;
    for (std::uint32_t y = 0; y < c_size; ++y)
    {
        for (std::uint32_t x = 0; x < c_size; ++x)
        {
            const std::size_t i = (std::size_t{y} * c_size + x) * 4;
            if (after[i] == before[i] && after[i + 1] == before[i + 1] && after[i + 2] == before[i + 2])
            {
                continue;
            }
            ++changed;
            orange += (after[i] > after[i + 1] && after[i + 1] > after[i + 2]) ? 1U : 0U;
            // The quad ends at pixel 32 and the edge is 4 pixels wide; the drawn half ends at 24.
            rightOfTheQuad += x >= 32 && x < 38 ? 1U : 0U;
            farther += x >= 38 ? 1U : 0U;
        }
    }
    EXPECT_GT(changed, 8U) << "an edge around the sprite";
    EXPECT_EQ(orange, changed) << "only the outline changed";
    EXPECT_GT(rightOfTheQuad, 0U) << "around the whole quad: past its see-through half too";
    EXPECT_EQ(farther, 0U) << "no further than the quad's edge, and nothing around the other sprite";
    EXPECT_EQ(copyPixels(m_game), gameBefore) << "the game view has no outline";

    m_renderer->setSelectedSprites({});
    runFrame(camera);
    EXPECT_EQ(copyPixels(m_editor), before) << "deselected: gone";
}

// #268 T2: in a 2D scene the grid lies on the XY plane and works from an orthographic front view: lines appear where
// none did, with the Y axis (x = 0) green down the middle; a 3D scene's ground grid seen edge-on from the same view
// draws nothing there.
// #300: automatic exposure brightens a dim scene and darkens a bright one, each viewport by itself; what has no light
// (a sprite, the 2D background) isn't changed; off, the picture is as before.
TEST_F(EditorRendererTest, AutomaticExposureAdapts)
{
    const auto brightness = [this](ViewportId viewport)
    {
        const std::vector<std::uint8_t> pixels = copyPixels(viewport);
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
        {
            sum += std::uint64_t{pixels[i]} + pixels[i + 1] + pixels[i + 2];
        }
        return sum;
    };
    const auto frames = [this](const Meow2::Scene::Environment& environment, int count)
    {
        m_renderer->setEnvironment(environment);
        for (int i = 0; i < count; ++i)
        {
            runFrame();
        }
    };
    constexpr int c_enough = 6; // the histogram comes back after the frames in flight; the first is taken at once
    Meow2::Scene::Environment dim{};
    dim.sunIntensity = 0.2F;
    Meow2::Scene::Environment bright{};
    bright.sunIntensity = 30.0F;
    frames(dim, c_enough);
    const std::vector<std::uint8_t> dimPicture = copyPixels(m_editor);
    const std::uint64_t dimFixed = brightness(m_editor);
    frames(bright, c_enough);
    const std::uint64_t brightFixed = brightness(m_editor);

    dim.autoExposure = true;
    bright.autoExposure = true;
    frames(dim, c_enough);
    const std::uint64_t dimAdapted = brightness(m_editor);
    EXPECT_GT(dimAdapted, dimFixed) << "a dim scene gets brighter";
    EXPECT_GT(brightness(m_game), 0U);

    dim.autoExposure = false;
    frames(dim, 2);
    EXPECT_EQ(changedPixels(copyPixels(m_editor), dimPicture), 0U) << "off again: as it was";
    frames(bright, c_enough);
    const std::uint64_t brightAdapted = brightness(m_editor);
    EXPECT_LT(brightAdapted, brightFixed) << "a bright scene gets darker";
    const auto apart = [](std::uint64_t a, std::uint64_t b)
    {
        return a > b ? a - b : b - a;
    };
    EXPECT_LT(apart(brightAdapted, dimAdapted), apart(brightFixed, dimFixed) / 2) << "the two end up looking alike";

    // Limits that meet hold it: exactly the fixed exposure of that value.
    Meow2::Scene::Environment held = bright;
    held.autoExposureMin = 0.5F;
    held.autoExposureMax = 0.5F;
    frames(held, c_enough);
    const std::vector<std::uint8_t> heldPicture = copyPixels(m_editor);
    held.autoExposure = false;
    held.exposure = 0.5F;
    frames(held, 2);
    EXPECT_EQ(changedPixels(copyPixels(m_editor), heldPicture), 0U);

    // A 2D scene's background is shown as chosen.
    Meow2::Scene::Environment twoD{};
    twoD.mode = Meow2::Scene::SceneMode::TwoD;
    frames(twoD, 2);
    const std::vector<std::uint8_t> background = copyPixels(m_editor);
    twoD.autoExposure = true;
    frames(twoD, c_enough);
    EXPECT_EQ(changedPixels(copyPixels(m_editor), background), 0U);
}

// #302 (owner report: gizmos and outlines turned dark orange): the exposure multiplies light only. Gizmos, sprites and
// a 2D scene's background keep their colours whatever it is.
TEST_F(EditorRendererTest, OverlaysIgnoreTheExposure)
{
    constexpr Math::Color c_orange{.r = 0.7F, .g = 0.3F, .b = 0.05F, .a = 1.0F};
    const auto square = [&c_orange](float left, float right)
    {
        return std::vector<Meow2::Renderer::DebugTriangle>{
            {.corners = {Math::Vec3{left, 2.0F, 0.5F}, Math::Vec3{right, 2.0F, 0.5F}, Math::Vec3{right, 12.0F, 0.5F}},
             .color = c_orange},
            {.corners = {Math::Vec3{left, 2.0F, 0.5F}, Math::Vec3{right, 12.0F, 0.5F}, Math::Vec3{left, 12.0F, 0.5F}},
             .color = c_orange}};
    };
    Math::CameraLens lens{};
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = 4.0F;
    lens.nearZ = 0.1F;
    lens.farZ = 1000.0F;
    const ViewportCamera camera{.transform = {.position = {100.0F, 50.0F, -10.0F}}, .lens = lens};
    // A white texture, tinted green by the sprite.
    const Meow2::Assets::Image white{.width = 1, .height = 1, .pixels = std::vector<std::byte>(4, std::byte{255})};
    const Meow2::Result<std::uint32_t> texture = m_renderer->scene().addTexture(white, true, "White");
    ASSERT_TRUE(texture) << texture.error().message;
    runFrame(); // uploads it
    const std::vector<Meow2::Renderer::SpriteQuad> sprites{
        Meow2::Renderer::SpriteQuad{.origin = {99.5F, 49.5F, 0.0F},
                                    .axisX = {1.0F, 0.0F, 0.0F},
                                    .axisY = {0.0F, 1.0F, 0.0F},
                                    .uv0 = {0.0F, 1.0F},
                                    .uv1 = {1.0F, 0.0F},
                                    .color = {0.1F, 0.6F, 0.2F, 1.0F},
                                    .texture = m_renderer->scene().textureHeapIndex(*texture),
                                    .filter = Meow2::Renderer::SpriteFilter::Nearest}};
    const auto draw = [&](float exposure)
    {
        Meow2::Scene::Environment environment{};
        environment.mode = Meow2::Scene::SceneMode::TwoD;
        environment.exposure = exposure;
        m_renderer->setEnvironment(environment);
        m_renderer->setSprites(Meow2::Renderer::SpriteList{.sprites = sprites, .tilemaps = {}});
        Meow2::Editor::ViewportOverlay overlay;
        overlay.screenTriangles = square(2.0F, 12.0F);
        m_renderer->setOverlay(m_editor, std::move(overlay));
        runFrame(camera);
        runFrame(camera);
        return copyPixels(m_editor);
    };
    const std::vector<std::uint8_t> normal = draw(1.0F);
    const std::size_t corner = (std::size_t{7} * c_size + 7) * 4;
    EXPECT_GT(normal[corner], normal[corner + 1] + 40) << "orange";
    const std::size_t centre = (std::size_t{c_size / 2} * c_size + c_size / 2) * 4;
    EXPECT_GT(normal[centre + 1], normal[centre] + 40) << "the green sprite";
    EXPECT_EQ(changedPixels(draw(5.0F), normal), 0U) << "a night scene's exposure";
    EXPECT_EQ(changedPixels(draw(0.25F), normal), 0U) << "a bright scene's";
}

TEST_F(EditorRendererTest, FrontGridIn2DScenes)
{
    // Looking along +Z at (0, 30), 10 m high: the Y axis runs down the middle, the default scene's meshes (around the
    // origin) are out of view.
    Math::CameraLens lens{};
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = 10.0F;
    lens.nearZ = 0.1F;
    lens.farZ = 1000.0F;
    const ViewportCamera camera{.transform = {.position = {0.0F, 30.0F, -10.0F}}, .lens = lens};
    m_renderer->setDebugViewport(m_editor);
    Meow2::Scene::Environment twoD{};
    twoD.mode = Meow2::Scene::SceneMode::TwoD;
    m_renderer->setEnvironment(twoD);
    runFrame(camera);
    runFrame(camera);
    const std::vector<std::uint8_t> plain = copyPixels(m_editor);

    m_renderer->setGrid(true);
    runFrame(camera);
    const std::vector<std::uint8_t> grid = copyPixels(m_editor);
    EXPECT_GT(changedPixels(plain, grid), c_size) << "grid lines across the view";
    std::uint32_t green = 0;
    for (std::uint32_t y = 0; y < c_size; ++y)
    {
        for (const std::uint32_t x : {c_size / 2 - 1, c_size / 2})
        {
            const std::size_t i = (std::size_t{y} * c_size + x) * 4;
            green += (grid[i + 1] > grid[i] && grid[i + 1] > grid[i + 2] && grid[i + 1] != plain[i + 1]) ? 1U : 0U;
        }
    }
    EXPECT_GT(green, c_size / 2) << "the Y axis down the middle, green";

    // A 3D scene: the ground grid (y = 0) is edge-on from the front, and nowhere near y = 30.
    m_renderer->setEnvironment(Meow2::Scene::Environment{});
    runFrame(camera);
    const std::vector<std::uint8_t> ground = copyPixels(m_editor);
    m_renderer->setGrid(false);
    runFrame(camera);
    EXPECT_EQ(changedPixels(copyPixels(m_editor), ground), 0U) << "the ground grid draws nothing in this view";
    m_renderer->setEnvironment(twoD);
}
