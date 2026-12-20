/// @file
/// @brief Tests for Bounce2D on a real GPU: glowing sprites and lit walls light what's around them, and solids block it
///        (#308).

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Graphics/Renderer/Bounce2D.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/SpritePass.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 256; ///< The target is c_size × c_size.
constexpr float c_view = 10.0F;       ///< It shows −10 to 10 of the world, both ways.

/// @brief A headless device, a sprite pass and its bounced light, and a white texture.
class Bounce2DTest : public ::testing::Test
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
        m_pass = std::make_unique<SpritePass>(*m_render, *m_library, shaderId("01a1b5e2-3c20-8000-80a4-7b19d2e6c061"),
                                              OffscreenTarget::format(), Rhi::RhiFormat::Unknown, m_log);
        m_bounce =
            std::make_unique<Bounce2D>(*m_render, *m_library, shaderId("01a1b5e2-3c25-8000-80a4-7b19d2e6c066"), m_log);
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
        Result<Rhi::TextureHandle> white =
            rhi.createTexture({.width = 1, .height = 1, .format = Rhi::RhiFormat::Rgba8Unorm, .name = "White"});
        ASSERT_TRUE(white);
        m_white = *white;
        Result<Rhi::BufferHandle> upload = rhi.createBuffer({.size = 4, .memory = Rhi::RhiMemory::Upload});
        ASSERT_TRUE(upload);
        constexpr std::array<std::uint8_t, 4> c_texel{255, 255, 255, 255};
        std::memcpy(rhi.mappedMemory(*upload).data(), c_texel.data(), c_texel.size());
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame();
        ASSERT_TRUE(list);
        (*list)->barrier(m_white, Rhi::ResourceState::Undefined, Rhi::ResourceState::CopyTarget);
        (*list)->copyBufferToTexture(*upload, m_white);
        (*list)->barrier(m_white, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
        ASSERT_TRUE(rhi.endFrame());
        rhi.destroy(*upload);
    }

    void TearDown() override
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        m_bounce.reset();
        m_pass.reset();
        m_library.reset();
        rhi.destroy(m_white);
        m_target.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    static AssetId shaderId(std::string_view text)
    {
        return Uuid::parse(text).and_then([](const Uuid& u) { return AssetId::fromUuid(u); }).value();
    }

    /// @brief A lit sprite of one colour over a box of the world.
    [[nodiscard]] SpriteQuad box(float left, float bottom, float right, float top, Math::Color color,
                                 float emission = 0.0F) const
    {
        return SpriteQuad{.origin = {left, bottom, 0.0F},
                          .axisX = {right - left, 0.0F, 0.0F},
                          .axisY = {0.0F, top - bottom, 0.0F},
                          .uv0 = {0.0F, 1.0F},
                          .uv1 = {1.0F, 0.0F},
                          .color = color,
                          .texture = m_render->device().bindlessIndex(m_white),
                          .surface = {.lit = true, .emission = emission}};
    }

    static std::shared_ptr<const Occluder2D> solid(float left, float bottom, float right, float top)
    {
        Occluder2D made;
        made.outlines = {{{left, bottom}, {right, bottom}, {right, top}, {left, top}}};
        finishOccluder(made);
        return std::make_shared<const Occluder2D>(std::move(made));
    }

    /// @brief Draws sprites with their lighting and reads the picture back.
    void draw(const std::vector<SpriteQuad>& sprites, const SpriteLighting& lighting,
              std::optional<std::uint32_t> debugView = std::nullopt)
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        ASSERT_TRUE(rhi.beginFrame());
        RenderGraph graph;
        const Rhi::TextureHandle texture = m_target->texture();
        const GraphResource color = graph.import(texture, Rhi::ResourceState::Undefined, "Target");
        graph.addPass({.name = "Clear",
                       .accesses = {{color, Rhi::ResourceState::ColorTarget}},
                       .record = [texture](Rhi::IRhiCommandList& list)
                       {
                           list.beginRendering(
                               Rhi::RenderTargets{.color = texture, .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 1.0F}});
                           list.endRendering();
                       }});
        const float scale = 1.0F / c_view;
        const Math::Mat4 camera{scale, 0.0F, 0.0F, 0.0F, 0.0F, scale, 0.0F, 0.0F,
                                0.0F,  0.0F, 0.1F, 0.0F, 0.0F, 0.0F,  0.5F, 1.0F};
        m_pass->beginFrame(rhi.frameSlot());
        const std::optional<Bounce2DArea> area = bounce2DArea(camera, c_size, c_size);
        ASSERT_TRUE(area);
        const std::optional<BouncedLight2D> bounced =
            m_bounce->addPasses(graph, *m_pass, rhi.frameSlot(), *area, sprites, lighting);
        EXPECT_EQ(bounced.has_value(), lighting.bounce > 0.0F);
        const SpritePassInputs inputs{.frameSlot = rhi.frameSlot(),
                                      .viewProjection = camera,
                                      .sprites = sprites,
                                      .color = color,
                                      .colorTexture = texture,
                                      .lighting = &lighting,
                                      .bounced = bounced};
        if (debugView)
        {
            m_pass->addDebugPass(graph, inputs, *debugView);
        }
        else
        {
            m_pass->addPass(graph, inputs, 1.0F);
        }
        graph.compile();
        Jobs::JobSystem jobs{{.threadCount = 1}, m_log}; // one recording thread: the device was made with one
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(rhi, jobs);
        ASSERT_TRUE(lists) << lists.error().message;
        Result<Rhi::IRhiCommandList*> tail = rhi.commandList(0);
        ASSERT_TRUE(tail);
        (*tail)->barrier(texture, Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        m_target->copyToCpu(**tail);
        lists->push_back(*tail);
        ASSERT_TRUE(rhi.endFrame(*lists));
        rhi.waitIdle();
    }

    /// @brief The last picture at a place in the world: red, green and blue.
    [[nodiscard]] std::array<int, 3> at(float x, float y) const
    {
        const auto index = [](float from)
        {
            return static_cast<std::uint32_t>((from / c_view + 1.0F) * 0.5F * static_cast<float>(c_size));
        };
        const std::size_t pixel = (std::size_t{index(-y)} * c_size + index(x)) * 4;
        const auto bytes = std::as_bytes(m_target->pixels());
        return {std::to_integer<int>(bytes[pixel]), std::to_integer<int>(bytes[pixel + 1]),
                std::to_integer<int>(bytes[pixel + 2])};
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<SpritePass> m_pass;
    std::unique_ptr<Bounce2D> m_bounce;
    std::unique_ptr<OffscreenTarget> m_target;
    Rhi::TextureHandle m_white{};
};

constexpr Math::Color c_white{1.0F, 1.0F, 1.0F, 1.0F};
constexpr Math::Color c_dark{0.0F, 0.0F, 0.0F, 1.0F};
} // namespace

TEST_F(Bounce2DTest, AGlowLightsItsSurroundingsAlikeAllRound)
{
    const std::vector<SpriteQuad> sprites{box(-10.0F, -10.0F, 10.0F, 10.0F, c_white),
                                          box(-1.0F, -1.0F, 1.0F, 1.0F, c_white, 4.0F)};
    SpriteLighting lighting{.ambient = c_dark};
    draw(sprites, lighting);
    EXPECT_EQ(at(3.0F, 0.0F)[0], 0) << "off: it glows, and lights nothing";

    lighting.bounce = 1.0F;
    draw(sprites, lighting);
    const int near = at(2.5F, 0.0F)[0];
    const int middle = at(5.0F, 0.0F)[0];
    const int far = at(9.0F, 0.0F)[0];
    EXPECT_GT(near, middle);
    EXPECT_GT(middle, far);
    EXPECT_GT(far, 5) << "all the way";
    // At 5 units a square of 2 fills about 1/15 of the way round, and it glows 4 times as bright as white.
    EXPECT_NEAR(middle, 69, 16);
    for (const auto& [x, y] : {std::pair{-5.0F, 0.0F}, std::pair{0.0F, 5.0F}, std::pair{0.0F, -5.0F}})
    {
        EXPECT_NEAR(at(x, y)[0], middle, 6) << x << ", " << y;
    }
    draw(sprites, lighting);
    EXPECT_EQ(at(5.0F, 0.0F)[0], middle) << "the next frame, the same";
    lighting.bounce = 0.5F;
    draw(sprites, lighting);
    EXPECT_NEAR(at(5.0F, 0.0F)[0], middle / 2, 2);
}

TEST_F(Bounce2DTest, SolidsBlockItAndShowItOnTheirNearSide)
{
    const std::vector<SpriteQuad> sprites{box(-10.0F, -10.0F, 10.0F, 10.0F, c_white),
                                          box(-6.0F, -1.0F, -4.0F, 1.0F, c_white, 4.0F)};
    SpriteLighting lighting{.ambient = c_dark};
    lighting.bounce = 1.0F;
    draw(sprites, lighting);
    const int open = at(6.0F, 0.0F)[0];
    EXPECT_GT(open, 10);

    lighting.occluders = {solid(0.0F, -12.5F, 3.0F, 12.5F)};
    draw(sprites, lighting);
    EXPECT_EQ(at(6.0F, 0.0F)[0], 0) << "behind a wall across the whole map";
    EXPECT_GT(at(0.3F, 0.0F)[0], 20) << "the wall's near side is lit";
    EXPECT_LT(at(1.0F, 0.0F)[0], at(0.3F, 0.0F)[0] / 3) << "only its rim";
    EXPECT_LE(at(1.5F, 0.0F)[0], 3) << "not through to its middle";

    lighting.occluders = {solid(0.0F, -12.5F, 0.02F, 12.5F)};
    draw(sprites, lighting);
    EXPECT_LE(at(6.0F, 0.0F)[0], 1) << "a wall thinner than a texel";
    for (const float beside : {0.45F, 0.6F, 0.8F, 1.0F, 1.5F})
    {
        EXPECT_LE(at(beside, 0.0F)[0], 2) << "right behind it, at " << beside;
        EXPECT_LE(at(beside, 5.0F)[0], 2) << "and further along, at " << beside;
    }
    EXPECT_GT(at(-0.6F, 0.0F)[0], 20) << "its near side is still lit";

    lighting.occluders = {solid(0.0F, -12.5F, 3.0F, 0.0F)};
    draw(sprites, lighting);
    EXPECT_GT(at(6.0F, 6.0F)[0], at(6.0F, -6.0F)[0] * 2) << "round the end of a wall, less and less";
}

TEST_F(Bounce2DTest, LitWallsPassOnTheirColour)
{
    // A lamp shines right onto a red wall; a black screen hides the lamp from the upper left.
    const std::vector<SpriteQuad> sprites{box(-10.0F, -10.0F, 10.0F, 10.0F, c_white),
                                          box(-8.0F, -2.0F, 2.0F, -1.0F, c_dark),
                                          box(6.0F, -10.0F, 8.0F, 10.0F, Math::Color{1.0F, 0.0F, 0.0F, 1.0F})};
    SpriteLighting lighting{.ambient = c_dark};
    lighting.lights = {
        {.position = {0.0F, -5.0F, 0.0F}, .color = {3.0F, 3.0F, 3.0F}, .range = 14.0F, .castShadows = true}};
    lighting.occluders = {solid(6.0F, -12.5F, 8.0F, 12.5F), solid(-8.0F, -2.0F, 2.0F, -1.0F)};
    draw(sprites, lighting);
    EXPECT_EQ(at(-3.0F, 2.0F)[0], 0) << "in the screen's shadow";

    lighting.bounce = 1.0F;
    draw(sprites, lighting);
    const std::array<int, 3> shadow = at(-3.0F, 2.0F);
    EXPECT_GT(shadow[0], 15) << "lit by the wall";
    EXPECT_GT(shadow[0], shadow[1] * 4) << "red, as the wall is";
    EXPECT_EQ(at(9.0F, -5.0F)[0], 0) << "not through the wall, whose far side the lamp would show as lit";

    // The debug view: that light alone, without the lamp's.
    draw(sprites, lighting, MEOW2_DEBUG_VIEW_BOUNCED);
    EXPECT_NEAR(at(-3.0F, 2.0F)[0], shadow[0], 2);
    EXPECT_LT(at(0.0F, -5.0F)[1], 5) << "where the lamp is: nothing white to bounce off";
}
} // namespace Meow2::Renderer
