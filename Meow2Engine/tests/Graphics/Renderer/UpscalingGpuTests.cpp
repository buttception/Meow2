/// @file
/// @brief Tests for temporal anti-aliasing and upscaling on a real GPU (#323): a pattern too fine for the scene's size
///        is rebuilt from several shifted frames, still and moving, by the engine's own filter and by AMD's FSR.

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Graphics/Renderer/Upscaling.h>
#include <Meow2/Math/Packing.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_output = 256;          ///< The rebuilt picture is c_output × c_output.
constexpr std::uint32_t c_render = c_output / 2; ///< The scene's side: UpscalingQuality::Performance.
using Bytes = std::vector<std::uint8_t>;         ///< The red of every output pixel.

/// @brief Slanted stripes four output pixels wide with hard edges: two scene pixels, so one frame shows them jagged.
/// @param x Output pixels from the left.
/// @param y Output pixels from the top.
/// @return Dark or bright.
float stripes(float x, float y)
{
    const float along = (x + 0.37F * y) / 8.0F;
    return along - std::floor(along) < 0.5F ? 0.1F : 0.6F;
}

/// @brief How far two pictures are apart: the mean difference of their pixels, 0 to 255, without the border.
double difference(const Bytes& a, const Bytes& b)
{
    constexpr std::uint32_t c_border = 24;
    double sum = 0.0;
    for (std::uint32_t y = c_border; y < c_output - c_border; ++y)
    {
        for (std::uint32_t x = c_border; x < c_output - c_border; ++x)
        {
            const std::size_t at = std::size_t{y} * c_output + x;
            sum += std::abs(int{a[at]} - int{b[at]});
        }
    }
    constexpr double c_side = c_output - 2 * c_border;
    return sum / (c_side * c_side);
}

/// @brief A headless device, an upscaler and the tone map, which draws right after it.
class UpscalingGpuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        start({});
    }

    void TearDown() override
    {
        stop();
    }

    void start(const std::filesystem::path& upscalers)
    {
        Result<std::unique_ptr<RenderDevice>> device = RenderDevice::create({.backend = Rhi::c_testBackend,
                                                                             .appName = "Meow2 tests",
                                                                             .validation = true,
                                                                             .presentation = false,
                                                                             .upscalerFolder = upscalers},
                                                                            m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_device = std::move(*device);
        m_library = std::make_unique<PipelineLibrary>(PipelineLibraryDeps{*m_device, m_assets, m_events, m_log});
        Result<std::unique_ptr<ToneMapPass>> pass = ToneMapPass::create(
            *m_library, shaderId("01a1b5e2-3c17-8000-80a4-7b19d2e6c058"), OffscreenTarget::format());
        ASSERT_TRUE(pass) << pass.error().message;
        m_toneMap = std::move(*pass);
        m_upscaler = std::make_unique<Upscaler>(*m_device, *m_library, shaderId("01a1b5e2-3c28-8000-80a4-7b19d2e6c069"),
                                                m_log, "Test");
        Rhi::IRhiDevice& rhi = m_device->device();
        const auto texture = [&](std::uint32_t side, Rhi::RhiFormat format)
        {
            Result<Rhi::TextureHandle> made =
                rhi.createTexture({.width = side, .height = side, .format = format, .renderTarget = true});
            EXPECT_TRUE(made) << made.error().message;
            return made.value_or(Rhi::TextureHandle{});
        };
        m_color = texture(c_render, Rhi::RhiFormat::Rgba16Float);
        m_motion = texture(c_render, Rhi::RhiFormat::Rg16Float);
        m_depth = texture(c_render, Rhi::RhiFormat::D32Float);
        m_full = texture(c_output, Rhi::RhiFormat::Rgba16Float);
        for (Rhi::BufferHandle* buffer : {&m_colorUpload, &m_motionUpload})
        {
            Result<Rhi::BufferHandle> made =
                rhi.createBuffer({.size = std::uint64_t{c_output} * c_output * 8, .memory = Rhi::RhiMemory::Upload});
            ASSERT_TRUE(made);
            *buffer = *made;
        }
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_output, c_output);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void stop()
    {
        if (!m_device)
        {
            return;
        }
        Rhi::IRhiDevice& rhi = m_device->device();
        rhi.waitIdle();
        m_upscaler.reset();
        m_toneMap.reset();
        m_library.reset();
        for (const Rhi::TextureHandle texture : {m_color, m_motion, m_depth, m_full})
        {
            rhi.destroy(texture);
        }
        rhi.destroy(m_colorUpload);
        rhi.destroy(m_motionUpload);
        m_target.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
        m_device.reset();
    }

    static AssetId shaderId(std::string_view text)
    {
        return Uuid::parse(text).and_then([](const Uuid& u) { return AssetId::fromUuid(u); }).value();
    }

    /// @brief Fills a picture with the stripes, moved by `offset` output pixels.
    /// @param side    The picture's side in pixels.
    /// @param samples Looks per pixel and axis: 1 as the GPU draws, more for the picture it should become.
    void fill(std::uint32_t side, int samples, const Math::Vec2& offset, const Math::Vec2& jitter)
    {
        std::vector<std::uint16_t> texels;
        texels.reserve(std::size_t{side} * side * 4);
        const float scale = static_cast<float>(c_output) / static_cast<float>(side);
        for (std::uint32_t y = 0; y < side; ++y)
        {
            for (std::uint32_t x = 0; x < side; ++x)
            {
                float sum = 0.0F;
                for (int i = 0; i < samples * samples; ++i)
                {
                    const auto count = static_cast<float>(samples);
                    const float inX = (static_cast<float>(i % samples) + 0.5F) / count;
                    const float inY = (static_cast<float>(i / samples) + 0.5F) / count;
                    sum += stripes((static_cast<float>(x) + inX - jitter.x) * scale - offset.x,
                                   (static_cast<float>(y) + inY - jitter.y) * scale - offset.y);
                }
                const std::uint16_t half = Math::toHalf(sum / static_cast<float>(samples * samples));
                texels.insert(texels.end(), {half, half, half, Math::toHalf(1.0F)});
            }
        }
        std::memcpy(m_device->device().mappedMemory(m_colorUpload).data(), texels.data(), texels.size() * 2);
    }

    /// @brief The picture as it should be: every pixel the average of what it covers.
    Bytes ideal(const Math::Vec2& offset = {})
    {
        fill(c_output, 8, offset, {});
        return draw(m_full, m_fullState, std::nullopt, {}, {});
    }

    /// @brief One frame at the scene's size, scaled up by the tone map alone.
    Bytes single(const Math::Vec2& offset = {})
    {
        fill(c_render, 1, offset, {});
        return draw(m_color, m_colorState, std::nullopt, {}, {});
    }

    /// @brief Frames of the moving stripes, rebuilt.
    /// @param method Off isn't one.
    /// @param speed  How far they move per frame, in output pixels.
    /// @param frames How many.
    /// @return The last.
    Bytes rebuilt(UpscalingMethod method, const Math::Vec2& speed, std::uint32_t frames)
    {
        Bytes last;
        for (std::uint32_t frame = 0; frame < frames && !HasFatalFailure(); ++frame)
        {
            const Math::Vec2 jitter = jitterOffset(frame, jitterPhases(UpscalingQuality::Performance));
            const auto passed = static_cast<float>(frame);
            fill(c_render, 1, {speed.x * passed, speed.y * passed}, jitter);
            last = draw(m_color, m_colorState,
                        UpscalingSettings{.method = method, .quality = UpscalingQuality::Performance}, speed, jitter);
        }
        return last;
    }

    /// @brief Uploads the filled picture into `picture` and shows it, through the upscaler if there are settings.
    Bytes draw(Rhi::TextureHandle picture, Rhi::ResourceState& state, const std::optional<UpscalingSettings>& settings,
               const Math::Vec2& speed, const Math::Vec2& jitter)
    {
        using Rhi::ResourceState;
        Rhi::IRhiDevice& rhi = m_device->device();
        // From last frame to this one in clip space, whose Y is up.
        const std::uint16_t motion[2] = {Math::toHalf(2.0F * speed.x / static_cast<float>(c_output)),
                                         Math::toHalf(-2.0F * speed.y / static_cast<float>(c_output))};
        for (std::size_t i = 0; i < std::size_t{c_render} * c_render; ++i)
        {
            std::memcpy(rhi.mappedMemory(m_motionUpload).data() + i * 4, motion, 4);
        }
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame();
        EXPECT_TRUE(list);
        (*list)->barrier(picture, state, ResourceState::CopyTarget);
        (*list)->copyBufferToTexture(m_colorUpload, picture);
        (*list)->barrier(picture, ResourceState::CopyTarget, ResourceState::ShaderRead);
        state = ResourceState::ShaderRead;
        (*list)->barrier(m_motion, m_motionState, ResourceState::CopyTarget);
        (*list)->copyBufferToTexture(m_motionUpload, m_motion);
        (*list)->barrier(m_motion, ResourceState::CopyTarget, ResourceState::ShaderRead);
        m_motionState = ResourceState::ShaderRead;
        (*list)->barrier(m_depth, m_depthState, ResourceState::DepthTarget);
        (*list)->beginRendering({.depth = m_depth, .clearDepth = 0.02F}); // a wall five metres away
        (*list)->endRendering();
        (*list)->barrier(m_depth, ResourceState::DepthTarget, ResourceState::ShaderRead);
        m_depthState = ResourceState::ShaderRead;

        RenderGraph graph;
        GraphResource shown = graph.import(picture, ResourceState::ShaderRead, "Picture");
        Rhi::TextureHandle shownTexture = picture;
        const GraphResource output = graph.import(m_target->texture(), ResourceState::Undefined, "Target");
        if (settings)
        {
            Math::Mat4 identity{};
            identity._11 = identity._22 = identity._33 = identity._44 = 1.0F;
            const std::optional<UpscaledPicture> made =
                m_upscaler->addPasses(graph, rhi.frameSlot(), *settings,
                                      {.color = shown,
                                       .colorTexture = picture,
                                       .depth = graph.import(m_depth, ResourceState::ShaderRead, "Depth"),
                                       .depthTexture = m_depth,
                                       .motion = graph.import(m_motion, ResourceState::ShaderRead, "Motion"),
                                       .motionTexture = m_motion,
                                       .renderWidth = c_render,
                                       .renderHeight = c_render,
                                       .outputWidth = c_output,
                                       .outputHeight = c_output,
                                       .jitter = jitter,
                                       .reprojection = identity});
            EXPECT_TRUE(made);
            if (made)
            {
                shown = made->resource;
                shownTexture = made->texture;
            }
        }
        m_toneMap->addPass(graph, shown, shownTexture, output, m_target->texture(), rhi);
        graph.compile();
        // One recording thread: the device was made with one, and what comes after FSR shares its command pool.
        Jobs::JobSystem jobs{{.threadCount = 1}, m_log};
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(rhi, jobs);
        EXPECT_TRUE(lists);
        m_upscaler->endFrame(graph);
        Result<Rhi::IRhiCommandList*> tail = rhi.commandList(0);
        EXPECT_TRUE(tail);
        (*tail)->barrier(m_target->texture(), ResourceState::ColorTarget, ResourceState::CopySource);
        m_target->copyToCpu(**tail);
        lists->push_back(*tail);
        EXPECT_TRUE(rhi.endFrame(*lists));
        rhi.waitIdle();
        Bytes red(std::size_t{c_output} * c_output);
        const auto pixels = std::as_bytes(m_target->pixels());
        for (std::size_t i = 0; i < red.size(); ++i)
        {
            red[i] = std::to_integer<std::uint8_t>(pixels[i * 4]);
        }
        return red;
    }

    /// @brief Skips the test where FSR can't run: a GPU it doesn't support, or a build without it.
    [[nodiscard]] bool hasFsr()
    {
        return m_device->device()
            .createUpscaler({.renderWidth = c_render,
                             .renderHeight = c_render,
                             .outputWidth = c_output,
                             .outputHeight = c_output,
                             .name = "Probe"})
            .has_value();
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_device;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<ToneMapPass> m_toneMap;
    std::unique_ptr<Upscaler> m_upscaler;
    std::unique_ptr<OffscreenTarget> m_target;
    Rhi::TextureHandle m_color{};  ///< The scene.
    Rhi::TextureHandle m_motion{}; ///< Its motion vectors.
    Rhi::TextureHandle m_depth{};  ///< Its depth.
    Rhi::TextureHandle m_full{};   ///< A picture at the output's size.
    Rhi::ResourceState m_colorState = Rhi::ResourceState::Undefined;
    Rhi::ResourceState m_motionState = Rhi::ResourceState::Undefined;
    Rhi::ResourceState m_depthState = Rhi::ResourceState::Undefined;
    Rhi::ResourceState m_fullState = Rhi::ResourceState::Undefined;
    Rhi::BufferHandle m_colorUpload{};
    Rhi::BufferHandle m_motionUpload{};
};
} // namespace

TEST_F(UpscalingGpuTest, TaaSmoothsAnEdge)
{
    const Bytes wanted = ideal();
    const double alone = difference(wanted, single());
    const double together = difference(wanted, rebuilt(UpscalingMethod::Taa, {}, 48));
    RecordProperty("alone", std::to_string(alone));
    RecordProperty("together", std::to_string(together));
    EXPECT_EQ(m_upscaler->running(), "TAA");
    EXPECT_LT(together, alone * 0.6) << "alone " << alone << ", together " << together;
}

TEST_F(UpscalingGpuTest, TaaFollowsAMovingObject)
{
    // Moving, with a fraction of a pixel per frame, so the history is read between its pixels every time.
    constexpr std::uint32_t c_frames = 32;
    const Math::Vec2 speed{1.3F, 0.7F};
    const Math::Vec2 end{speed.x * (c_frames - 1), speed.y * (c_frames - 1)};
    const Bytes wanted = ideal(end);
    const double alone = difference(wanted, single(end));
    const double together = difference(wanted, rebuilt(UpscalingMethod::Taa, speed, c_frames));
    EXPECT_LT(together, alone * 0.8) << "alone " << alone << ", together " << together;
}

TEST_F(UpscalingGpuTest, FsrRebuildsTheFullSize)
{
    if (!hasFsr())
    {
        GTEST_SKIP() << "FSR doesn't run here";
    }
    const Bytes wanted = ideal();
    const double alone = difference(wanted, single());
    const double together = difference(wanted, rebuilt(UpscalingMethod::Fsr, {}, 48));
    EXPECT_TRUE(m_upscaler->running().starts_with("FSR ")) << m_upscaler->running();
    // Measured with FSR 3.1.6: 0.67 as it is, and 0.80 or more with either axis of the jitter turned around.
    EXPECT_LT(together, alone * 0.75) << "alone " << alone << ", together " << together;
}

TEST_F(UpscalingGpuTest, FsrFollowsAMovingObject)
{
    if (!hasFsr())
    {
        GTEST_SKIP() << "FSR doesn't run here";
    }
    // Wrong signs or scales of our motion vectors would have it look for the past in the wrong place.
    constexpr std::uint32_t c_frames = 32;
    const Math::Vec2 speed{1.3F, 0.7F};
    const Math::Vec2 end{speed.x * (c_frames - 1), speed.y * (c_frames - 1)};
    const Bytes wanted = ideal(end);
    const double alone = difference(wanted, single(end));
    const double together = difference(wanted, rebuilt(UpscalingMethod::Fsr, speed, c_frames));
    EXPECT_LT(together, alone * 0.8) << "alone " << alone << ", together " << together;
}

TEST_F(UpscalingGpuTest, DrawsAfterFsr)
{
    if (!hasFsr())
    {
        GTEST_SKIP() << "FSR doesn't run here";
    }
    // FSR binds its own heaps and pipelines: on the same command list, the engine's must be back afterwards.
    fill(c_render, 1, {}, {});
    static_cast<void>(draw(m_color, m_colorState,
                           UpscalingSettings{.method = UpscalingMethod::Fsr, .quality = UpscalingQuality::Performance},
                           {}, {}));
    Rhi::IRhiDevice& rhi = m_device->device();
    Result<std::unique_ptr<Rhi::IRhiUpscaler>> fsr = rhi.createUpscaler({.renderWidth = c_render,
                                                                         .renderHeight = c_render,
                                                                         .outputWidth = c_output,
                                                                         .outputHeight = c_output,
                                                                         .name = "Same list"});
    ASSERT_TRUE(fsr) << fsr.error().message;
    Result<Rhi::TextureHandle> output = rhi.createTexture(
        {.width = c_output, .height = c_output, .format = Rhi::RhiFormat::Rgba16Float, .storage = true});
    ASSERT_TRUE(output);
    Result<Rhi::IRhiCommandList*> list = rhi.beginFrame();
    ASSERT_TRUE(list);
    (*list)->barrier(*output, Rhi::ResourceState::Undefined, Rhi::ResourceState::ShaderWrite);
    EXPECT_TRUE((*list)->upscale(
        **fsr, {.color = m_color, .depth = m_depth, .motion = m_motion, .output = *output, .reset = true}));
    (*list)->barrier(*output, Rhi::ResourceState::ShaderWrite, Rhi::ResourceState::ShaderRead);
    // The tone map, recorded by hand on the same list.
    RenderGraph graph;
    const GraphResource source = graph.import(*output, Rhi::ResourceState::ShaderRead, "Upscaled");
    const GraphResource target = graph.import(m_target->texture(), Rhi::ResourceState::Undefined, "Target");
    m_toneMap->addPass(graph, source, *output, target, m_target->texture(), rhi);
    graph.compile();
    (*list)->barrier(m_target->texture(), Rhi::ResourceState::Undefined, Rhi::ResourceState::ColorTarget);
    graph.passes().front().record(**list);
    (*list)->barrier(m_target->texture(), Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
    m_target->copyToCpu(**list);
    ASSERT_TRUE(rhi.endFrame());
    rhi.waitIdle();
    const auto pixels = std::as_bytes(m_target->pixels());
    std::uint32_t lit = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4)
    {
        lit += std::to_integer<int>(pixels[i]) > 100 ? 1U : 0U; // the bright stripes: half of it
    }
    EXPECT_GT(lit, c_output * c_output * 4 / 10);
    EXPECT_LT(lit, c_output * c_output * 6 / 10);
    fsr->reset(); // while the device is running: destroyed once the GPU is done with it
    rhi.destroy(*output);
}

TEST_F(UpscalingGpuTest, FallsBackWithoutTheDlls)
{
    stop();
    start(std::filesystem::path{"no-such-folder"});
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(hasFsr());
    const Bytes wanted = ideal();
    const double alone = difference(wanted, single());
    const double together = difference(wanted, rebuilt(UpscalingMethod::Fsr, {}, 48));
    EXPECT_EQ(m_upscaler->running(), "TAA") << "our own filter instead";
    EXPECT_LT(together, alone * 0.6) << "alone " << alone << ", together " << together;
}

TEST_F(UpscalingGpuTest, StartsOverWithAnotherMethod)
{
    static_cast<void>(rebuilt(UpscalingMethod::Taa, {}, 8));
    // Off, on, and the other method in between: no old picture may show through, and nothing may fail to be made.
    const Bytes wanted = ideal();
    static_cast<void>(rebuilt(UpscalingMethod::Fsr, {}, 4));
    const Bytes again = rebuilt(UpscalingMethod::Taa, {}, 48);
    EXPECT_LT(difference(wanted, again), difference(wanted, single()) * 0.6);
}
} // namespace Meow2::Renderer
