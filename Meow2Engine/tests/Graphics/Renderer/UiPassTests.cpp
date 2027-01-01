/// @file
/// @brief Tests for UiPass on a real GPU: solid, textured and distance-field text quads, blended in order and cut to
///        their clip rectangles.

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
#include <Meow2/Graphics/Renderer/UiPass.h>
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
using GameUi::UiQuad;
using GameUi::UiQuadKind;

constexpr std::uint32_t c_size = 64; ///< The target is c_size × c_size.

/// @brief A headless device, the pipeline library, a UI pass, and a 4 × 1 texture: red, blue, white, and a grey of
///        120 (just outside a distance field's edge of 128).
class UiPassTest : public ::testing::Test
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
        const Result<AssetId> shader = Uuid::parse("01a24c62-5a10-8000-80a8-ab5e98d7d172")
                                           .and_then([](const Uuid& u) { return AssetId::fromUuid(u); });
        ASSERT_TRUE(shader);
        m_pass = std::make_unique<UiPass>(*m_render, *m_library, *shader, m_log);

        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::TextureHandle> texture =
            rhi.createTexture({.width = 4, .height = 1, .format = Rhi::RhiFormat::Rgba8Unorm, .name = "UI texels"});
        ASSERT_TRUE(texture) << texture.error().message;
        m_texture = *texture;
        Result<Rhi::BufferHandle> upload = rhi.createBuffer({.size = 16, .memory = Rhi::RhiMemory::Upload});
        ASSERT_TRUE(upload);
        m_upload = *upload;
        constexpr std::array<std::uint8_t, 16> c_texels{255, 0,   0,   255, 0,   0,   255, 255,
                                                        255, 255, 255, 255, 120, 120, 120, 255};
        std::memcpy(rhi.mappedMemory(m_upload).data(), c_texels.data(), c_texels.size());
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void TearDown() override
    {
        m_pass.reset();
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        rhi.destroy(m_texture);
        rhi.destroy(m_upload);
        m_target.reset();
        m_library.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    /// @brief A quad over `box` that samples the middle of texel `texel` everywhere (so filtering doesn't matter).
    [[nodiscard]] UiQuad textured(UiBox box, std::uint32_t texel, UiQuadKind kind, Math::Color color) const
    {
        const Math::Vec2 uv{(static_cast<float>(texel) + 0.5F) / 4.0F, 0.5F};
        return UiQuad{.box = box,
                      .uv0 = uv,
                      .uv1 = uv,
                      .color = color,
                      .texture = m_render->device().bindlessIndex(m_texture),
                      .kind = kind,
                      .clip = c_screen};
    }

    /// @brief Clears the target to black, draws `quads`, and reads it back.
    void draw(const std::vector<UiQuad>& quads)
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame(); // runs first: the texture upload
        ASSERT_TRUE(list);
        (*list)->barrier(m_texture, Rhi::ResourceState::Undefined, Rhi::ResourceState::CopyTarget);
        (*list)->copyBufferToTexture(m_upload, m_texture);
        (*list)->barrier(m_texture, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
        RenderGraph graph;
        const GraphResource color = graph.import(m_target->texture(), Rhi::ResourceState::Undefined, "Target");
        const Rhi::TextureHandle colorTexture = m_target->texture();
        graph.addPass({.name = "Clear",
                       .accesses = {{color, Rhi::ResourceState::ColorTarget}},
                       .record = [colorTexture](Rhi::IRhiCommandList& commands)
                       {
                           commands.beginRendering(Rhi::RenderTargets{
                               .color = colorTexture, .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 1.0F}});
                           commands.endRendering();
                       }});
        m_pass->beginFrame(rhi.frameSlot());
        m_pass->addPass(graph, rhi.frameSlot(), quads, color, colorTexture);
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

    /// @brief A pixel of the last draw: R, G, B, A.
    [[nodiscard]] std::array<std::uint8_t, 4> pixel(std::uint32_t x, std::uint32_t y) const
    {
        std::array<std::uint8_t, 4> value{};
        std::memcpy(value.data(), m_target->pixels().data() + (std::size_t{y} * c_size + x) * 4, 4);
        return value;
    }

    static constexpr UiBox c_screen{.x = 0.0F, .y = 0.0F, .width = 64.0F, .height = 64.0F};

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<UiPass> m_pass;
    Rhi::TextureHandle m_texture{};
    Rhi::BufferHandle m_upload{};
    std::unique_ptr<OffscreenTarget> m_target;
};

/// @brief Whether a pixel is close to a colour (each channel within 3 of 255 × the value).
void expectColor(const std::array<std::uint8_t, 4>& actual, float r, float g, float b, const char* what)
{
    EXPECT_NEAR(actual[0], r * 255.0F, 3.0F) << what;
    EXPECT_NEAR(actual[1], g * 255.0F, 3.0F) << what;
    EXPECT_NEAR(actual[2], b * 255.0F, 3.0F) << what;
}
} // namespace

// #286 T10: a solid quad, a half-transparent one over it, textured quads (tinted), text inside, outside and in the
//           outline band of its distance field, and a quad cut by its clip rectangle, in pixel coordinates (y down).
TEST_F(UiPassTest, DrawsTextAndImage)
{
    const Math::Color white{1.0F, 1.0F, 1.0F, 1.0F};
    std::vector<UiQuad> quads;
    quads.push_back({.box = {.x = 0.0F, .y = 0.0F, .width = 32.0F, .height = 32.0F},
                     .color = Math::Color{0.0F, 1.0F, 0.0F, 1.0F},
                     .clip = c_screen});
    quads.push_back({.box = {.x = 0.0F, .y = 0.0F, .width = 16.0F, .height = 16.0F},
                     .color = Math::Color{1.0F, 1.0F, 1.0F, 0.5F},
                     .clip = c_screen});
    quads.push_back(textured({.x = 32.0F, .y = 0.0F, .width = 16.0F, .height = 32.0F}, 0, UiQuadKind::Image, white));
    quads.push_back(textured({.x = 48.0F, .y = 0.0F, .width = 16.0F, .height = 32.0F}, 1, UiQuadKind::Image,
                             Math::Color{0.5F, 0.5F, 0.5F, 1.0F}));
    UiQuad inside = textured({.x = 0.0F, .y = 32.0F, .width = 16.0F, .height = 32.0F}, 2, UiQuadKind::Text, white);
    inside.distanceScale = 10.0F;
    quads.push_back(inside);
    UiQuad outside = textured({.x = 16.0F, .y = 32.0F, .width = 16.0F, .height = 32.0F}, 1, UiQuadKind::Text, white);
    outside.distanceScale = 10.0F;
    quads.push_back(outside);
    // 120 is 8 / 255 inside the edge's outside: with 255 / 8 pixels per unit that's one pixel out, so no fill, but
    // inside a 2-pixel outline.
    UiQuad outlined = textured({.x = 32.0F, .y = 32.0F, .width = 16.0F, .height = 32.0F}, 3, UiQuadKind::Text, white);
    outlined.distanceScale = 255.0F / 8.0F;
    outlined.outlineWidth = 2.0F;
    outlined.outlineColor = Math::Color{1.0F, 0.0F, 0.0F, 1.0F};
    quads.push_back(outlined);
    quads.push_back({.box = {.x = 48.0F, .y = 32.0F, .width = 16.0F, .height = 32.0F},
                     .color = white,
                     .clip = {.x = 48.0F, .y = 32.0F, .width = 8.0F, .height = 32.0F}});
    draw(quads);

    expectColor(pixel(24, 8), 0.0F, 1.0F, 0.0F, "solid green");
    expectColor(pixel(8, 8), 0.5F, 1.0F, 0.5F, "half white over green");
    expectColor(pixel(40, 16), 1.0F, 0.0F, 0.0F, "the red texel");
    expectColor(pixel(56, 16), 0.0F, 0.0F, 0.5F, "the blue texel, tinted half");
    expectColor(pixel(8, 48), 1.0F, 1.0F, 1.0F, "text: inside the letter");
    expectColor(pixel(24, 48), 0.0F, 0.0F, 0.0F, "text: outside");
    expectColor(pixel(40, 48), 1.0F, 0.0F, 0.0F, "text: in the outline");
    expectColor(pixel(50, 48), 1.0F, 1.0F, 1.0F, "inside the clip");
    expectColor(pixel(60, 48), 0.0F, 0.0F, 0.0F, "cut off by the clip");

    draw({}); // nothing to draw: the target is just cleared
    expectColor(pixel(24, 8), 0.0F, 0.0F, 0.0F, "cleared");
}

// #364 T11: effects on the screen: red, green and blue of a white box beside each other over what's already there; a
// bulge pulls the corners in; quads without effects, before and after, stay as they are.
TEST_F(UiPassTest, EffectsPerCanvas)
{
    const Math::Color white{1.0F, 1.0F, 1.0F, 1.0F};
    std::vector<UiQuad> quads;
    quads.push_back({.box = {.x = 0.0F, .y = 0.0F, .width = 64.0F, .height = 8.0F},
                     .color = Math::Color{0.0F, 1.0F, 0.0F, 1.0F},
                     .clip = c_screen});
    UiQuad box{.box = {.x = 20.0F, .y = 0.0F, .width = 24.0F, .height = 32.0F}, .color = white, .clip = c_screen};
    box.effect = {.page = {64.0F, 64.0F}, .split = 6.0F};
    quads.push_back(box);
    UiQuad image = textured({.x = 20.0F, .y = 40.0F, .width = 24.0F, .height = 24.0F}, 0, UiQuadKind::Image, white);
    image.effect = box.effect;
    quads.push_back(image);
    quads.push_back({.box = {.x = 0.0F, .y = 32.0F, .width = 8.0F, .height = 8.0F}, .color = white, .clip = c_screen});
    draw(quads);
    expectColor(pixel(10, 20), 0.0F, 0.0F, 0.0F, "left of it");
    expectColor(pixel(17, 20), 0.0F, 0.0F, 1.0F, "blue alone");
    expectColor(pixel(23, 20), 0.0F, 1.0F, 1.0F, "blue and green");
    expectColor(pixel(32, 20), 1.0F, 1.0F, 1.0F, "all three");
    expectColor(pixel(47, 20), 1.0F, 0.0F, 0.0F, "red alone");
    expectColor(pixel(17, 4), 0.0F, 1.0F, 1.0F, "blue over the green already there");
    expectColor(pixel(47, 4), 1.0F, 1.0F, 0.0F, "red over it");
    expectColor(pixel(17, 50), 0.0F, 0.0F, 0.0F, "a red picture has no blue");
    expectColor(pixel(47, 50), 1.0F, 0.0F, 0.0F, "its red is moved");
    expectColor(pixel(4, 36), 1.0F, 1.0F, 1.0F, "without effects");

    UiQuad bulge{.box = c_screen, .color = white, .clip = c_screen};
    bulge.effect = {.page = {64.0F, 64.0F}, .lens = 1.0F};
    draw({bulge});
    expectColor(pixel(32, 32), 1.0F, 1.0F, 1.0F, "the middle");
    expectColor(pixel(3, 3), 0.0F, 0.0F, 0.0F, "the corner");
    expectColor(pixel(3, 32), 0.0F, 0.0F, 0.0F, "the side");

    UiQuad sway{.box = {.x = 24.0F, .y = 0.0F, .width = 16.0F, .height = 64.0F}, .color = white, .clip = c_screen};
    sway.effect = {.page = {64.0F, 64.0F}, .wave = 8.0F, .waveNumber = 6.2831853F / 64.0F};
    draw({sway});
    expectColor(pixel(18, 16), 1.0F, 1.0F, 1.0F, "swayed left");
    expectColor(pixel(38, 16), 0.0F, 0.0F, 0.0F, "and away from the right");
    expectColor(pixel(45, 48), 1.0F, 1.0F, 1.0F, "further down the other way");
}
} // namespace Meow2::Renderer
