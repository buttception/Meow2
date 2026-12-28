/// @file
/// @brief The debug overlays' maths, on the CPU: the frustum's lines and the grid's constants.

#include "FrameScreenshot.h"

#include <Meow2/Graphics/Renderer/DebugLines.h>
#include <Meow2/Graphics/Renderer/InfiniteGrid.h>
#include <Meow2/Math/Camera.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <cmath>

namespace Meow2::RendererApp
{
using Renderer::DebugLine;
using Renderer::DebugLines;
using Renderer::frustumLines;

namespace
{
/// @brief A camera at (1, 2, 3) looking along +Z, square, 90° vertical field of view, near plane 0.5.
Shader::FrameConstants testCamera()
{
    Math::Transform camera{};
    camera.position = {1.0F, 2.0F, 3.0F};
    Math::CameraLens lens{};
    lens.verticalFov = Math::toRadians(90.0F);
    lens.nearZ = 0.5F;
    const Math::CameraMatrices matrices = Math::cameraMatrices(camera, lens, 1.0F);
    Shader::FrameConstants frame{};
    frame.view = matrices.view;
    frame.projection = matrices.projection;
    frame.viewProjection = matrices.viewProjection;
    frame.cameraPosition = {1.0F, 2.0F, 3.0F, 0.0F};
    return frame;
}

void expectNear(const Math::Vec3& actual, const Math::Vec3& expected)
{
    EXPECT_NEAR(actual.x, expected.x, 1e-3F);
    EXPECT_NEAR(actual.y, expected.y, 1e-3F);
    EXPECT_NEAR(actual.z, expected.z, 1e-3F);
}
} // namespace

TEST(DebugOverlays, FrustumLinesReachTheChosenDistance)
{
    const Math::Color yellow{.r = 1.0F, .g = 1.0F, .b = 0.0F, .a = 1.0F};
    const std::array<DebugLine, 12> lines = frustumLines(testCamera(), 10.0F, yellow);
    // 90° and square: at distance d the far rectangle's corners are d to each side.
    expectNear(lines[0].from, {1.0F - 0.5F, 2.0F - 0.5F, 3.5F});
    expectNear(lines[4].from, {1.0F - 10.0F, 2.0F - 10.0F, 13.0F});
    expectNear(lines[6].from, {1.0F + 10.0F, 2.0F + 10.0F, 13.0F});
    for (std::size_t i = 8; i < 12; ++i)
    {
        expectNear(lines[i].from, {1.0F, 2.0F, 3.0F});
        EXPECT_NEAR(lines[i].to.z, 13.0F, 1e-3F) << "and end on the far rectangle";
    }
    for (const DebugLine& line : lines)
    {
        EXPECT_EQ(line.color.b, 0.0F);
    }
    // Each rectangle is closed: every edge ends where the next starts.
    for (std::size_t i = 0; i < 4; ++i)
    {
        expectNear(lines[i].to, lines[(i + 1) % 4].from);
        expectNear(lines[4 + i].to, lines[4 + (i + 1) % 4].from);
    }
}

TEST(DebugOverlays, GridConstantsInvertTheCamera)
{
    using namespace DirectX;
    const Shader::FrameConstants frame = testCamera();
    const Renderer::GridConstants constants = Renderer::InfiniteGrid::constantsFor(frame, 640, 480);
    EXPECT_EQ(constants.width, 640U);
    EXPECT_EQ(constants.height, 480U);
    EXPECT_EQ(constants.camera.x, 1.0F);
    EXPECT_EQ(constants.camera.y, 2.0F);
    EXPECT_EQ(constants.camera.z, 3.0F);
    const XMMATRIX product =
        XMMatrixMultiply(XMLoadFloat4x4(&constants.viewProjection), XMLoadFloat4x4(&constants.inverseViewProjection));
    Math::Mat4 identity{};
    XMStoreFloat4x4(&identity, product);
    for (int row = 0; row < 4; ++row)
    {
        for (int column = 0; column < 4; ++column)
        {
            EXPECT_NEAR(identity.m[row][column], row == column ? 1.0F : 0.0F, 1e-4F) << row << ", " << column;
        }
    }
}

TEST(DebugOverlays, GridCellsFollowTheHeight)
{
    Shader::FrameConstants frame = testCamera();
    frame.cameraPosition = {20003.0F, 20.0F, -40007.0F, 1.0F};
    const Renderer::GridConstants ground = Renderer::InfiniteGrid::constantsFor(frame, 640, 480);
    EXPECT_FLOAT_EQ(ground.scale, 20.0F);
    EXPECT_FLOAT_EQ(ground.minorCell, 1.0F);
    EXPECT_NEAR(ground.blend, 0.30103F, 1e-4F);
    EXPECT_FLOAT_EQ(ground.cellOffset.x, 3.0F) << "inside a 10 m cell";
    EXPECT_FLOAT_EQ(ground.cellOffset.y, -7.0F) << "Z, on the ground";
    const Renderer::GridConstants front =
        Renderer::InfiniteGrid::constantsFor(frame, 640, 480, Renderer::GridPlane::Front, 5.0F);
    EXPECT_FLOAT_EQ(front.scale, 5.0F) << "an orthographic view's height";
    EXPECT_FLOAT_EQ(front.minorCell, 0.1F);
    EXPECT_NEAR(front.cellOffset.y, 0.0F, 1e-5F) << "Y, on the front plane";
}
} // namespace Meow2::RendererApp

namespace Meow2::RendererApp
{
TEST(FrameScreenshot, SwapsBgraAndMakesItOpaque)
{
    // Two pixels as a BGRA swapchain holds them: blue-green-red-alpha.
    const std::array<std::byte, 8> bgra{std::byte{10}, std::byte{20}, std::byte{30}, std::byte{0},
                                        std::byte{40}, std::byte{50}, std::byte{60}, std::byte{128}};
    const Assets::Image image = swapchainToImage(bgra, 2, 1, Rhi::RhiFormat::Bgra8Srgb);
    ASSERT_EQ(image.pixels.size(), 8U);
    EXPECT_EQ(image.pixels[0], std::byte{30}) << "red first";
    EXPECT_EQ(image.pixels[1], std::byte{20});
    EXPECT_EQ(image.pixels[2], std::byte{10});
    EXPECT_EQ(image.pixels[3], std::byte{255}) << "opaque";
    EXPECT_EQ(image.pixels[4], std::byte{60});
    EXPECT_EQ(image.pixels[7], std::byte{255});

    const Assets::Image rgba = swapchainToImage(bgra, 2, 1, Rhi::RhiFormat::Rgba8Srgb);
    EXPECT_EQ(rgba.pixels[0], std::byte{10}) << "RGBA swapchains are kept as they are";
}
} // namespace Meow2::RendererApp
