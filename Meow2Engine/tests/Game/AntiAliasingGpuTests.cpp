/// @file
/// @brief GPU tests of smooth edges in whole frames: thin lines while the camera flies (#374), multisampling and FXAA
///        (#376), drawn by a headless GameRenderer as games and the editor draw.

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Game/GameRenderer.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/Upscaling.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/Environment.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Meow2::Game
{
namespace
{
constexpr std::uint32_t c_size = 256;    ///< The picture is c_size × c_size.
using Bytes = std::vector<std::uint8_t>; ///< RGBA8, top row first.

/// @brief A headless GameRenderer with one viewport, in empty space at a fixed exposure.
class AntiAliasingGpuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Result<std::unique_ptr<GameRenderer>> renderer =
            GameRenderer::create({.assets = m_assets, .events = m_events, .jobs = m_jobs, .log = m_log},
                                 {.backend = Rhi::c_testBackend,
                                  .validation = true,
                                  .presentation = false,
                                  .instanceCapacity = 64,
                                  .readBackOffscreen = true});
        ASSERT_TRUE(renderer) << renderer.error().message;
        m_renderer = std::move(*renderer);
        Result<ViewportId> view = m_renderer->addOffscreenViewport(c_size, c_size, "Game");
        ASSERT_TRUE(view) << view.error().message;
        m_view = *view;
        m_environment.sky = Scene::SkyKind::Space;
        m_environment.stars = 0.0F;
        m_environment.milkyWay = 0.0F;
        m_environment.bloom = false;
        m_environment.autoExposure = false;
        m_renderer->setEnvironment(m_environment);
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

    /// @brief One frame, and the picture it made.
    Bytes frame(const ViewportCamera& camera)
    {
        const std::array<std::optional<ViewportCamera>, 1> cameras{camera};
        const Result<void> drawn = m_renderer->renderFrame(cameras);
        EXPECT_TRUE(drawn) << (drawn ? "" : drawn.error().message);
        m_renderer->device().device().waitIdle();
        const auto pixels = m_renderer->offscreenTarget(m_view)->pixels();
        Bytes bytes(pixels.size());
        std::ranges::transform(pixels, bytes.begin(), [](auto value) { return static_cast<std::uint8_t>(value); });
        return bytes;
    }

    /// @brief Adds a flat square facing up, `side` metres wide, around the origin.
    void addGround(const Renderer::MaterialDesc& material, float side, float height)
    {
        const float half = side * 0.5F;
        const std::array<Math::Vec3, 4> positions{
            {{-half, 0.0F, -half}, {-half, 0.0F, half}, {half, 0.0F, half}, {half, 0.0F, -half}}};
        const std::array<Math::Vec3, 4> normals{
            {{0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}}};
        const std::array<Math::Vec2, 4> uvs{{{0.0F, 1.0F}, {0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}}};
        const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
        Result<std::uint32_t> mesh = m_renderer->scene().addMesh(
            Renderer::makeMesh({.positions = positions, .normals = normals, .uvs = uvs, .indices = indices},
                               {.center = {0.0F, 0.0F, 0.0F}, .extents = {half, 0.01F, half}}));
        Result<std::uint32_t> made = m_renderer->scene().addMaterial(material);
        ASSERT_TRUE(mesh && made);
        Math::Mat4 world{};
        world._11 = world._22 = world._33 = world._44 = 1.0F;
        world._42 = height;
        ASSERT_TRUE(m_renderer->scene().addInstance({.world = world, .mesh = *mesh, .material = *made}));
    }

    /// @brief How bright the brightest channel of a pixel is, averaged over the picture's middle columns.
    static std::vector<float> rows(const Bytes& picture)
    {
        // Between two of the grid's lines along the path, so only those across it count.
        constexpr std::uint32_t c_first = c_size / 2 + 3;
        constexpr std::uint32_t c_count = 6;
        std::vector<float> result(c_size);
        for (std::uint32_t y = 0; y < c_size; ++y)
        {
            for (std::uint32_t x = c_first; x < c_first + c_count; ++x)
            {
                const std::uint8_t* at = &picture[(std::size_t{y} * c_size + x) * 4];
                result[y] += static_cast<float>(std::max({at[0], at[1], at[2]})) / static_cast<float>(c_count);
            }
        }
        return result;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    Scene::Environment m_environment;
    std::unique_ptr<GameRenderer> m_renderer;
    ViewportId m_view{};
};
} // namespace

// #374: a see-through grid had no motion vectors, so temporal anti-aliasing mixed each line with what was there a frame
// ago, and those across the path faded away while flying.
TEST_F(AntiAliasingGpuTest, MovingCameraKeepsGridLines)
{
    Renderer::MaterialDesc grid;
    grid.baseColorFactor = {0.0F, 0.0F, 0.0F, 0.0F};
    grid.blend = true;
    grid.doubleSided = true;
    grid.gridColor = {0.0F, 0.6F, 0.9F, 1.0F};
    grid.gridSize = 100.0F;
    grid.gridWidth = 3.0F;
    ASSERT_NO_FATAL_FAILURE(addGround(grid, 4000.0F, 0.0F));
    constexpr float c_speed = 200.0F / 60.0F; // metres a frame
    constexpr int c_frames = 40;
    ViewportCamera camera;
    camera.transform.rotation = Math::fromEuler({Math::toRadians(17.0F), 0.0F, 0.0F});
    const auto at = [&camera](float z)
    {
        camera.transform.position = {20.0F, 40.0F, z};
        return camera;
    };
    constexpr float c_end = -460.0F;
    const std::vector<float> plain = rows(frame(at(c_end)));
    // The rows of the lines across the path in a plain frame, and how much light they have in `picture`.
    const auto contrast = [&plain](const std::vector<float>& picture)
    {
        float sum = 0.0F;
        int lines = 0;
        for (std::size_t y = 4; y + 4 < plain.size(); ++y)
        {
            const float around = std::min(plain[y - 4], plain[y + 4]);
            if (plain[y] > around + 20.0F && plain[y] >= plain[y - 1] && plain[y] > plain[y + 1] &&
                plain[y - 2] < plain[y] * 0.5F)
            {
                // Its light, not its peak: smoothing may spread a line over the rows beside it.
                for (std::size_t row = y - 2; row <= y + 2; ++row)
                {
                    sum += picture[row];
                }
                ++lines;
            }
        }
        return std::pair{sum, lines};
    };
    const auto [wanted, lines] = contrast(plain);
    ASSERT_GE(lines, 3) << "lines across the path in the plain picture";
    for (const Renderer::UpscalingMethod method : {Renderer::UpscalingMethod::Taa, Renderer::UpscalingMethod::Fsr})
    {
        m_renderer->setUpscaling(m_view, {.method = method, .quality = Renderer::UpscalingQuality::Native});
        Bytes last;
        for (int i = 0; i < c_frames; ++i)
        {
            last = frame(at(c_end - c_speed * static_cast<float>(c_frames - 1 - i)));
        }
        const float kept = contrast(rows(last)).first / wanted;
        const std::string name = m_renderer->upscalerRunning(m_view);
        RecordProperty(name, std::to_string(kept));
        EXPECT_GT(kept, 0.4F) << name;
        m_renderer->setUpscaling(m_view, {});
        static_cast<void>(frame(camera)); // it starts over
    }
}
} // namespace Meow2::Game
