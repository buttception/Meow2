/// @file
/// @brief Tests for reading a scene's colour grading and camera effects (#339).

#include <Meow2/Graphics/Renderer/CameraEffects.h>

#include <gtest/gtest.h>

#include <limits>

namespace Meow2::Renderer
{
TEST(CameraEffects, NeutralSettingsAreOff)
{
    const CameraEffectsSettings none = cameraEffectsSettings(Scene::Environment{});
    EXPECT_FALSE(none.grading);
    EXPECT_FALSE(none.lens);
    EXPECT_FALSE(none.focus);
    EXPECT_FALSE(none.motionBlur);

    // Switched on, but without any strength: still nothing to do.
    Scene::Environment environment;
    environment.depthOfField = true;
    environment.focusBlur = 0.0F;
    environment.motionBlur = true;
    environment.motionBlurAmount = 0.0F;
    EXPECT_FALSE(cameraEffectsSettings(environment).focus);
    EXPECT_FALSE(cameraEffectsSettings(environment).motionBlur);
}

TEST(CameraEffects, OnlyWhatIsSetIsOn)
{
    Scene::Environment environment;
    environment.saturation = 0.5F;
    EXPECT_TRUE(cameraEffectsSettings(environment).grading);
    EXPECT_FALSE(cameraEffectsSettings(environment).lens);
    environment = {};
    environment.highlightTint = Math::Color{1.0F, 0.9F, 0.8F, 1.0F};
    EXPECT_TRUE(cameraEffectsSettings(environment).grading);
    environment = {};
    environment.filmGrain = 0.1F;
    EXPECT_FALSE(cameraEffectsSettings(environment).grading);
    EXPECT_TRUE(cameraEffectsSettings(environment).lens);
}

TEST(CameraEffects, NonsenseIsBroughtIntoRange)
{
    constexpr float c_nan = std::numeric_limits<float>::quiet_NaN();
    Scene::Environment environment;
    environment.contrast = 100.0F;
    environment.saturation = c_nan;
    environment.shadowTint = Math::Color{-1.0F, c_nan, 100.0F, 1.0F};
    environment.vignette = 7.0F;
    environment.filmGrain = -1.0F;
    environment.depthOfField = true;
    environment.focusDistance = -3.0F;
    environment.focusRange = c_nan;
    environment.focusBlur = 90.0F;
    environment.motionBlur = true;
    environment.motionBlurAmount = 50.0F;
    const CameraEffectsSettings settings = cameraEffectsSettings(environment);
    ASSERT_TRUE(settings.grading && settings.lens && settings.focus && settings.motionBlur);
    EXPECT_FLOAT_EQ(settings.grading->contrast, 3.0F);
    EXPECT_FLOAT_EQ(settings.grading->saturation, 1.0F);
    EXPECT_FLOAT_EQ(settings.grading->shadows.r, 0.0F);
    EXPECT_FLOAT_EQ(settings.grading->shadows.g, 1.0F);
    EXPECT_FLOAT_EQ(settings.grading->shadows.b, 4.0F);
    EXPECT_FLOAT_EQ(settings.lens->vignette, 1.0F);
    EXPECT_FLOAT_EQ(settings.lens->grain, 0.0F);
    EXPECT_GT(settings.focus->distance, 0.0F);
    EXPECT_FLOAT_EQ(settings.focus->range, 2.0F);
    EXPECT_FLOAT_EQ(settings.focus->blur, 5.0F);
    EXPECT_FLOAT_EQ(*settings.motionBlur, 2.0F);
}

// Sprites have no depth or motion vectors, so a 2D scene only gets what works on colours.
TEST(CameraEffects, TwoDScenesHaveNoFocusOrMotionBlur)
{
    Scene::Environment environment;
    environment.mode = Scene::SceneMode::TwoD;
    environment.contrast = 1.5F;
    environment.vignette = 0.5F;
    environment.depthOfField = true;
    environment.motionBlur = true;
    const CameraEffectsSettings settings = cameraEffectsSettings(environment);
    EXPECT_TRUE(settings.grading);
    EXPECT_TRUE(settings.lens);
    EXPECT_FALSE(settings.focus);
    EXPECT_FALSE(settings.motionBlur);
}
} // namespace Meow2::Renderer
