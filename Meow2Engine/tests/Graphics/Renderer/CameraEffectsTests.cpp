/// @file
/// @brief Tests for colour grading and camera effects on a real GPU: made-up pictures, depths and motion vectors go in,
///        and the result is read back through the tone map (#339).

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Graphics/Renderer/CameraEffects.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Math/Packing.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 256; ///< Every picture is c_size × c_size, but for LargeCameraEffectsTest's.
constexpr float c_near = 0.1F;        ///< The camera's near plane.

/// @brief What a texture holds at a pixel.
using Painter = std::function<Math::Vec4(std::uint32_t x, std::uint32_t y)>;

/// @brief A grey, opaque texel.
Math::Vec4 grey(float value)
{
    return {value, value, value, 1.0F};
}

/// @brief Depth as the scene stores it (reversed, infinite) for a distance in metres.
Math::Vec4 depthOf(float metres)
{
    return grey(c_near / metres);
}

/// @brief A headless device, the effects, and the tone map to read them back through.
class CameraEffectsTest : public ::testing::Test
{
protected:
    /// @brief A texture filled by a test. Plain data.
    struct Input
    {
        Rhi::TextureHandle texture{};
        Rhi::BufferHandle upload{};
        Rhi::ResourceState state = Rhi::ResourceState::Undefined;
    };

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
        m_effects = std::make_unique<CameraEffects>(*m_render, *m_library,
                                                    shaderId("01a1b5e2-3c2b-8000-80a4-7b19d2e6c06c"), m_log);
        Rhi::IRhiDevice& rhi = m_render->device();
        for (Input& input : m_inputs)
        {
            Result<Rhi::TextureHandle> texture = rhi.createTexture(
                {.width = m_size, .height = m_size, .format = Rhi::RhiFormat::Rgba16Float, .renderTarget = true});
            Result<Rhi::BufferHandle> upload =
                rhi.createBuffer({.size = std::uint64_t{m_size} * m_size * 8, .memory = Rhi::RhiMemory::Upload});
            ASSERT_TRUE(texture && upload);
            input.texture = *texture;
            input.upload = *upload;
        }
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, m_size, m_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
        m_view.reprojection = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                               0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        m_view.nearPlane = c_near;
        m_view.seconds = 1.0F / 48.0F;
    }

    void TearDown() override
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        m_effects.reset();
        m_toneMap.reset();
        m_library.reset();
        for (const Input& input : m_inputs)
        {
            rhi.destroy(input.texture);
            rhi.destroy(input.upload);
        }
        m_target.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    static AssetId shaderId(std::string_view text)
    {
        return Uuid::parse(text).and_then([](const Uuid& u) { return AssetId::fromUuid(u); }).value();
    }

    /// @brief Draws one frame: the picture through the effects and the tone map, read back.
    /// @param picture  The scene's colours.
    /// @param settings The effects.
    /// @param depth    The scene's depth; 10 m everywhere without.
    /// @param motion   Its motion vectors; none without.
    /// @param glow     A glow to add; none without.
    void draw(const Painter& picture, const CameraEffectsSettings& settings, const Painter& depth = {},
              const Painter& motion = {}, const Painter& glow = {})
    {
        Rhi::IRhiDevice& rhi = m_render->device();
        const std::array<Painter, 4> painters{
            picture, depth ? depth : [](std::uint32_t, std::uint32_t) { return depthOf(10.0F); }, motion, glow};
        Result<Rhi::IRhiCommandList*> list = rhi.beginFrame();
        ASSERT_TRUE(list);
        RenderGraph graph;
        std::array<GraphResource, 4> resources{};
        for (std::size_t i = 0; i < painters.size(); ++i)
        {
            if (!painters[i])
            {
                continue;
            }
            Input& input = m_inputs[i];
            std::vector<std::uint16_t> texels;
            texels.reserve(std::size_t{m_size} * m_size * 4);
            for (std::uint32_t y = 0; y < m_size; ++y)
            {
                for (std::uint32_t x = 0; x < m_size; ++x)
                {
                    const Math::Vec4 texel = painters[i](x, y);
                    texels.insert(texels.end(), {Math::toHalf(texel.x), Math::toHalf(texel.y), Math::toHalf(texel.z),
                                                 Math::toHalf(texel.w)});
                }
            }
            std::memcpy(rhi.mappedMemory(input.upload).data(), texels.data(), texels.size() * sizeof(std::uint16_t));
            (*list)->barrier(input.texture, input.state, Rhi::ResourceState::CopyTarget);
            (*list)->copyBufferToTexture(input.upload, input.texture);
            (*list)->barrier(input.texture, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::ShaderRead);
            input.state = Rhi::ResourceState::ShaderRead;
            resources[i] = graph.import(input.texture, Rhi::ResourceState::ShaderRead, "Input");
        }
        const GraphResource output = graph.import(m_target->texture(), Rhi::ResourceState::Undefined, "Target");
        CameraEffectsView view = m_view;
        view.depth = resources[1];
        view.depthTexture = m_inputs[1].texture;
        if (motion)
        {
            view.motion = resources[2];
            view.motionTexture = m_inputs[2].texture;
        }
        std::optional<BloomInput> bloom;
        if (glow)
        {
            bloom = BloomInput{.glow = resources[3], .texture = m_inputs[3].texture, .intensity = 1.0F};
        }
        const CameraPicture before{
            .resource = resources[0], .texture = m_inputs[0].texture, .width = m_size, .height = m_size};
        CameraPicture after = m_effects->addCamera(graph, rhi.frameSlot(), before, settings, view);
        after = m_effects->addLook(graph, rhi.frameSlot(), after, settings, bloom);
        m_changed = after.texture != before.texture;
        m_glowLeft = bloom.has_value();
        m_toneMap->addPass(graph, after.resource, after.texture, output, m_target->texture(), rhi, bloom);
        graph.compile();
        m_effects->endFrame(graph);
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

    /// @brief One channel (0 red, 1 green, 2 blue) of a pixel in the last picture.
    [[nodiscard]] int channel(std::uint32_t x, std::uint32_t y, std::size_t index) const
    {
        return std::to_integer<int>(std::as_bytes(m_target->pixels())[(std::size_t{y} * m_size + x) * 4 + index]);
    }
    /// @brief A pixel's red.
    [[nodiscard]] int red(std::uint32_t x, std::uint32_t y) const
    {
        return channel(x, y, 0);
    }
    /// @brief A pixel's blue.
    [[nodiscard]] int blue(std::uint32_t x, std::uint32_t y) const
    {
        return channel(x, y, 2);
    }

    std::uint32_t m_size = c_size; ///< The pictures' side; change it before SetUp().
    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<ToneMapPass> m_toneMap;
    std::unique_ptr<CameraEffects> m_effects;
    std::unique_ptr<OffscreenTarget> m_target;
    std::array<Input, 4> m_inputs{}; ///< Picture, depth, motion, glow.
    CameraEffectsView m_view{};      ///< What draw() passes, but for the textures.
    bool m_changed = false;          ///< The last picture went through the effects.
    bool m_glowLeft = false;         ///< The last glow was left to the tone map.
};

/// @brief The same with large pictures, where a blur's samples lie farther apart.
class LargeCameraEffectsTest : public CameraEffectsTest
{
protected:
    LargeCameraEffectsTest()
    {
        m_size = 1024;
    }
};
} // namespace

TEST_F(CameraEffectsTest, Grading)
{
    constexpr std::uint32_t c_middle = c_size / 2;
    // Bands: dark, middle grey, bright, and a red one.
    const Painter bands = [](std::uint32_t x, std::uint32_t) -> Math::Vec4
    {
        const std::array<Math::Vec4, 4> colors{grey(0.06F), grey(0.18F), grey(2.0F), {0.5F, 0.05F, 0.05F, 1.0F}};
        return colors.at(x / (c_size / 4));
    };
    constexpr std::uint32_t c_dark = c_size / 8;
    constexpr std::uint32_t c_grey = c_size * 3 / 8;
    constexpr std::uint32_t c_bright = c_size * 5 / 8;
    constexpr std::uint32_t c_red = c_size * 7 / 8;
    draw(bands, {});
    EXPECT_FALSE(m_changed) << "nothing to do, no passes";
    const std::array<int, 4> plain{red(c_dark, c_middle), red(c_grey, c_middle), red(c_bright, c_middle),
                                   red(c_red, c_middle)};

    draw(bands, {.grading = GradingSettings{.saturation = 0.0F}});
    EXPECT_TRUE(m_changed);
    EXPECT_NEAR(red(c_red, c_middle), blue(c_red, c_middle), 1) << "black and white";
    EXPECT_NEAR(red(c_grey, c_middle), plain[1], 1) << "greys stay";

    draw(bands, {.grading = GradingSettings{.contrast = 1.5F}});
    EXPECT_LT(red(c_dark, c_middle), plain[0]);
    EXPECT_NEAR(red(c_grey, c_middle), plain[1], 1) << "around middle grey";
    EXPECT_GT(red(c_bright, c_middle), plain[2]);

    draw(bands, {.grading = GradingSettings{.temperature = 1.0F}});
    EXPECT_GT(red(c_grey, c_middle), blue(c_grey, c_middle) + 10) << "warm";
    draw(bands, {.grading = GradingSettings{.temperature = -1.0F}});
    EXPECT_LT(red(c_grey, c_middle), blue(c_grey, c_middle) - 10) << "cold";
    draw(bands, {.grading = GradingSettings{.tint = 1.0F}});
    EXPECT_GT(red(c_grey, c_middle), channel(c_grey, c_middle, 1) + 5) << "magenta";

    // Teal shadows and orange highlights: each reaches only its own band.
    draw(bands, {.grading = GradingSettings{.shadows = {0.2F, 1.0F, 1.0F, 1.0F}}});
    EXPECT_LT(red(c_dark, c_middle), blue(c_dark, c_middle));
    EXPECT_NEAR(red(c_bright, c_middle), blue(c_bright, c_middle), 1);
    draw(bands, {.grading = GradingSettings{.highlights = {1.0F, 0.6F, 0.2F, 1.0F}}});
    EXPECT_GT(red(c_bright, c_middle), blue(c_bright, c_middle) + 10);
    EXPECT_NEAR(red(c_dark, c_middle), blue(c_dark, c_middle), 1);

    // A broken pixel turns black instead of breaking what reads the picture next.
    draw([](std::uint32_t, std::uint32_t) { return grey(std::nanf("")); },
         {.grading = GradingSettings{.contrast = 1.5F}});
    EXPECT_LT(red(c_middle, c_middle), 3);
}

TEST_F(CameraEffectsTest, VignetteGrainFringing)
{
    constexpr std::uint32_t c_middle = c_size / 2;
    const Painter flat = [](std::uint32_t, std::uint32_t)
    {
        return grey(0.18F);
    };
    draw(flat, {});
    const int plain = red(c_middle, c_middle);

    draw(flat, {.lens = LensSettings{.vignette = 1.0F}});
    EXPECT_NEAR(red(c_middle, c_middle), plain, 1) << "the middle stays";
    EXPECT_LT(red(0, 0), 5) << "black corners";
    EXPECT_NEAR(red(0, 0), red(c_size - 1, c_size - 1), 1);
    EXPECT_GT(red(0, c_middle), red(0, 0)) << "edges are nearer than corners";

    draw(flat, {.lens = LensSettings{.grain = 1.0F}});
    int sum = 0;
    int different = 0;
    std::vector<int> first;
    for (std::uint32_t x = 0; x < c_size; ++x)
    {
        first.push_back(red(x, c_middle));
        sum += first.back();
        different += first.back() != plain ? 1 : 0;
    }
    EXPECT_GT(different, static_cast<int>(c_size / 2));
    EXPECT_NEAR(sum / static_cast<int>(c_size), plain, 6) << "as bright on average";
    draw(flat, {.lens = LensSettings{.grain = 1.0F}});
    int moved = 0;
    for (std::uint32_t x = 0; x < c_size; ++x)
    {
        moved += red(x, c_middle) != first[x] ? 1 : 0;
    }
    EXPECT_GT(moved, static_cast<int>(c_size / 2)) << "another pattern each frame";

    // A white edge near the corner gets a coloured rim, one in the middle doesn't.
    const Painter edges = [](std::uint32_t x, std::uint32_t)
    {
        return grey(x > 240 || (x > 128 && x < 180) ? 1.0F : 0.0F);
    };
    draw(edges, {.lens = LensSettings{.fringing = 1.0F}});
    int rim = 0;
    for (std::uint32_t x = 230; x < 250; ++x)
    {
        rim = std::max(rim, std::abs(red(x, 8) - blue(x, 8)));
    }
    EXPECT_GT(rim, 60);
    EXPECT_NEAR(red(129, c_middle), blue(129, c_middle), 2);
    EXPECT_NEAR(red(128, c_middle), blue(128, c_middle), 2);
}

// The glow is light, so it's graded with the picture instead of added on top by the tone map.
TEST_F(CameraEffectsTest, GradesTheGlowToo)
{
    const Painter flat = [](std::uint32_t, std::uint32_t)
    {
        return grey(0.1F);
    };
    const Painter glow = [](std::uint32_t, std::uint32_t) -> Math::Vec4
    {
        return {0.5F, 0.0F, 0.0F, 1.0F};
    };
    draw(flat, {}, {}, {}, glow);
    EXPECT_TRUE(m_glowLeft);
    EXPECT_GT(red(100, 100), blue(100, 100) + 20);
    draw(flat, {.grading = GradingSettings{.saturation = 0.0F}}, {}, {}, glow);
    EXPECT_FALSE(m_glowLeft);
    EXPECT_NEAR(red(100, 100), blue(100, 100), 1);
}

TEST_F(CameraEffectsTest, DepthOfField)
{
    // Stripes four pixels wide: near ones in the top half, far ones in the bottom half.
    const Painter stripes = [](std::uint32_t x, std::uint32_t)
    {
        return grey((x / 4) % 2 == 0 ? 0.5F : 0.0F);
    };
    const Painter depth = [](std::uint32_t, std::uint32_t y)
    {
        return depthOf(y < c_size / 2 ? 2.0F : 200.0F);
    };
    constexpr std::uint32_t c_top = c_size / 4;
    constexpr std::uint32_t c_bottom = c_size * 3 / 4;
    const auto contrast = [this](std::uint32_t y)
    {
        return red(c_size / 2 + 2, y) - red(c_size / 2 + 6, y);
    };
    draw(stripes, {}, depth);
    const int sharp = contrast(c_top);
    EXPECT_GT(sharp, 100);

    draw(stripes, {.focus = FocusSettings{.distance = 2.0F, .range = 0.5F, .blur = 4.0F}}, depth);
    EXPECT_TRUE(m_changed);
    EXPECT_EQ(contrast(c_top), sharp) << "in focus";
    EXPECT_LT(std::abs(contrast(c_bottom)), sharp / 4) << "far behind it";

    draw(stripes, {.focus = FocusSettings{.distance = 200.0F, .range = 0.5F, .blur = 4.0F}}, depth);
    EXPECT_LT(std::abs(contrast(c_top)), sharp / 4) << "in front of it";
    EXPECT_GT(contrast(c_bottom), sharp * 9 / 10);

    // A wide enough zone holds both.
    draw(stripes, {.focus = FocusSettings{.distance = 100.0F, .range = 300.0F, .blur = 4.0F}}, depth);
    EXPECT_EQ(contrast(c_top), sharp);
    EXPECT_EQ(contrast(c_bottom), sharp);

    // Something sharp and bright doesn't bleed into the blur behind it.
    const Painter lamp = [](std::uint32_t, std::uint32_t y)
    {
        return grey(y < c_size / 2 ? 4.0F : 0.0F);
    };
    draw(lamp, {.focus = FocusSettings{.distance = 2.0F, .range = 0.5F, .blur = 4.0F}}, depth);
    EXPECT_LT(red(c_size / 2, c_size / 2 + 6), 30);

    // As bright as before, whichever layer it's in.
    const Painter flat = [](std::uint32_t, std::uint32_t)
    {
        return grey(0.18F);
    };
    draw(flat, {}, depth);
    const int plain = red(100, c_top);
    draw(flat, {.focus = FocusSettings{.distance = 20.0F, .range = 0.5F, .blur = 4.0F}}, depth);
    for (const std::uint32_t y : {c_top, c_size / 2 - 2, c_size / 2 + 2, c_bottom})
    {
        EXPECT_NEAR(red(100, y), plain, 3) << y;
    }

    m_view.perspective = false;
    draw(stripes, {.focus = FocusSettings{.distance = 2.0F, .range = 0.5F, .blur = 4.0F}}, depth);
    EXPECT_FALSE(m_changed) << "an orthographic camera has none";
}

// A slightly blurred thing in front stays opaque: a bright background beside it doesn't shine through.
TEST_F(LargeCameraEffectsTest, SlightBlurInFrontStaysOpaque)
{
    const Painter colors = [](std::uint32_t x, std::uint32_t)
    {
        return grey(x < 512 ? 4.0F : 0.02F);
    };
    const Painter depth = [](std::uint32_t x, std::uint32_t)
    {
        return depthOf(x < 512 ? 50.0F : 2.0F);
    };
    draw(colors, {}, depth);
    const int plain = red(540, 512);
    // From a disc of a pixel to one that's as wide as they get.
    for (const float distance : {2.05F, 2.1F, 2.2F, 2.4F, 3.0F, 6.0F})
    {
        draw(colors, {.focus = FocusSettings{.distance = distance, .range = 0.0F, .blur = 4.0F}}, depth);
        for (std::uint32_t x = 580; x < 1000; x += 10)
        {
            ASSERT_NEAR(red(x, 512), plain, 4) << "focus " << distance << " m, x " << x;
        }
    }
}

// A thin bright line far away becomes one wide smooth band, not a row of copies.
TEST_F(LargeCameraEffectsTest, ThinLinesBlurSmoothly)
{
    const Painter line = [](std::uint32_t x, std::uint32_t)
    {
        return grey(x >= 510 && x < 514 ? 8.0F : 0.0F);
    };
    const Painter depth = [](std::uint32_t, std::uint32_t)
    {
        return depthOf(500.0F);
    };
    for (const float blur : {1.0F, 2.0F, 4.0F})
    {
        draw(line, {.focus = FocusSettings{.distance = 2.0F, .range = 0.5F, .blur = blur}}, depth);
        const std::uint32_t radius = static_cast<std::uint32_t>(blur * 10.24F);
        // From the middle outwards it only gets darker, but for a little unevenness.
        int darkest = 255;
        int rise = 0;
        for (std::uint32_t x = 512; x < 512 + radius; ++x)
        {
            darkest = std::min(darkest, red(x, 512));
            rise = std::max(rise, red(x, 512) - darkest);
        }
        EXPECT_GT(red(512, 512), 20) << blur;
        EXPECT_LE(rise, red(512, 512) / 6) << "blur " << blur;
    }
}

TEST_F(CameraEffectsTest, MotionBlur)
{
    constexpr std::uint32_t c_middle = c_size / 2;
    const auto inSquare = [](std::uint32_t x, std::uint32_t y)
    {
        return x >= 118 && x < 138 && y >= 118 && y < 138;
    };
    const Painter square = [&](std::uint32_t x, std::uint32_t y)
    {
        return grey(inSquare(x, y) ? 1.0F : 0.0F);
    };
    const Painter depth = [&](std::uint32_t x, std::uint32_t y)
    {
        return depthOf(inSquare(x, y) ? 5.0F : 50.0F);
    };
    const auto moving = [&](float clip) -> Painter
    {
        return [&inSquare, clip](std::uint32_t x, std::uint32_t y) -> Math::Vec4
        {
            return {inSquare(x, y) ? clip : 0.0F, 0.0F, 0.0F, 0.0F};
        };
    };
    const CameraEffectsSettings blur{.motionBlur = 1.0F};

    draw(square, blur, depth, moving(0.0F));
    EXPECT_EQ(red(116, c_middle), 0) << "nothing moves";
    const int full = red(c_middle, c_middle);

    // 0.1 of clip space is 12.8 pixels: half of it to each side.
    draw(square, blur, depth, moving(0.1F));
    const int beside = red(115, c_middle);
    EXPECT_GT(beside, 20) << "smears along its path, over the background";
    EXPECT_GT(red(140, c_middle), 20) << "to both sides";
    EXPECT_LT(red(119, c_middle), full) << "and lets the background through at its edge";
    EXPECT_EQ(red(108, c_middle), 0) << "but not farther";
    EXPECT_EQ(red(c_middle, 115), 0) << "nor across it";
    EXPECT_NEAR(red(c_middle, c_middle), full, 2);

    // Half the way in half the time is the same speed, so the same smear.
    m_view.seconds = 1.0F / 96.0F;
    draw(square, blur, depth, moving(0.05F));
    EXPECT_NEAR(red(115, c_middle), beside, 3);
    m_view.seconds = 1.0F / 48.0F;

    // The sky has no motion vectors: it follows the camera's turn, as does everything in forward shading.
    m_view.reprojection._41 = -0.1F;
    draw(square, blur, [](std::uint32_t, std::uint32_t) { return grey(0.0F); });
    EXPECT_GT(red(115, c_middle), 20);
    EXPECT_EQ(red(c_middle, 115), 0);
}
} // namespace Meow2::Renderer
