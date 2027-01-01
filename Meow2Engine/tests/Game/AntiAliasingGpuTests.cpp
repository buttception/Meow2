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
#include <Meow2/Graphics/Renderer/AntiAliasing.h>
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
        Result<std::unique_ptr<GameRenderer>> renderer = GameRenderer::create(
            {.assets = m_assets, .events = m_events, .jobs = m_jobs, .log = m_log}, {.backend = Rhi::c_testBackend,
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
        addRectangle(material, side, side, height);
    }

    /// @brief Adds a flat bar along x, just above the ground at the origin.
    void addBar(const Renderer::MaterialDesc& material, float length, float width)
    {
        addRectangle(material, length, width, 0.1F);
    }

    /// @brief Adds a flat rectangle facing up, around the origin.
    void addRectangle(const Renderer::MaterialDesc& material, float length, float width, float height)
    {
        const float half = length * 0.5F;
        const float side = width * 0.5F;
        const std::array<Math::Vec3, 4> positions{
            {{-half, 0.0F, -side}, {-half, 0.0F, side}, {half, 0.0F, side}, {half, 0.0F, -side}}};
        const std::array<Math::Vec3, 4> normals{
            {{0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}}};
        const std::array<Math::Vec2, 4> uvs{{{0.0F, 1.0F}, {0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}}};
        const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
        Result<std::uint32_t> mesh = m_renderer->scene().addMesh(
            Renderer::makeMesh({.positions = positions, .normals = normals, .uvs = uvs, .indices = indices},
                               {.center = {0.0F, 0.0F, 0.0F}, .extents = {half, 0.01F, side}}));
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

namespace
{
/// @brief The brightest channel of a pixel.
float level(const Bytes& picture, std::uint32_t x, std::uint32_t y)
{
    const std::uint8_t* at = &picture[(std::size_t{y} * c_size + x) * 4];
    return static_cast<float>(std::max({at[0], at[1], at[2]}));
}

/// @brief A glowing bar's material: as bright in every light.
Renderer::MaterialDesc glowing(float brightness)
{
    Renderer::MaterialDesc material;
    material.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F};
    material.emissiveFactor = {brightness, brightness, brightness};
    material.doubleSided = true;
    return material;
}

/// @brief A camera looking straight down at the ground from `height` metres, turned by `degrees`.
ViewportCamera above(float height, float degrees)
{
    ViewportCamera camera;
    camera.transform.position = {0.0F, height, 0.0F};
    camera.transform.rotation = Math::fromEuler({Math::toRadians(90.0F), Math::toRadians(degrees), 0.0F});
    return camera;
}
} // namespace

// A bar thinner than a pixel falls between the pixels' centres for most of its length, so without more samples it's a
// row of dashes.
TEST_F(AntiAliasingGpuTest, MsaaKeepsThinLinesWhole)
{
    // About 0.6 pixels wide: the picture is some 11.5 m across at 10 m.
    ASSERT_NO_FATAL_FAILURE(addBar(glowing(1.0F), 8.0F, 0.027F));
    const ViewportCamera camera = above(10.0F, 5.0F);
    // How many columns (or rows) of the picture's middle the line is missing from.
    const auto gaps = [](const Bytes& picture)
    {
        int acrossColumns = 0;
        int acrossRows = 0;
        for (std::uint32_t i = c_size / 4; i < c_size * 3 / 4; ++i)
        {
            float column = 0.0F;
            float row = 0.0F;
            for (std::uint32_t j = c_size / 4; j < c_size * 3 / 4; ++j)
            {
                column = std::max(column, level(picture, i, j));
                row = std::max(row, level(picture, j, i));
            }
            acrossColumns += column < 20.0F ? 1 : 0;
            acrossRows += row < 20.0F ? 1 : 0;
        }
        return std::min(acrossColumns, acrossRows); // the line runs along one of them
    };
    const int plain = gaps(frame(camera));
    ASSERT_GE(plain, 20) << "the plain line should be dashed";
    const std::uint32_t most = m_renderer->device().device().adapter().maxSamples;
    for (const Renderer::AntiAliasing setting :
         {Renderer::AntiAliasing::Msaa2, Renderer::AntiAliasing::Msaa4, Renderer::AntiAliasing::Msaa8})
    {
        const std::uint32_t samples = Renderer::antiAliasingSamples(setting);
        if (samples > most)
        {
            continue;
        }
        m_renderer->setAntiAliasing(m_view, setting);
        const int left = gaps(frame(camera));
        RecordProperty(std::string{Renderer::antiAliasingName(setting)}, left);
        EXPECT_EQ(m_renderer->scene().drawnSamples(), samples);
        EXPECT_LT(left, plain) << samples;
        if (samples >= 4)
        {
            EXPECT_EQ(left, 0) << samples;
        }
    }
    m_renderer->setAntiAliasing(m_view, Renderer::AntiAliasing::Off);
    EXPECT_EQ(gaps(frame(camera)), plain);
    EXPECT_EQ(m_renderer->scene().drawnSamples(), 1U);
}

// Away from edges nothing changes, with everything a scene can have drawn into the samples.
TEST_F(AntiAliasingGpuTest, MsaaMatchesPlainInsideWithFogNebulaAndGlass)
{
    m_environment.stars = 1.0F;
    m_environment.milkyWay = 1.0F;
    m_environment.fog = true;
    m_renderer->setEnvironment(m_environment);
    Renderer::MaterialDesc lit;
    lit.baseColorFactor = {0.8F, 0.4F, 0.2F, 1.0F};
    ASSERT_NO_FATAL_FAILURE(addGround(lit, 6.0F, 0.0F));
    ASSERT_NO_FATAL_FAILURE(addBar(glowing(0.6F), 4.0F, 0.8F));
    Renderer::MaterialDesc glass;
    glass.baseColorFactor = {0.6F, 0.9F, 1.0F, 1.0F};
    glass.transmission = 1.0F;
    ASSERT_NO_FATAL_FAILURE(addGround(glass, 1.5F, 1.5F));
    Renderer::MaterialDesc seeThrough;
    seeThrough.baseColorFactor = {0.1F, 0.9F, 0.1F, 0.5F};
    seeThrough.blend = true;
    ASSERT_NO_FATAL_FAILURE(addGround(seeThrough, 3.0F, 1.0F));
    const ViewportCamera camera = above(10.0F, 20.0F);
    const auto settle = [&]
    {
        Bytes last;
        for (int i = 0; i < 4; ++i)
        {
            last = frame(camera);
        }
        return last;
    };
    m_renderer->scene().setDeferred(false);
    const Bytes plain = settle();
    m_renderer->setAntiAliasing(m_view, Renderer::AntiAliasing::Msaa4);
    const Bytes smooth = settle();
    ASSERT_EQ(m_renderer->scene().drawnSamples(), 4U);
    EXPECT_TRUE(m_renderer->scene().samplesError().empty()) << m_renderer->scene().samplesError();
    int inside = 0;
    int different = 0;
    for (std::uint32_t y = 2; y + 2 < c_size; ++y)
    {
        for (std::uint32_t x = 2; x + 2 < c_size; ++x)
        {
            float least = 255.0F;
            float most = 0.0F;
            for (std::uint32_t i = 0; i < 25; ++i)
            {
                const float value = level(plain, x + i % 5 - 2, y + i / 5 - 2);
                least = std::min(least, value);
                most = std::max(most, value);
            }
            if (most - least <= 4.0F)
            {
                ++inside;
                different += std::abs(level(smooth, x, y) - level(plain, x, y)) > 6.0F ? 1 : 0;
            }
        }
    }
    EXPECT_GT(inside, static_cast<int>(c_size * c_size / 2));
    EXPECT_LT(different, inside / 200);
    EXPECT_NE(smooth, plain);
}

// FXAA puts steps between a slanted edge's two sides and leaves the rest alone.
TEST_F(AntiAliasingGpuTest, FxaaSmoothsEdgesOnly)
{
    ASSERT_NO_FATAL_FAILURE(addBar(glowing(1.0F), 30.0F, 3.0F));
    const ViewportCamera camera = above(10.0F, 7.0F);
    const Bytes plain = frame(camera);
    m_renderer->setAntiAliasing(m_view, Renderer::AntiAliasing::Fxaa);
    const Bytes smooth = frame(camera);
    const float bright = level(plain, c_size / 2, c_size / 2);
    ASSERT_GT(bright, 100.0F);
    int between = 0;
    int plainBetween = 0;
    int awayChanged = 0;
    for (std::uint32_t y = 2; y + 2 < c_size; ++y)
    {
        for (std::uint32_t x = 2; x + 2 < c_size; ++x)
        {
            const auto isBetween = [bright](float value)
            {
                return value > bright * 0.2F && value < bright * 0.9F;
            };
            between += isBetween(level(smooth, x, y)) ? 1 : 0;
            plainBetween += isBetween(level(plain, x, y)) ? 1 : 0;
            bool edge = false;
            for (std::uint32_t i = 0; i < 25; ++i)
            {
                edge = edge || std::abs(level(plain, x + i % 5 - 2, y + i / 5 - 2) - level(plain, x, y)) > 4.0F;
            }
            awayChanged += !edge && std::abs(level(smooth, x, y) - level(plain, x, y)) > 2.0F ? 1 : 0;
        }
    }
    EXPECT_EQ(plainBetween, 0);
    EXPECT_GT(between, static_cast<int>(c_size)); // two edges, each the picture's length
    EXPECT_EQ(awayChanged, 0);
}

TEST_F(AntiAliasingGpuTest, UpscalingWinsOverMsaa)
{
    ASSERT_NO_FATAL_FAILURE(addGround(glowing(1.0F), 4.0F, 0.0F));
    m_renderer->setAntiAliasing(m_view, Renderer::AntiAliasing::Msaa4);
    m_renderer->setUpscaling(m_view,
                             {.method = Renderer::UpscalingMethod::Taa, .quality = Renderer::UpscalingQuality::Native});
    static_cast<void>(frame(above(10.0F, 0.0F)));
    EXPECT_EQ(m_renderer->scene().drawnSamples(), 1U);
    EXPECT_EQ(m_renderer->upscalerRunning(m_view), "TAA");
}
} // namespace Meow2::Game
