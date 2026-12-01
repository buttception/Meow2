/// @file
/// @brief Tests for SpritePass on a real GPU: sprites drawn in order with alpha blending, their textures sampled
///        nearest or linear, and the scene's depth hiding sprites behind it.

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
#include <Meow2/Graphics/Renderer/SpritePass.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 64; ///< The target is c_size × c_size.

/// @brief A headless device, the pipeline library, sprite passes with and without depth, and a 2 × 1 texture (a red
///        texel, then a blue one).
class SpritePassTest : public ::testing::Test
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
        const Result<AssetId> shader = Uuid::parse("01a1b5e2-3c20-8000-80a4-7b19d2e6c061")
                                           .and_then([](const Uuid& u) { return AssetId::fromUuid(u); });
        ASSERT_TRUE(shader);
        m_flat = std::make_unique<SpritePass>(*m_render, *m_library, *shader, OffscreenTarget::format(),
                                              Rhi::RhiFormat::Unknown, m_log);
        m_tested = std::make_unique<SpritePass>(*m_render, *m_library, *shader, OffscreenTarget::format(),
                                                Rhi::RhiFormat::D32Float, m_log);

        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::TextureHandle> texture =
            rhi.createTexture({.width = 2, .height = 1, .format = Rhi::RhiFormat::Rgba8Unorm, .name = "Red blue"});
        ASSERT_TRUE(texture) << texture.error().message;
        m_texture = *texture;
        Result<Rhi::BufferHandle> upload = rhi.createBuffer({.size = 8, .memory = Rhi::RhiMemory::Upload});
        ASSERT_TRUE(upload);
        m_upload = *upload;
        constexpr std::array<std::uint8_t, 8> c_texels{255, 0, 0, 255, 0, 0, 255, 255};
        std::memcpy(rhi.mappedMemory(m_upload).data(), c_texels.data(), c_texels.size());
        Result<Rhi::TextureHandle> depth = rhi.createTexture(
            {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::D32Float, .renderTarget = true});
        ASSERT_TRUE(depth) << depth.error().message;
        m_depth = *depth;
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void TearDown() override
    {
        m_flat.reset();
        m_tested.reset();
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        rhi.destroy(m_texture);
        rhi.destroy(m_upload);
        rhi.destroy(m_depth);
        m_target.reset();
        m_library.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    /// @brief A sprite over part of the target, in clip space (the view-projection is the identity): x from `left` to
    ///        `right`, the full height, at depth `z`, showing the whole texture.
    [[nodiscard]] SpriteQuad quad(float left, float right, Math::Color color, float z = 0.5F,
                                  SpriteFilter filter = SpriteFilter::Nearest) const
    {
        return SpriteQuad{.origin = {left, -1.0F, z},
                          .axisX = {right - left, 0.0F, 0.0F},
                          .axisY = {0.0F, 2.0F, 0.0F},
                          .uv0 = {0.0F, 1.0F},
                          .uv1 = {1.0F, 0.0F},
                          .color = color,
                          .texture = m_render->device().bindlessIndex(m_texture),
                          .filter = filter};
    }

    /// @brief Clears the target to black (and the depth to `depthClear`, when tested), draws `sprites`, and reads it
    ///        back.
    void draw(const std::vector<SpriteQuad>& sprites, std::optional<float> depthClear = std::nullopt,
              float brightness = 1.0F)
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame(); // runs first: the texture upload
        ASSERT_TRUE(list);
        if (!m_uploaded)
        {
            (*list)->barrier(m_texture, Rhi::ResourceState::Undefined, Rhi::ResourceState::CopyTarget);
            (*list)->copyBufferToTexture(m_upload, m_texture);
            (*list)->barrier(m_texture, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
            m_uploaded = true;
        }
        RenderGraph graph;
        const GraphResource color = graph.import(m_target->texture(), Rhi::ResourceState::Undefined, "Target");
        const GraphResource depth = graph.import(m_depth, m_depthState, "Depth");
        const Rhi::TextureHandle colorTexture = m_target->texture();
        const Rhi::TextureHandle depthTexture = m_depth;
        std::vector<GraphAccess> accesses{{color, Rhi::ResourceState::ColorTarget}};
        if (depthClear)
        {
            accesses.push_back({depth, Rhi::ResourceState::DepthTarget});
        }
        graph.addPass({.name = "Clear",
                       .accesses = std::move(accesses),
                       .record = [colorTexture, depthTexture, depthClear](Rhi::IRhiCommandList& commands)
                       {
                           commands.beginRendering(
                               Rhi::RenderTargets{.color = colorTexture,
                                                  .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 1.0F},
                                                  .depth = depthClear ? depthTexture : Rhi::TextureHandle{},
                                                  .clearDepth = depthClear});
                           commands.endRendering();
                       }});
        Math::Mat4 identity;
        DirectX::XMStoreFloat4x4(&identity, DirectX::XMMatrixIdentity());
        SpritePass& pass = depthClear ? *m_tested : *m_flat;
        pass.beginFrame(rhi.frameSlot());
        pass.addPass(graph, rhi.frameSlot(), identity, sprites, brightness, color, colorTexture,
                     depthClear ? std::optional{depth} : std::nullopt, depthTexture);
        graph.compile();
        if (depthClear)
        {
            m_depthState = Rhi::ResourceState::DepthTarget;
        }
        Jobs::JobSystem jobs{{.threadCount = 1}, m_log}; // one recording thread: the device was made with one
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(rhi, jobs);
        ASSERT_TRUE(lists) << lists.error().message;
        Result<Rhi::IRhiCommandList*> tail = rhi.commandList(0);
        ASSERT_TRUE(tail);
        (*tail)->barrier(colorTexture, Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        m_target->copyToCpu(**tail);
        lists->push_back(*tail);
        ASSERT_TRUE(rhi.endFrame(*lists));
        rhi.waitIdle();
    }

    /// @brief A pixel of the last draw: R, G, B, A.
    [[nodiscard]] std::array<std::uint8_t, 4> pixel(std::uint32_t x, std::uint32_t y) const
    {
        std::array<std::uint8_t, 4> value{};
        std::memcpy(value.data(), m_target->pixels().data() + (std::size_t{y} * c_size + x) * 4, 4);
        return value;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<SpritePass> m_flat;   ///< Drawn on top.
    std::unique_ptr<SpritePass> m_tested; ///< Tested against m_depth.
    Rhi::TextureHandle m_texture{};
    Rhi::BufferHandle m_upload{};
    Rhi::TextureHandle m_depth{};
    Rhi::ResourceState m_depthState = Rhi::ResourceState::Undefined;
    bool m_uploaded = false;
    std::unique_ptr<OffscreenTarget> m_target;
};
} // namespace

// T7: a nearest-filtered sprite shows its texture's texels sharply (left half red, right half blue), tinted; a
//     linear one blends them across the middle; brightness scales the colour.
TEST_F(SpritePassTest, SamplesItsTexture)
{
    const Math::Color white{1.0F, 1.0F, 1.0F, 1.0F};
    draw({quad(-1.0F, 1.0F, white)});
    EXPECT_GT(pixel(30, 10)[0], 250);
    EXPECT_LT(pixel(30, 10)[2], 5) << "just left of the middle: the red texel";
    EXPECT_GT(pixel(33, 50)[2], 250);
    EXPECT_LT(pixel(33, 50)[0], 5) << "just right: the blue one";

    draw({quad(-1.0F, 1.0F, white, 0.5F, SpriteFilter::Linear)});
    EXPECT_GT(pixel(31, 10)[0], 60) << "linear: a blend across the middle";
    EXPECT_GT(pixel(31, 10)[2], 60);
    EXPECT_GT(pixel(2, 10)[0], 250) << "the edge clamps to the red texel";

    draw({quad(-1.0F, 1.0F, Math::Color{0.0F, 1.0F, 1.0F, 1.0F})}, std::nullopt, 0.5F);
    EXPECT_LT(pixel(10, 10)[0], 5) << "tinted cyan: red × 0";
    EXPECT_NEAR(pixel(50, 10)[2], 128, 2) << "blue × 1 × brightness 0.5";
}

// T8: sprites are drawn in the order given, each blended over what's there by its opacity.
TEST_F(SpritePassTest, BlendsInOrder)
{
    // An opaque red-blue sprite over the left half, then a white one at half opacity over the middle.
    draw({quad(-1.0F, 0.0F, Math::Color{1.0F, 1.0F, 1.0F, 1.0F}),
          quad(-0.5F, 0.5F, Math::Color{1.0F, 1.0F, 1.0F, 0.5F})});
    EXPECT_EQ(pixel(4, 32)[0], 255) << "the first only: its red texel";
    const auto mixed = pixel(20, 32); // the first's blue texel, half covered by the second's red one
    EXPECT_NEAR(mixed[0], 128, 2);
    EXPECT_NEAR(mixed[2], 128, 2);
    const auto halfBlue = pixel(44, 32); // the second's blue texel over black
    EXPECT_LT(halfBlue[0], 3);
    EXPECT_NEAR(halfBlue[2], 128, 2);
    EXPECT_EQ(pixel(60, 32)[2], 0) << "nothing drawn there";
}

// T9: with the scene's depth, a sprite behind what's there is hidden and one in front is drawn; neither writes
//     depth (reversed Z: nearer is larger).
TEST_F(SpritePassTest, TestsTheScenesDepth)
{
    const Math::Color white{1.0F, 1.0F, 1.0F, 1.0F};
    draw({quad(-1.0F, 0.0F, white, 0.25F), quad(0.0F, 1.0F, white, 0.75F)}, 0.5F);
    EXPECT_EQ(pixel(10, 32)[0], 0) << "behind the depth of 0.5: hidden";
    EXPECT_EQ(pixel(50, 32)[2], 255) << "in front: drawn";
    // Overlapping sprites in front of the depth: both drawn, the later one over the nearer one (order, not depth,
    // decides), since sprites don't write depth.
    draw({quad(-1.0F, 1.0F, white, 0.9F), quad(-1.0F, 1.0F, Math::Color{0.0F, 1.0F, 0.0F, 1.0F}, 0.6F)}, 0.5F);
    EXPECT_EQ(pixel(10, 32)[0], 0) << "the later sprite, green × red = black, covers the nearer one";
    EXPECT_EQ(pixel(10, 32)[3], 255);
}
} // namespace Meow2::Renderer
