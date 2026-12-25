/// @file
/// @brief Tests for PerformanceOverlay without a GPU: its numbers, and what each mode draws.

#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Graphics/Renderer/PerformanceOverlay.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief The app's UI font, cooked small (quick).
Assets::FontData testFont()
{
    std::ifstream file{MEOW2_TEST_FONT, std::ios::binary};
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(chars.size());
    for (std::size_t i = 0; i < chars.size(); ++i)
    {
        bytes[i] = static_cast<std::byte>(chars[i]);
    }
    Result<Assets::FontData> font = Assets::cookFont(bytes, {.sdfSize = 24.0F, .spread = 4.0F}, "Barlow");
    return font ? std::move(*font) : Assets::FontData{};
}
} // namespace

TEST(PerformanceOverlay, ModesHaveNames)
{
    for (const OverlayMode mode : c_overlayModes)
    {
        EXPECT_EQ(overlayModeFromName(overlayModeName(mode)), mode);
    }
    EXPECT_FALSE(overlayModeFromName("everything"));
    EXPECT_EQ(nextOverlayMode(OverlayMode::Off), OverlayMode::Counter);
    EXPECT_EQ(nextOverlayMode(OverlayMode::Counter), OverlayMode::Full);
    EXPECT_EQ(nextOverlayMode(OverlayMode::Full), OverlayMode::Off);
}

// #320 T1: averages over a quarter of a second, the slowest 1 %, and each pass's share.
TEST(PerformanceOverlay, WorksOutTheFigures)
{
    PerformanceOverlay overlay;
    overlay.setMode(OverlayMode::Full);
    const std::array<Rhi::GpuPassTime, 4> passes{{{.name = "Small", .milliseconds = 1.0F, .depth = 0},
                                                  {.name = "Lighting", .milliseconds = 2.0F, .depth = 0},
                                                  {.name = "Part", .milliseconds = 1.5F, .depth = 1},
                                                  {.name = "Lighting", .milliseconds = 1.0F, .depth = 0}}};
    // 200 frames of 10 ms, two of them slow: exactly the slowest 1 %.
    for (int i = 0; i < 200; ++i)
    {
        const float time = i == 50 ? 40.0F : (i == 90 ? 60.0F : 10.0F);
        overlay.addFrame(
            {.frameMilliseconds = time, .cpuMilliseconds = 3.0F, .gpuMilliseconds = 4.0F, .passes = passes});
    }
    for (int i = 0; i < 25; ++i) // so the numbers change once more, whatever was summed before
    {
        overlay.addFrame(
            {.frameMilliseconds = 10.0F, .cpuMilliseconds = 3.0F, .gpuMilliseconds = 4.0F, .passes = passes});
    }
    const OverlayFigures& figures = overlay.figures();
    EXPECT_NEAR(figures.framesPerSecond, 100.0F, 0.01F);
    EXPECT_NEAR(figures.frameMilliseconds, 10.0F, 0.001F);
    EXPECT_NEAR(figures.slowMilliseconds, 50.0F, 0.001F) << "the average of 40 and 60";
    EXPECT_NEAR(figures.cpuMilliseconds, 3.0F, 0.001F);
    EXPECT_NEAR(figures.gpuMilliseconds, 4.0F, 0.001F);
    ASSERT_EQ(figures.passes.size(), 2U) << "parts of a pass aren't listed";
    EXPECT_EQ(figures.passes[0].name, "Lighting") << "the longest first";
    EXPECT_NEAR(figures.passes[0].milliseconds, 3.0F, 0.001F) << "drawn twice a frame: together";
    EXPECT_EQ(figures.passes[1].name, "Small");

    // Frames the GPU wasn't timed in don't pull its average down.
    for (int i = 0; i < 50; ++i)
    {
        const bool timed = i % 2 == 0;
        overlay.addFrame(
            {.frameMilliseconds = 10.0F,
             .cpuMilliseconds = 3.0F,
             .gpuMilliseconds = timed ? 4.0F : 0.0F,
             .passes = timed ? std::span<const Rhi::GpuPassTime>{passes} : std::span<const Rhi::GpuPassTime>{}});
    }
    EXPECT_NEAR(overlay.figures().gpuMilliseconds, 4.0F, 0.001F);

    overlay.setMode(OverlayMode::Counter);
    EXPECT_GT(overlay.figures().framesPerSecond, 0.0F) << "from one to the other it keeps counting";
    overlay.setMode(OverlayMode::Off);
    EXPECT_FLOAT_EQ(overlay.figures().framesPerSecond, 0.0F) << "off, it forgets";
}

// #320 T2: off draws nothing, the counter little, everything more; always inside the picture, however small.
TEST(PerformanceOverlay, DrawsItsModes)
{
    const Assets::FontData data = testFont();
    ASSERT_FALSE(data.glyphs.empty()) << "the test font didn't cook";
    const GameUi::UiFont font{.data = &data, .heapIndex = 7};
    PerformanceOverlay overlay;
    std::vector<GameUi::UiQuad> quads(1); // what's drawn before it stays
    overlay.build(font, 1280, 720, 1.0F, OverlayCorner::Left, quads);
    EXPECT_EQ(quads.size(), 1U) << "off";

    const auto drawn = [&](OverlayMode mode, std::uint32_t width, std::uint32_t height, float scale,
                           OverlayCorner corner = OverlayCorner::Right)
    {
        overlay.setMode(mode);
        for (int i = 0; i < 200; ++i)
        {
            overlay.addFrame({.frameMilliseconds = 16.0F});
        }
        std::vector<GameUi::UiQuad> out;
        overlay.build(font, width, height, scale, corner, out);
        for (const GameUi::UiQuad& quad : out)
        {
            EXPECT_GE(quad.box.x, 0.0F);
            EXPECT_GE(quad.box.y, 0.0F);
            EXPECT_LE(quad.box.x + quad.box.width, static_cast<float>(width));
            EXPECT_LE(quad.box.y + quad.box.height, static_cast<float>(height));
        }
        return out;
    };
    const std::vector<GameUi::UiQuad> counter = drawn(OverlayMode::Counter, 1280, 720, 1.0F);
    const std::vector<GameUi::UiQuad> full = drawn(OverlayMode::Full, 1280, 720, 1.0F);
    ASSERT_FALSE(counter.empty());
    EXPECT_GT(full.size(), counter.size() + 120) << "with a bar per frame in the graph";
    // The panel comes first, and everything else is inside it.
    for (const GameUi::UiQuad& quad : full)
    {
        EXPECT_GE(quad.box.x, full.front().box.x);
        EXPECT_LE(quad.box.y + quad.box.height, full.front().box.y + full.front().box.height);
    }
    const std::vector<GameUi::UiQuad> large = drawn(OverlayMode::Full, 1920, 1080, 1.5F);
    EXPECT_NEAR(large.front().box.width, full.front().box.width * 1.5F, 0.01F) << "at 150 % scaling";
    const std::vector<GameUi::UiQuad> left = drawn(OverlayMode::Full, 1280, 720, 1.0F, OverlayCorner::Left);
    EXPECT_LT(left.front().box.x, 20.0F);
    EXPECT_GT(full.front().box.x, 640.0F);
    const std::vector<GameUi::UiQuad> tiny = drawn(OverlayMode::Full, 120, 90, 2.0F);
    EXPECT_FALSE(tiny.empty());
}
} // namespace Meow2::Renderer
