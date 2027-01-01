/// @file
/// @brief Tests for WorldUiPass on a real GPU: panels drawn in place, hidden by the scene's depth or on top of it, bent
///        without gaps, and arcs.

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
#include <Meow2/Graphics/Renderer/WorldUiPass.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
using GameUi::UiBox;
using GameUi::UiPanel;
using GameUi::UiPanelPicture;
using GameUi::UiQuad;
using GameUi::UiQuadKind;

constexpr std::uint32_t c_size = 64; ///< The target is c_size × c_size.

/// @brief A headless device, the panel pass, a target and the scene's depth at half its size. The camera is at the
///        origin and looks along +Z with a 90° view: at 2 m, 16 pixels are a metre.
class WorldUiPassTest : public ::testing::Test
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
        const Result<AssetId> shader = Uuid::parse("01a24c62-5a11-8000-80a8-ab5e98d7d173")
                                           .and_then([](const Uuid& u) { return AssetId::fromUuid(u); });
        ASSERT_TRUE(shader);
        m_pass = std::make_unique<WorldUiPass>(*m_render, *m_library, *shader, m_log);
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::TextureHandle> depth = rhi.createTexture(
            {.width = c_size / 2, .height = c_size / 2, .format = Rhi::RhiFormat::D32Float, .renderTarget = true});
        ASSERT_TRUE(depth) << depth.error().message;
        m_depth = *depth;
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void TearDown() override
    {
        m_pass.reset();
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        rhi.destroy(m_depth);
        m_target.reset();
        m_library.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    /// @brief A 2 m × 2 m panel of 100 × 100 units, `distance` metres ahead, with nothing on it.
    static UiPanelPicture panelAt(float distance)
    {
        UiPanelPicture picture{};
        picture.panel.width = 2.0F;
        picture.panel.height = 2.0F;
        picture.panel.unitsPerMeter = 50.0F;
        DirectX::XMStoreFloat4x4(&picture.panel.world, DirectX::XMMatrixTranslation(0.0F, 0.0F, distance));
        return picture;
    }

    static UiQuad solid(UiBox box, const Math::Color& color)
    {
        return {.box = box, .color = color, .kind = UiQuadKind::Solid, .clip = c_page};
    }

    /// @brief Draws panels over black, with everything in the scene at `depth` metres (0: nothing there).
    void draw(const std::vector<UiPanelPicture>& panels, float depth = 0.0F)
    {
        const Math::CameraLens lens{.verticalFov = Math::toRadians(90.0F), .nearZ = 0.1F};
        const Math::CameraMatrices camera = Math::cameraMatrices(Math::Transform{}, lens, 1.0F);
        const float cleared = depth > 0.0F ? 0.1F / depth : 0.0F;
        Rhi::IRhiDevice& rhi = m_render->device();
        ASSERT_TRUE(rhi.beginFrame());
        RenderGraph graph;
        const Rhi::TextureHandle colorTexture = m_target->texture();
        const Rhi::TextureHandle depthTexture = m_depth;
        const GraphResource color = graph.import(colorTexture, Rhi::ResourceState::Undefined, "Target");
        const GraphResource sceneDepth = graph.import(depthTexture, Rhi::ResourceState::Undefined, "Depth");
        graph.addPass({.name = "Clear",
                       .accesses = {{color, Rhi::ResourceState::ColorTarget}},
                       .record = [=](Rhi::IRhiCommandList& commands)
                       {
                           commands.beginRendering(Rhi::RenderTargets{
                               .color = colorTexture, .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 1.0F}});
                           commands.endRendering();
                       }});
        graph.addPass({.name = "Clear depth",
                       .accesses = {{sceneDepth, Rhi::ResourceState::DepthTarget}},
                       .record = [=](Rhi::IRhiCommandList& commands)
                       {
                           commands.beginRendering(
                               Rhi::RenderTargets{.color = {}, .depth = depthTexture, .clearDepth = cleared});
                           commands.endRendering();
                       }});
        m_pass->beginFrame(rhi.frameSlot());
        m_pass->addPass(graph,
                        {.frameSlot = rhi.frameSlot(),
                         .camera = {},
                         .projection = camera.projection,
                         .width = c_size,
                         .height = c_size,
                         .color = color,
                         .colorTexture = colorTexture,
                         .depth = sceneDepth,
                         .depthTexture = depthTexture},
                        panels);
        graph.compile();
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

    /// @brief A pixel of the last draw as a letter: r, g, b, w, or . for black and ? for anything between.
    [[nodiscard]] char pixel(std::uint32_t x, std::uint32_t y) const
    {
        std::array<std::uint8_t, 4> value{};
        std::memcpy(value.data(), m_target->pixels().data() + (std::size_t{y} * c_size + x) * 4, 4);
        int bits = 0;
        for (std::size_t i = 0; i < 3; ++i)
        {
            if (value[i] > 5 && value[i] < 250)
            {
                return '?';
            }
            bits |= value[i] >= 250 ? 1 << i : 0;
        }
        return ".rg?b??w"[bits];
    }

    static constexpr UiBox c_page{.x = 0.0F, .y = 0.0F, .width = 100.0F, .height = 100.0F};
    static constexpr Math::Color c_red{1.0F, 0.0F, 0.0F, 1.0F};
    static constexpr Math::Color c_green{0.0F, 1.0F, 0.0F, 1.0F};
    static constexpr Math::Color c_blue{0.0F, 0.0F, 1.0F, 1.0F};

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<WorldUiPass> m_pass;
    Rhi::TextureHandle m_depth{};
    std::unique_ptr<OffscreenTarget> m_target;
};
} // namespace

// #364 T8: a panel is drawn where it stands, upright and not mirrored, its quads in order and clipped; the nearer of
// two panels covers the other, whatever order they come in.
TEST_F(WorldUiPassTest, DrawnInPlace)
{
    UiPanelPicture picture = panelAt(2.0F);
    picture.quads.push_back(solid(c_page, c_red));
    picture.quads.push_back(solid({.x = 0.0F, .y = 0.0F, .width = 50.0F, .height = 50.0F}, c_green));
    UiQuad cut = solid({.x = 50.0F, .y = 50.0F, .width = 50.0F, .height = 50.0F}, c_blue);
    cut.clip = {.x = 75.0F, .y = 0.0F, .width = 25.0F, .height = 100.0F};
    picture.quads.push_back(cut);
    draw({picture});
    EXPECT_EQ(pixel(20, 20), 'g') << "top left";
    EXPECT_EQ(pixel(44, 20), 'r') << "top right";
    EXPECT_EQ(pixel(36, 44), 'r') << "cut off";
    EXPECT_EQ(pixel(44, 44), 'b') << "bottom right";
    EXPECT_EQ(pixel(10, 32), '.') << "beside it";
    EXPECT_EQ(pixel(52, 32), '.') << "beside it";

    UiPanelPicture behind = panelAt(4.0F);
    behind.quads.push_back(solid(c_page, c_blue));
    draw({picture, behind});
    EXPECT_EQ(pixel(28, 28), 'g');
    draw({});
    EXPECT_EQ(pixel(28, 28), '.');
}

// #364 T8: a nearer surface hides a panel, a further one doesn't, and one that's on top shows through anything.
TEST_F(WorldUiPassTest, HiddenByTheScene)
{
    UiPanelPicture picture = panelAt(2.0F);
    picture.quads.push_back(solid(c_page, c_red));
    draw({picture}, 1.0F);
    EXPECT_EQ(pixel(32, 32), '.');
    draw({picture}, 3.0F);
    EXPECT_EQ(pixel(32, 32), 'r');
    picture.panel.onTop = true;
    draw({picture}, 1.0F);
    EXPECT_EQ(pixel(32, 32), 'r');
}

// #364 T8: a bent panel has no gaps where its quads are cut along the bend. (Two solid quads that touch inside a pixel
// do show a faint line there: each covers half of it, and half over half isn't whole.)
TEST_F(WorldUiPassTest, BentWithoutGaps)
{
    UiPanelPicture picture = panelAt(2.0F);
    picture.panel.bend = Math::toRadians(120.0F);
    picture.quads.push_back(solid(c_page, c_red));
    draw({picture});
    // Its sides came nearer: each is 0.83 m to the side and 1.52 m ahead, so 17 pixels from the middle.
    for (std::uint32_t x = 17; x < 47; ++x)
    {
        EXPECT_EQ(pixel(x, 32), 'r') << x;
    }
    EXPECT_EQ(pixel(12, 32), '.');
    // And so they're taller than the middle.
    EXPECT_EQ(pixel(16, 13), 'r');
    EXPECT_EQ(pixel(32, 13), '.');
}

// #364 T8: a three-quarter ring: drawn from the top clockwise, hollow inside, open in the last quarter.
TEST_F(WorldUiPassTest, DrawsArcs)
{
    UiPanelPicture picture = panelAt(2.0F);
    picture.quads.push_back({.box = c_page,
                             .uv0 = {-50.0F, -50.0F},
                             .uv1 = {50.0F, 50.0F},
                             .color = c_green,
                             .kind = UiQuadKind::Arc,
                             .clip = c_page,
                             .arc = {30.0F, 48.0F, 0.0F, Math::toRadians(270.0F)}});
    draw({picture});
    EXPECT_EQ(pixel(40, 23), 'g') << "top right";
    EXPECT_EQ(pixel(40, 40), 'g') << "bottom right";
    EXPECT_EQ(pixel(23, 40), 'g') << "bottom left";
    EXPECT_EQ(pixel(23, 23), '.') << "the open quarter";
    EXPECT_EQ(pixel(32, 32), '.') << "the middle";
    EXPECT_EQ(pixel(17, 17), '.') << "the corner";
}

// #364 T11: chromatic aberration and the bulge on a panel: the colours are beside each other, each whole, and the
// corners are pulled in.
TEST_F(WorldUiPassTest, ColorsComeApartAndBulge)
{
    for (const float curve : {0.0F, 60.0F})
    {
        UiPanelPicture picture = panelAt(2.0F);
        picture.panel.bend = Math::toRadians(curve);
        UiQuad white = solid({.x = 25.0F, .y = 0.0F, .width = 50.0F, .height = 100.0F}, Math::Color{});
        white.color = {1.0F, 1.0F, 1.0F, 1.0F};
        white.effect = {.page = {100.0F, 100.0F}, .split = 12.5F};
        picture.quads.push_back(white);
        draw({picture});
        EXPECT_EQ(pixel(18, 32), '.') << curve;
        EXPECT_EQ(pixel(21, 32), 'b') << curve;
        EXPECT_EQ(pixel(32, 32), 'w') << curve;
        EXPECT_EQ(pixel(42, 32), 'r') << curve;
        EXPECT_EQ(pixel(46, 32), '.') << curve;
    }
    UiPanelPicture bulge = panelAt(2.0F);
    UiQuad red = solid(c_page, c_red);
    red.effect = {.page = {100.0F, 100.0F}, .lens = 1.0F};
    bulge.quads.push_back(red);
    draw({bulge});
    EXPECT_EQ(pixel(32, 32), 'r');
    EXPECT_EQ(pixel(22, 32), 'r');
    EXPECT_EQ(pixel(18, 32), '.') << "the side";
    EXPECT_EQ(pixel(20, 20), '.') << "the corner";
}
} // namespace Meow2::Renderer
