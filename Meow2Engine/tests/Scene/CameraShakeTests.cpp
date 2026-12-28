/// @file
/// @brief Tests for CameraShake: bounded, fading, weaker with distance, repeatable.

#include <Meow2/Math/Quaternion.h>
#include <Meow2/Scene/CameraShake.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace Meow2;
using Scene::CameraShake;

namespace
{
constexpr float c_frame = 1.0F / 60.0F;

/// @brief A camera at a place, looking along +Z.
Math::Transform cameraAt(float x, float y, float z)
{
    Math::Transform camera;
    camera.position = {x, y, z};
    return camera;
}

/// @brief The most a shake turns the camera over its whole life, in radians.
float largestTurn(CameraShake shake, const Math::Transform& camera)
{
    float largest = 0.0F;
    while (shake.count() > 0)
    {
        largest = std::max(largest, Math::angleBetween(camera.rotation, shake.apply(camera, {}).rotation));
        shake.advance(c_frame);
    }
    return largest;
}
} // namespace

TEST(CameraShake, LeavesTheCameraAloneWithoutShakes)
{
    const CameraShake shake;
    const Math::Transform camera = cameraAt(1.0F, 2.0F, 3.0F);
    const Math::Transform seen = shake.apply(camera, {});
    EXPECT_EQ(seen.position.x, 1.0F);
    EXPECT_EQ(seen.rotation.w, camera.rotation.w);
    EXPECT_EQ(shake.strengthAt(camera, {}), 0.0F);
}

TEST(CameraShake, TurnsAPerspectiveCameraWithinItsLimitsAndEnds)
{
    CameraShake shake;
    for (int i = 0; i < 5; ++i)
    {
        shake.add({.strength = 1.0F, .seconds = 1.0F});
    }
    const Math::Transform camera = cameraAt(5.0F, 0.0F, 0.0F);
    const float largest = largestTurn(shake, camera);
    EXPECT_GT(largest, Math::toRadians(1.0F));
    EXPECT_LE(largest, (2.0F * CameraShake::c_maxTurn) + CameraShake::c_maxRoll) << "five at once stay in bounds";
    EXPECT_EQ(shake.apply(camera, {}).position.x, 5.0F) << "turned, never moved";
    EXPECT_LE(shake.strengthAt(camera, {}), 1.0F);
    shake.advance(1.01F);
    EXPECT_EQ(shake.count(), 0U);
}

TEST(CameraShake, IsWeakerWithDistance)
{
    CameraShake shake;
    shake.add({.strength = 1.0F, .seconds = 1.0F, .position = Math::WorldPosition{0.0F, 0.0F, 0.0F}, .radius = 20.0F});
    const float beside = shake.strengthAt(cameraAt(0.0F, 0.0F, -2.0F), {});
    const float away = shake.strengthAt(cameraAt(0.0F, 0.0F, -15.0F), {});
    EXPECT_NEAR(beside, 0.9F, 1e-4F);
    EXPECT_NEAR(away, 0.25F, 1e-4F);
    EXPECT_EQ(shake.strengthAt(cameraAt(0.0F, 0.0F, -21.0F), {}), 0.0F);
    EXPECT_GT(largestTurn(shake, cameraAt(0.0F, 0.0F, -2.0F)), 4.0F * largestTurn(shake, cameraAt(0.0F, 0.0F, -15.0F)));
}

TEST(CameraShake, SlidesAFlatCameraAndIgnoresHowFarBackItStands)
{
    CameraShake shake;
    shake.add({.strength = 1.0F, .seconds = 1.0F, .position = Math::WorldPosition{0.0F, 0.0F, 0.0F}, .radius = 5.0F});
    Math::CameraLens lens;
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = 20.0F;
    const Math::Transform camera = cameraAt(0.0F, 0.0F, -100.0F);
    EXPECT_NEAR(shake.strengthAt(camera, lens), 1.0F, 1e-4F);
    float largest = 0.0F;
    while (shake.count() > 0)
    {
        const Math::Transform seen = shake.apply(camera, lens);
        EXPECT_NEAR(seen.position.z, -100.0F, 1e-3F);
        largest = std::max({largest, std::abs(seen.position.x), std::abs(seen.position.y)});
        shake.advance(c_frame);
    }
    EXPECT_GT(largest, 0.1F);
    EXPECT_LE(largest, CameraShake::c_maxSlide * 20.0F);
}

TEST(CameraShake, IsSmoothAndTheSameEveryTime)
{
    CameraShake first;
    CameraShake second;
    first.add({.strength = 1.0F, .seconds = 1.0F, .frequency = 10.0F});
    second.add({.strength = 1.0F, .seconds = 1.0F, .frequency = 10.0F});
    const Math::Transform camera = cameraAt(0.0F, 0.0F, 0.0F);
    Math::Quat last = first.apply(camera, {}).rotation;
    for (int i = 0; i < 100; ++i)
    {
        first.advance(0.005F);
        second.advance(0.005F);
        const Math::Quat now = first.apply(camera, {}).rotation;
        EXPECT_EQ(now.x, second.apply(camera, {}).rotation.x);
        EXPECT_LT(Math::angleBetween(last, now), Math::toRadians(1.0F)) << "no jumps between frames";
        last = now;
    }
}

TEST(CameraShake, IgnoresEmptyOnesAndKeepsAFewAtMost)
{
    CameraShake shake;
    shake.add({.strength = 0.0F});
    shake.add({.seconds = 0.0F});
    shake.add({.position = Math::WorldPosition{0.0F, 0.0F, 0.0F}, .radius = 0.0F});
    EXPECT_EQ(shake.count(), 0U);
    shake.add({.strength = 1.0F, .seconds = 9.0F});
    for (std::size_t i = 0; i < 2 * CameraShake::c_maxShakes; ++i)
    {
        shake.add({.strength = 0.1F, .seconds = 1.0F});
    }
    EXPECT_EQ(shake.count(), CameraShake::c_maxShakes);
    shake.advance(2.0F);
    EXPECT_EQ(shake.count(), 1U) << "the strong one wasn't the one replaced";
    shake.clear();
    EXPECT_EQ(shake.count(), 0U);
}
