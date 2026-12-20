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
        for (const Rhi::TextureHandle texture : m_made)
        {
            rhi.destroy(texture);
        }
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

    /// @brief Draws `sprites` as a debug view (MEOW2_DEBUG_VIEW_*), over the depth `depthClear` when given.
    void drawView(std::uint32_t view, const std::vector<SpriteQuad>& sprites, const SpriteLighting* lighting = nullptr,
                  std::optional<float> depthClear = std::nullopt)
    {
        m_view = view;
        draw(sprites, depthClear, 1.0F, lighting);
        m_view.reset();
    }

    /// @brief Draws the wireframe of `sprites`.
    void drawWire(const std::vector<SpriteQuad>& sprites)
    {
        m_wire = true;
        draw(sprites);
        m_wire = false;
    }

    /// @brief Clears the target to black (and the depth to `depthClear`, when tested), draws `sprites`, and reads it
    ///        back.
    void draw(const std::vector<SpriteQuad>& sprites, std::optional<float> depthClear = std::nullopt,
              float brightness = 1.0F, const SpriteLighting* lighting = nullptr)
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
        const SpritePassInputs inputs{.frameSlot = rhi.frameSlot(),
                                      .viewProjection = identity,
                                      .sprites = sprites,
                                      .color = color,
                                      .colorTexture = colorTexture,
                                      .depth = depthClear ? std::optional{depth} : std::nullopt,
                                      .depthTexture = depthTexture,
                                      .lighting = lighting};
        if (m_view)
        {
            pass.addDebugPass(graph, inputs, *m_view);
        }
        else if (m_wire)
        {
            pass.addWirePass(graph, inputs);
        }
        else
        {
            pass.addPass(graph, rhi.frameSlot(), identity, sprites, brightness, color, colorTexture, inputs.depth,
                         depthTexture, lighting);
        }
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

    /// @brief Makes a 2 × 1 texture of these RGBA texels.
    /// @return Its heap index.
    std::uint32_t texture(const std::array<std::uint8_t, 8>& texels)
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        const Rhi::TextureHandle made =
            rhi.createTexture({.width = 2, .height = 1, .format = Rhi::RhiFormat::Rgba8Unorm, .name = "Test"}).value();
        const Rhi::BufferHandle upload = rhi.createBuffer({.size = 8, .memory = Rhi::RhiMemory::Upload}).value();
        std::memcpy(rhi.mappedMemory(upload).data(), texels.data(), texels.size());
        Rhi::IRhiCommandList* list = rhi.beginFrame().value();
        list->barrier(made, Rhi::ResourceState::Undefined, Rhi::ResourceState::CopyTarget);
        list->copyBufferToTexture(upload, made);
        list->barrier(made, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
        EXPECT_TRUE(rhi.endFrame());
        rhi.destroy(upload);
        m_made.push_back(made);
        return rhi.bindlessIndex(made);
    }

    /// @brief A white sprite over the whole target that the lights draw.
    [[nodiscard]] SpriteQuad litQuad()
    {
        SpriteQuad made = quad(-1.0F, 1.0F, Math::Color{1.0F, 1.0F, 1.0F, 1.0F});
        if (m_white == 0)
        {
            m_white = texture({255, 255, 255, 255, 255, 255, 255, 255});
        }
        made.texture = m_white;
        made.surface.lit = true;
        return made;
    }

    /// @brief The red of the last draw at a place in the world (−1 to 1 both ways, Y up).
    [[nodiscard]] int at(float x, float y) const
    {
        const auto index = [](float from)
        {
            return static_cast<std::uint32_t>((from + 1.0F) * 0.5F * static_cast<float>(c_size));
        };
        return pixel(index(x), index(-y))[0];
    }

    std::optional<std::uint32_t> m_view; ///< Draw this debug view instead (drawView()).
    bool m_wire = false;                 ///< Draw the wireframe instead (drawWire()).
    std::uint32_t m_white = 0;           ///< litQuad()'s texture.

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
    std::vector<Rhi::TextureHandle> m_made; ///< texture()'s.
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

// #306: lit sprites show what ambient light and the lights that reach them, on their sorting layer, give; others
//       are drawn as they are.
TEST_F(SpritePassTest, LitByLightsAndAmbient)
{
    SpriteLighting lighting{.ambient = {0.25F, 0.25F, 0.25F, 1.0F}};
    lighting.lights = {{.position = {0.0F, 0.0F, 0.0F}, .color = {0.5F, 0.0F, 0.0F}, .range = 0.5F}};
    SpriteQuad sprite = litQuad();
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_NEAR(at(0.0F, 0.0F), 191, 2) << "ambient and the light's middle";
    EXPECT_NEAR(pixel(32, 32)[1], 64, 1) << "a red light";
    // That pixel's middle is at 0.2656, -0.0156, so 0.532 of the range: (1 - 0.532^2)^2 = 0.514 of the light.
    EXPECT_NEAR(at(0.25F, 0.0F), 64 + 66, 2) << "about half way out";
    EXPECT_NEAR(at(0.8F, 0.8F), 64, 1) << "out of reach: ambient only";

    draw({sprite}, std::nullopt, 1.0F, nullptr);
    EXPECT_EQ(at(0.8F, 0.8F), 255) << "no lighting (a 3D scene)";
    sprite.surface.lit = false;
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_EQ(at(0.8F, 0.8F), 255) << "not lit";

    sprite.surface.lit = true;
    lighting.lights.front().firstLayer = 1;
    lighting.lights.front().lastLayer = 3;
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_NEAR(at(0.0F, 0.0F), 64, 1) << "layer 0 isn't one of its";
    sprite.sortingLayer = 3;
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_NEAR(at(0.0F, 0.0F), 191, 2);

    lighting.lights = {{.kind = Light2DKind::Global, .color = {0.5F, 0.5F, 0.5F}}};
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_NEAR(at(-0.9F, 0.9F), 191, 2) << "a global light, everywhere";
}

// #306: the debug views say what a sprite is made of and what reaches it.
TEST_F(SpritePassTest, DebugViewsShowOneProperty)
{
    const Math::Color white{1.0F, 1.0F, 1.0F, 1.0F};
    // Overdraw: 1/16 a layer, see-through ones and those behind the depth too.
    const Math::Color clear{1.0F, 1.0F, 1.0F, 0.0F};
    drawView(MEOW2_DEBUG_VIEW_OVERDRAW, {quad(-1.0F, 1.0F, white), quad(0.0F, 1.0F, clear)});
    EXPECT_NEAR(pixel(10, 32)[0], 16, 1) << "one layer";
    EXPECT_NEAR(pixel(50, 32)[0], 32, 1) << "two";
    drawView(MEOW2_DEBUG_VIEW_OVERDRAW, {quad(-1.0F, 1.0F, white, 0.25F)}, nullptr, 0.5F);
    EXPECT_NEAR(pixel(10, 32)[0], 16, 1) << "hidden, and still drawn";

    // Base colour isn't lit; the light alone is; emission glows by itself.
    SpriteLighting lighting{.ambient = {0.25F, 0.25F, 0.25F, 1.0F}};
    lighting.lights = {{.position = {0.0F, 0.0F, 0.0F}, .color = {0.5F, 0.5F, 0.5F}, .range = 0.5F}};
    SpriteQuad sprite = litQuad();
    sprite.color = {0.5F, 1.0F, 1.0F, 1.0F};
    sprite.surface.emission = 0.25F;
    drawView(MEOW2_DEBUG_VIEW_BASE_COLOR, {sprite}, &lighting);
    EXPECT_NEAR(at(0.8F, 0.8F), 128, 1);
    drawView(MEOW2_DEBUG_VIEW_LIGHTING, {sprite}, &lighting);
    EXPECT_NEAR(at(0.8F, 0.8F), 64, 1) << "ambient, without the sprite's tint";
    EXPECT_NEAR(at(0.0F, 0.0F), 191, 2);
    drawView(MEOW2_DEBUG_VIEW_EMISSIVE, {sprite}, &lighting);
    EXPECT_NEAR(at(0.0F, 0.0F), 32, 1);

    // Lights per pixel: blue inside the light's range, dark grey outside it.
    drawView(MEOW2_DEBUG_VIEW_LIGHTS, {sprite}, &lighting);
    EXPECT_EQ(pixel(32, 32)[2], 255);
    EXPECT_NEAR(pixel(60, 4)[2], 38, 1);

    // Flat without a normal map: pale blue. Alpha is grey, whatever the colour.
    drawView(MEOW2_DEBUG_VIEW_SHADING_NORMAL, {sprite}, &lighting);
    EXPECT_NEAR(pixel(32, 32)[0], 128, 1);
    EXPECT_NEAR(pixel(32, 32)[1], 128, 1);
    EXPECT_EQ(pixel(32, 32)[2], 255);
    sprite.color.a = 0.5F;
    drawView(MEOW2_DEBUG_VIEW_ALPHA, {sprite}, &lighting);
    EXPECT_NEAR(pixel(32, 32)[0], 128, 1);

    // A colour per entity, and per texture.
    SpriteQuad left = quad(-1.0F, 0.0F, white);
    SpriteQuad right = quad(0.0F, 1.0F, white);
    left.entity = 1;
    right.entity = 2;
    drawView(MEOW2_DEBUG_VIEW_INSTANCES, {left, right});
    EXPECT_NE(pixel(10, 32), pixel(50, 32));
    drawView(MEOW2_DEBUG_VIEW_MATERIALS, {left, right});
    EXPECT_EQ(pixel(10, 32), pixel(50, 32)) << "the same texture";
    // UV: green grows downwards, red to the right. Its mip 0 is red.
    drawView(MEOW2_DEBUG_VIEW_UV, {quad(-1.0F, 1.0F, white)});
    EXPECT_GT(pixel(60, 4)[0], 220);
    EXPECT_LT(pixel(60, 4)[1], 30);
    EXPECT_GT(pixel(4, 60)[1], 220);
    drawView(MEOW2_DEBUG_VIEW_MIP_LEVEL, {quad(-1.0F, 1.0F, white)});
    EXPECT_EQ(pixel(32, 32)[0], 255);
    EXPECT_EQ(pixel(32, 32)[1], 0);
}

TEST_F(SpritePassTest, WireframeShowsEdgesOnly)
{
    drawWire({quad(-0.5F, 0.5F, Math::Color{1.0F, 1.0F, 1.0F, 1.0F})});
    int edges = 0;
    for (std::uint32_t x = 0; x < c_size; ++x)
    {
        edges += pixel(x, 20)[0] > 0 ? 1 : 0;
    }
    EXPECT_GE(edges, 2) << "its sides, and the diagonal between its triangles";
    EXPECT_LE(edges, 6) << "nothing filled";
    EXPECT_EQ(pixel(4, 20)[0], 0);
}

TEST_F(SpritePassTest, LitBySpots)
{
    SpriteLighting lighting{.ambient = {0.0F, 0.0F, 0.0F, 1.0F}};
    lighting.lights = {{.kind = Light2DKind::Spot,
                        .position = {0.0F, 0.0F, 0.0F},
                        .direction = {0.0F, 1.0F},
                        .range = 4.0F,
                        .innerAngle = 0.5F,
                        .outerAngle = 0.8F}};
    draw({litQuad()}, std::nullopt, 1.0F, &lighting);
    EXPECT_GT(at(0.0F, 0.5F), 200) << "where it points";
    EXPECT_EQ(at(0.0F, -0.5F), 0) << "behind it";
    EXPECT_EQ(at(0.8F, 0.1F), 0) << "beside it";
    const int edge = at(0.38F, 0.5F); // 0.65 radians: half way through the soft edge
    EXPECT_GT(edge, 60);
    EXPECT_LT(edge, 190);
}

TEST_F(SpritePassTest, LitWithSoftShadows)
{
    Occluder2D box;
    box.outlines = {{{0.0F, -0.1F}, {0.2F, -0.1F}, {0.2F, 0.1F}, {0.0F, 0.1F}}};
    finishOccluder(box);
    SpriteLighting lighting{.ambient = {0.0F, 0.0F, 0.0F, 1.0F}};
    lighting.occluders = {std::make_shared<const Occluder2D>(std::move(box))};
    lighting.lights = {{.position = {-0.5F, 0.0F, 0.0F}, .range = 10.0F, .castShadows = true}};
    draw({litQuad()}, std::nullopt, 1.0F, &lighting);
    EXPECT_GT(at(0.1F, 0.0F), 230) << "the box itself is lit";
    EXPECT_EQ(at(0.6F, 0.0F), 0) << "behind it";
    EXPECT_GT(at(0.6F, 0.6F), 230) << "beside its shadow";
    EXPECT_GT(at(-0.9F, 0.0F), 230) << "on the light's other side, where the circle of directions starts and ends";
    // Pixels neither lit nor dark down the right side: the soft edge's width.
    const auto soft = [this](float x)
    {
        int count = 0;
        for (std::uint32_t y = 0; y < c_size; ++y)
        {
            const int value = at(x, -1.0F + (static_cast<float>(y) + 0.5F) * 2.0F / static_cast<float>(c_size));
            count += value > 20 && value < 220 ? 1 : 0;
        }
        return count;
    };
    EXPECT_LE(soft(0.9F), 4) << "a point makes sharp edges";
    lighting.lights.front().size = 0.15F;
    draw({litQuad()}, std::nullopt, 1.0F, &lighting);
    EXPECT_GE(soft(0.9F), 8) << "a larger lamp soft ones";
    EXPECT_GT(soft(0.9F), soft(0.3F)) << "softer the farther from what blocks it";

    lighting.lights.front().castShadows = false;
    draw({litQuad()}, std::nullopt, 1.0F, &lighting);
    EXPECT_GT(at(0.6F, 0.0F), 230);
}

TEST_F(SpritePassTest, LitByItsNormalMap)
{
    SpriteLighting lighting{.ambient = {0.0F, 0.0F, 0.0F, 1.0F}};
    lighting.lights = {{.position = {-1.0F, 0.0F, 0.0F}, .color = {0.5F, 0.5F, 0.5F}, .range = 8.0F}};
    SpriteQuad sprite = litQuad();
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    const int plainLeft = at(-0.5F, 0.0F);
    const int plainRight = at(0.5F, 0.0F);

    sprite.surface.normalMap = texture({128, 128, 255, 255, 128, 128, 255, 255});
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_NEAR(at(0.5F, 0.0F), plainRight, 2) << "a flat map changes nothing";

    // The left half leans right, away from the light; the right half leans left, towards it.
    sprite.surface.normalMap = texture({230, 128, 200, 255, 25, 128, 200, 255});
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_LT(at(-0.5F, 0.0F), plainLeft - 10);
    EXPECT_GT(at(0.5F, 0.0F), plainRight + 10);
    std::swap(sprite.uv0.x, sprite.uv1.x);
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_LT(at(-0.5F, 0.0F), plainLeft - 10) << "flipped: the other half's texel, leaning the other way";
    EXPECT_GT(at(0.5F, 0.0F), plainRight + 10);

    // Leaning up, with the light above: green is up, also on a sprite turned upside down by its axes, not its UVs.
    sprite = litQuad();
    sprite.surface.normalMap = texture({128, 230, 200, 255, 128, 230, 200, 255});
    lighting.lights.front().position = {0.0F, 1.0F, 0.0F};
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    const int towards = at(0.0F, -0.5F);
    sprite.origin = {1.0F, 1.0F, 0.5F};
    sprite.axisX = {-2.0F, 0.0F, 0.0F};
    sprite.axisY = {0.0F, -2.0F, 0.0F};
    draw({sprite}, std::nullopt, 1.0F, &lighting);
    EXPECT_GT(towards, at(0.0F, -0.5F) + 20);
}

TEST_F(SpritePassTest, LitOrNotItGlows)
{
    const SpriteLighting dark{.ambient = {0.0F, 0.0F, 0.0F, 1.0F}};
    SpriteQuad sprite = litQuad();
    sprite.surface.emission = 0.5F;
    draw({sprite}, std::nullopt, 1.0F, &dark);
    EXPECT_NEAR(at(0.0F, 0.0F), 128, 2) << "its own texture";
    sprite.surface.emissionMap = texture({255, 255, 255, 255, 255, 255, 255, 0});
    draw({sprite}, std::nullopt, 1.0F, &dark);
    EXPECT_NEAR(at(-0.5F, 0.0F), 128, 2);
    EXPECT_EQ(at(0.5F, 0.0F), 0) << "see-through parts of the map don't";
}
} // namespace Meow2::Renderer
