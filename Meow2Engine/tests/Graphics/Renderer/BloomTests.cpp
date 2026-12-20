/// @file
/// @brief Tests for bloom on a real GPU: what's bright glows over its surroundings, evenly, and nothing else does
///        (#306).

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Graphics/Renderer/Bloom.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Math/Packing.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 96; ///< The picture is c_size × c_size.

/// @brief A headless device, bloom and the tone map that adds it.
class BloomTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Result<std::unique_ptr<RenderDevice>> device = RenderDevice::create(
            {.backend = Rhi::c_testBackend, .appName = "Meow2 tests", .validation = true, .presentation = false},
            m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_render = std::move(*device);
        m_library = std::make_unique<PipelineLibrary>(PipelineLibraryDeps{*m_render, m_assets, m_events, m_log});
        Result<std::unique_ptr<ToneMapPass>> pass = ToneMapPass::create(
            *m_library, shaderId("01a1b5e2-3c17-8000-80a4-7b19d2e6c058"), OffscreenTarget::format());
        ASSERT_TRUE(pass) << pass.error().message;
        m_toneMap = std::move(*pass);
        m_bloom =
            std::make_unique<Bloom>(*m_render, *m_library, shaderId("01a1b5e2-3c24-8000-80a4-7b19d2e6c065"), m_log);
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::TextureHandle> hdr = rhi.createTexture(
            {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::Rgba16Float, .renderTarget = true});
        ASSERT_TRUE(hdr) << hdr.error().message;
        m_hdr = *hdr;
        Result<Rhi::BufferHandle> upload =
            rhi.createBuffer({.size = std::uint64_t{c_size} * c_size * 8, .memory = Rhi::RhiMemory::Upload});
        ASSERT_TRUE(upload);
        m_upload = *upload;
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void TearDown() override
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        m_bloom.reset();
        m_toneMap.reset();
        m_library.reset();
        rhi.destroy(m_hdr);
        rhi.destroy(m_upload);
        m_target.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    static AssetId shaderId(std::string_view text)
    {
        return Uuid::parse(text).and_then([](const Uuid& u) { return AssetId::fromUuid(u); }).value();
    }

    /// @brief Draws a black picture with one square of `value`, through bloom and the tone map, and reads it back.
    void draw(std::uint32_t left, std::uint32_t top, std::uint32_t side, float value,
              const std::optional<BloomSettings>& settings)
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        std::vector<std::uint16_t> texels;
        for (std::uint32_t y = 0; y < c_size; ++y)
        {
            for (std::uint32_t x = 0; x < c_size; ++x)
            {
                const bool in = x >= left && x < left + side && y >= top && y < top + side;
                const std::uint16_t half = Math::toHalf(in ? value : 0.0F);
                texels.insert(texels.end(), {half, half, half, Math::toHalf(1.0F)});
            }
        }
        std::memcpy(rhi.mappedMemory(m_upload).data(), texels.data(), texels.size() * sizeof(std::uint16_t));
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame();
        ASSERT_TRUE(list);
        (*list)->barrier(m_hdr, m_hdrState, Rhi::ResourceState::CopyTarget);
        (*list)->copyBufferToTexture(m_upload, m_hdr);
        (*list)->barrier(m_hdr, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
        m_hdrState = Rhi::ResourceState::ShaderRead;
        RenderGraph graph;
        const GraphResource source = graph.import(m_hdr, Rhi::ResourceState::ShaderRead, "HDR");
        const GraphResource output = graph.import(m_target->texture(), Rhi::ResourceState::Undefined, "Target");
        std::optional<BloomInput> glow;
        if (settings)
        {
            glow = m_bloom->addPasses(graph, source, m_hdr, c_size, c_size, *settings);
            ASSERT_TRUE(glow);
        }
        m_toneMap->addPass(graph, source, m_hdr, output, m_target->texture(), rhi, glow);
        graph.compile();
        Jobs::JobSystem jobs{{.threadCount = 1}, m_log}; // one recording thread: the device was made with one
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(rhi, jobs);
        ASSERT_TRUE(lists) << lists.error().message;
        Result<Rhi::IRhiCommandList*> tail = rhi.commandList(0);
        ASSERT_TRUE(tail);
        (*tail)->barrier(m_target->texture(), Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        m_target->copyToCpu(**tail);
        lists->push_back(*tail);
        ASSERT_TRUE(rhi.endFrame(*lists));
        rhi.waitIdle();
    }

    /// @brief A pixel's red in the last picture.
    [[nodiscard]] int red(std::uint32_t x, std::uint32_t y) const
    {
        return std::to_integer<int>(std::as_bytes(m_target->pixels())[(std::size_t{y} * c_size + x) * 4]);
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<ToneMapPass> m_toneMap;
    std::unique_ptr<Bloom> m_bloom;
    std::unique_ptr<OffscreenTarget> m_target;
    Rhi::TextureHandle m_hdr{};
    Rhi::ResourceState m_hdrState = Rhi::ResourceState::Undefined;
    Rhi::BufferHandle m_upload{};
};
} // namespace

TEST_F(BloomTest, GlowsEvenlyAroundWhatIsBright)
{
    constexpr std::uint32_t c_middle = c_size / 2;
    draw(c_middle - 4, c_middle - 4, 8, 20.0F, std::nullopt);
    EXPECT_EQ(red(c_middle + 10, c_middle), 0) << "no bloom";

    draw(c_middle - 4, c_middle - 4, 8, 20.0F, BloomSettings{.intensity = 1.0F, .threshold = 1.0F, .spread = 0.7F});
    const int near = red(c_middle + 8, c_middle);
    const int middle = red(c_middle + 16, c_middle);
    const int far = red(c_middle + 30, c_middle);
    EXPECT_GT(near, middle);
    EXPECT_GT(middle, far) << "fading outwards";
    EXPECT_GT(middle, 10);
    for (const std::uint32_t away : {8U, 16U, 30U})
    {
        // The square covers 44 to 51, so the pixel mirrored from 48 + away is 47 - away.
        EXPECT_NEAR(red(c_middle + away, c_middle), red(c_middle - 1 - away, c_middle), 3) << "left and right";
        EXPECT_NEAR(red(c_middle + away, c_middle), red(c_middle, c_middle + away), 3) << "across and down";
    }
    // Drawn again over the last frame's textures, the same.
    draw(c_middle - 4, c_middle - 4, 8, 20.0F, BloomSettings{.intensity = 1.0F, .threshold = 1.0F, .spread = 0.7F});
    EXPECT_EQ(red(c_middle + 16, c_middle), middle);
}

TEST_F(BloomTest, OnlyWhatIsBrightGlows)
{
    draw(40, 40, 16, 0.4F, BloomSettings{.intensity = 1.0F, .threshold = 1.0F, .spread = 0.7F});
    EXPECT_EQ(red(60, 48), 0) << "below half the threshold";
    draw(40, 40, 16, 0.4F, BloomSettings{.intensity = 1.0F, .threshold = 0.0F, .spread = 0.7F});
    EXPECT_GT(red(60, 48), 0) << "no threshold: everything does";

    // Wrapping round the picture's edge would light its other side.
    draw(0, 40, 8, 20.0F, BloomSettings{.intensity = 1.0F, .threshold = 1.0F, .spread = 0.2F});
    EXPECT_GT(red(12, 44), 20);
    EXPECT_LT(red(c_size - 1, 44), 6);

    // A broken pixel stays one: it isn't spread.
    draw(48, 48, 1, std::nanf(""), BloomSettings{.intensity = 1.0F, .threshold = 1.0F, .spread = 0.7F});
    EXPECT_EQ(red(56, 48), 0);
    EXPECT_EQ(red(10, 10), 0);
}
} // namespace Meow2::Renderer
