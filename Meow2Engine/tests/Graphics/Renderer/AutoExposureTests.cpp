/// @file
/// @brief Tests for automatic exposure's arithmetic, without a GPU: the average from a histogram, the exposure it asks
///        for, adapting over time, and settings from a file (#300).

#include <Meow2/Graphics/Renderer/AutoExposure.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace
{
using namespace Meow2;
using namespace Meow2::Renderer;

using Histogram = std::array<std::uint32_t, MEOW2_EXPOSURE_BINS>;

/// @brief The bin a luminance falls in, as the shader finds it.
std::size_t binOf(float luminance)
{
    return 1 + static_cast<std::size_t>((std::log2(luminance) - c_exposureMinLog) * c_exposureBinsPerStop);
}
} // namespace

TEST(AutoExposure, AveragesWithoutTheExtremes)
{
    Histogram histogram{};
    EXPECT_FALSE(averageLuminance(histogram)) << "nothing counted";

    histogram[binOf(0.5F)] = 1000;
    ASSERT_TRUE(averageLuminance(histogram));
    EXPECT_NEAR(*averageLuminance(histogram), 0.5F, 0.5F * 0.05F) << "to within a bin";

    // A little black and one very bright lamp change nothing; a mostly black picture is black.
    histogram[0] = 900;
    histogram[binOf(1000.0F)] = 40;
    EXPECT_NEAR(*averageLuminance(histogram), 0.5F, 0.5F * 0.05F);
    histogram[0] = 100'000;
    EXPECT_EQ(*averageLuminance(histogram), 0.0F);
}

TEST(AutoExposure, TargetsMiddleGreyInsideTheLimits)
{
    const AutoExposureSettings settings{.min = 0.25F, .max = 4.0F};
    EXPECT_FLOAT_EQ(targetExposure(c_middleGrey, settings), 1.0F);
    EXPECT_FLOAT_EQ(targetExposure(c_middleGrey * 2.0F, settings), 0.5F);
    EXPECT_FLOAT_EQ(targetExposure(100.0F, settings), 0.25F);
    EXPECT_FLOAT_EQ(targetExposure(0.001F, settings), 4.0F);
    EXPECT_FLOAT_EQ(targetExposure(0.0F, settings), 4.0F) << "black";
}

TEST(AutoExposure, AdaptsTheSameAtAnyFrameRate)
{
    const AutoExposureSettings settings{.toLight = 3.0F, .toDark = 1.0F};
    float slow = 1.0F;
    float fast = 1.0F;
    for (int i = 0; i < 30; ++i)
    {
        slow = adaptExposure(slow, 4.0F, settings, 1.0F / 30.0F);
    }
    for (int i = 0; i < 240; ++i)
    {
        fast = adaptExposure(fast, 4.0F, settings, 1.0F / 240.0F);
    }
    EXPECT_NEAR(slow, fast, 1e-3F);
    EXPECT_GT(slow, 2.0F);
    EXPECT_LT(slow, 4.0F);
    // Into the light is faster than into the dark: after the same time, less of the way (in stops) is left.
    const float light = adaptExposure(1.0F, 0.25F, settings, 0.5F);
    const float dark = adaptExposure(1.0F, 4.0F, settings, 0.5F);
    EXPECT_GT(-std::log2(light), std::log2(dark));
    EXPECT_FLOAT_EQ(adaptExposure(2.0F, 2.0F, settings, 1.0F), 2.0F);
}

TEST(AutoExposure, MakesSettingsValid)
{
    Scene::Environment environment;
    environment.autoExposureMin = -1.0F;
    environment.autoExposureMax = std::numeric_limits<float>::quiet_NaN();
    environment.autoExposureToLight = -5.0F;
    const AutoExposureSettings settings = autoExposureSettings(environment);
    EXPECT_GT(settings.min, 0.0F);
    EXPECT_GE(settings.max, settings.min);
    EXPECT_EQ(settings.toLight, 0.0F);
}
