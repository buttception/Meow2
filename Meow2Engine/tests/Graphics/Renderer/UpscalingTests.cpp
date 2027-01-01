/// @file
/// @brief Tests for the upscaling arithmetic: sizes, jitter, texture sharpness and names (#323), and the names
///        of the anti-aliasing settings (#376). No GPU.

#include <Meow2/Graphics/Renderer/AntiAliasing.h>
#include <Meow2/Graphics/Renderer/Upscaling.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::array c_qualities{UpscalingQuality::Native, UpscalingQuality::Quality, UpscalingQuality::Balanced,
                                 UpscalingQuality::Performance, UpscalingQuality::UltraPerformance};
} // namespace

TEST(Upscaling, RenderSizeFollowsTheMode)
{
    EXPECT_EQ(upscalingRenderSize(3840, 2160, UpscalingQuality::Native), (std::pair{3840U, 2160U}));
    EXPECT_EQ(upscalingRenderSize(3840, 2160, UpscalingQuality::Quality), (std::pair{2560U, 1440U}));
    EXPECT_EQ(upscalingRenderSize(3840, 2160, UpscalingQuality::Performance), (std::pair{1920U, 1080U}));
    EXPECT_EQ(upscalingRenderSize(3840, 2160, UpscalingQuality::UltraPerformance), (std::pair{1280U, 720U}));
    for (const UpscalingQuality quality : c_qualities)
    {
        const auto [width, height] = upscalingRenderSize(1, 1, quality);
        EXPECT_EQ(width, 1U) << "never nothing";
        EXPECT_EQ(height, 1U);
    }
}

TEST(Upscaling, JitterStaysInsideAPixelAndAveragesToZero)
{
    for (const UpscalingQuality quality : c_qualities)
    {
        const std::uint32_t phases = jitterPhases(quality);
        const float ratio = upscalingRatio(quality);
        EXPECT_GE(static_cast<float>(phases), 8.0F * ratio * ratio - 1.0F) << "eight samples per output pixel";
        Math::Vec2 sum{};
        for (std::uint32_t frame = 0; frame < phases; ++frame)
        {
            const Math::Vec2 offset = jitterOffset(frame, phases);
            EXPECT_LE(std::abs(offset.x), 0.5F);
            EXPECT_LE(std::abs(offset.y), 0.5F);
            const Math::Vec2 again = jitterOffset(frame + phases, phases);
            EXPECT_EQ(offset.x, again.x) << "it repeats after its phases";
            EXPECT_EQ(offset.y, again.y);
            sum.x += offset.x;
            sum.y += offset.y;
        }
        EXPECT_NEAR(sum.x / static_cast<float>(phases), 0.0F, 0.08F) << "or the picture would sit to one side";
        EXPECT_NEAR(sum.y / static_cast<float>(phases), 0.0F, 0.08F);
    }
    // A whole pixel right and down is two over the size in clip space, whose Y is up.
    const Math::Vec2 clip = jitterClip({1.0F, 1.0F}, 100, 50);
    EXPECT_FLOAT_EQ(clip.x, 0.02F);
    EXPECT_FLOAT_EQ(clip.y, -0.04F);
}

TEST(Upscaling, MipBiasSharpensLowerResolutions)
{
    float last = 1.0F;
    for (const UpscalingQuality quality : c_qualities)
    {
        const float bias = upscalingMipBias({.method = UpscalingMethod::Fsr, .quality = quality});
        EXPECT_NEAR(bias, -std::log2(upscalingRatio(quality)) - 1.0F, 1e-5F) << "AMD's recommendation";
        EXPECT_LT(bias, last) << "the smaller the picture, the sharper its textures";
        last = bias;
    }
    EXPECT_EQ(upscalingMipBias({}), 0.0F) << "off changes nothing";
}

TEST(AntiAliasing, Names)
{
    const std::pair<AntiAliasing, std::uint32_t> samples[] = {{AntiAliasing::Off, 1},
                                                              {AntiAliasing::Fxaa, 1},
                                                              {AntiAliasing::Msaa2, 2},
                                                              {AntiAliasing::Msaa4, 4},
                                                              {AntiAliasing::Msaa8, 8}};
    for (const auto& [setting, count] : samples)
    {
        EXPECT_EQ(parseAntiAliasing(antiAliasingName(setting)), setting);
        EXPECT_EQ(antiAliasingSamples(setting), count);
    }
    EXPECT_FALSE(parseAntiAliasing("msaa16"));
    EXPECT_FALSE(parseAntiAliasing(""));
}

TEST(Upscaling, NamesRoundTrip)
{
    for (const UpscalingMethod method : {UpscalingMethod::Off, UpscalingMethod::Taa, UpscalingMethod::Fsr})
    {
        EXPECT_EQ(parseUpscalingMethod(upscalingMethodName(method)), method);
    }
    for (const UpscalingQuality quality : c_qualities)
    {
        EXPECT_EQ(parseUpscalingQuality(upscalingQualityName(quality)), quality);
    }
    EXPECT_FALSE(parseUpscalingMethod("dlss"));
    EXPECT_FALSE(parseUpscalingQuality(""));
}
} // namespace Meow2::Renderer
