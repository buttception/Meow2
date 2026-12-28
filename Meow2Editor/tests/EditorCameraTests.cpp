/// @file
/// @brief Tests for EditorCamera: orbit, flying on the right button, modes and framing.

#include "Viewports/EditorCamera.h"

#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <gtest/gtest.h>

#include <cmath>

namespace
{
using Meow2::Editor::CameraMode;
using Meow2::Editor::EditorCamera;
namespace Math = Meow2::Math;

Math::Vec3 forwardOf(const Math::Transform& camera)
{
    return Math::rotate(camera.rotation, Math::Vec3{0.0F, 0.0F, 1.0F});
}

float distance(const Math::Vec3& a, const Math::Vec3& b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
} // namespace

TEST(EditorCameraTest, FlyAndOrbit)
{
    EditorCamera camera;
    camera.focus({0.0F, 0.0F, 0.0F}, 2.0F);
    const Math::Transform start = camera.transform();
    // A 2 m sphere fits a 60° view from 2 / sin(30°) = 4 m; with 10 % to spare, 4.4 m.
    EXPECT_NEAR(distance(start.position, {0.0F, 0.0F, 0.0F}), 4.4F, 1e-3F) << "far enough to see all of it";

    // Right drag + W flies forward from where the orbit was, without a jump.
    camera.update({.rightDrag = true, .move = {0.0F, 0.0F, 1.0F}}, 0.0F);
    EXPECT_NEAR(distance(camera.transform().position, start.position), 0.0F, 1e-3F) << "switching doesn't jump";
    camera.update({.rightDrag = true, .move = {0.0F, 0.0F, 1.0F}}, 1.0F);
    const Math::Transform flown = camera.transform();
    EXPECT_LT(distance(flown.position, {0.0F, 0.0F, 0.0F}), 4.4F) << "moved towards what it looks at";

    // Letting go orbits again, around the point ahead, from where it flew to.
    camera.update({}, 0.0F);
    EXPECT_NEAR(distance(camera.transform().position, flown.position), 0.0F, 1e-3F);
    camera.update({.mouseDelta = {100.0F, 0.0F}, .leftDrag = true}, 0.016F);
    EXPECT_GT(distance(camera.transform().position, flown.position), 0.1F) << "left drag turns around the point";
    EXPECT_EQ(camera.mode(), CameraMode::Orbit);
}

TEST(EditorCameraTest, ModesAndFocus)
{
    EditorCamera camera;
    camera.setMode(CameraMode::Fly);
    EXPECT_EQ(camera.mode(), CameraMode::Fly);
    const Math::Transform before = camera.transform();
    camera.update({.move = {1.0F, 0.0F, 0.0F}}, 1.0F); // D, no button needed in Fly mode
    EXPECT_GT(distance(camera.transform().position, before.position), 0.1F);

    camera.focus({10.0F, 0.0F, 0.0F}, 1.0F);
    const Math::Vec3 toCentre{10.0F - camera.transform().position.x, -camera.transform().position.y,
                              -camera.transform().position.z};
    const float length = distance(camera.transform().position, {10.0F, 0.0F, 0.0F});
    const Math::Vec3 forward = forwardOf(camera.transform());
    EXPECT_NEAR(forward.x, toCentre.x / length, 1e-3F) << "framing looks at the centre, in Fly mode too";
    EXPECT_NEAR(forward.z, toCentre.z / length, 1e-3F);
    EXPECT_LT(camera.lens().nearZ, 0.1F) << "the near plane follows the framed size";
    EXPECT_EQ(Meow2::Editor::cameraModeName(CameraMode::Fly), QStringLiteral("fly"));
}

TEST(EditorCameraTest, OrbitNeedsAlt)
{
    // A plain left drag is a click to select (or a gizmo drag, later), not an orbit: only Alt + left orbits.
    namespace Input = Meow2::Input;
    Meow2::Events::EventBus events{Meow2::Memory::globalTracker()};
    Input::InputSystem input{events};
    input.submit(Input::MouseButtonInput{.button = Input::MouseButton::Left, .down = true});
    input.submit(Input::MouseMotionInput{.x = 50.0F, .y = 10.0F, .dx = 40.0F, .dy = 0.0F});
    input.beginFrame();
    const Math::CameraInput plain = Meow2::Editor::cameraInputFrom(input);
    EXPECT_FALSE(plain.leftDrag) << "without Alt";

    EditorCamera camera;
    const Math::Transform before = camera.transform();
    camera.update(plain, 0.016F);
    EXPECT_NEAR(distance(camera.transform().position, before.position), 0.0F, 1e-4F) << "didn't orbit";

    input.submit(Input::KeyInput{.key = Input::Key::LeftAlt, .down = true});
    input.submit(Input::MouseMotionInput{.x = 90.0F, .y = 10.0F, .dx = 40.0F, .dy = 0.0F});
    input.beginFrame();
    const Math::CameraInput withAlt = Meow2::Editor::cameraInputFrom(input);
    EXPECT_TRUE(withAlt.leftDrag);
    camera.update(withAlt, 0.016F);
    EXPECT_GT(distance(camera.transform().position, before.position), 0.01F) << "Alt + left drag orbits";

    input.submit(Input::KeyInput{.key = Input::Key::LeftAlt, .down = false});
    input.submit(Input::KeyInput{.key = Input::Key::RightAlt, .down = true});
    input.beginFrame();
    EXPECT_TRUE(Meow2::Editor::cameraInputFrom(input).leftDrag) << "either Alt";
}

// #256 T5: in a 2D scene the camera looks at the XY plane from the front, orthographic; a drag moves the plane with
// the cursor, the wheel zooms, focus() centres, and the orbit is back where it was in 3D.
TEST(EditorCameraTest, TwoDView)
{
    EditorCamera camera;
    const Math::Transform orbit = camera.transform();
    camera.set2D(true);
    camera.setViewportHeight(500.0F);
    camera.focus({3.0F, 2.0F, 0.0F}, 5.0F);
    EXPECT_FALSE(camera.flying());
    const Math::Transform front = camera.transform();
    EXPECT_FLOAT_EQ(front.position.x, 3.0F);
    EXPECT_FLOAT_EQ(front.position.y, 2.0F);
    EXPECT_LT(front.position.z, 0.0F) << "on −Z";
    const Math::Vec3 forward = forwardOf(front);
    EXPECT_NEAR(forward.z, 1.0F, 1e-6F) << "looking along +Z";
    const Math::CameraLens lens = camera.lens();
    EXPECT_EQ(lens.type, Math::ProjectionType::Orthographic);
    EXPECT_FLOAT_EQ(lens.orthographicHeight, 11.0F) << "the sphere's diameter and 10 %";

    // Dragging 50 pixels right and 25 down, with 11 m shown on 500 pixels: the view moves 1.1 m left and 0.55 m up.
    camera.update({.mouseDelta = {50.0F, 25.0F}, .middleDrag = true}, 1.0F / 60.0F);
    EXPECT_NEAR(camera.transform().position.x, 3.0F - 1.1F, 1e-4F);
    EXPECT_NEAR(camera.transform().position.y, 2.0F + 0.55F, 1e-4F);
    camera.update({.wheel = 1.0F}, 1.0F / 60.0F);
    EXPECT_NEAR(camera.lens().orthographicHeight, 11.0F * 0.85F, 1e-4F) << "zoomed in";
    camera.viewAlong({1.0F, 0.0F, 0.0F});
    EXPECT_NEAR(forwardOf(camera.transform()).z, 1.0F, 1e-6F) << "a 2D view doesn't turn";

    camera.set2D(false);
    EXPECT_EQ(camera.lens().type, Math::ProjectionType::Perspective);
    EXPECT_LT(distance(camera.transform().position, Math::Vec3{3.0F, 2.0F, 0.0F}), 100.0F)
        << "back to an orbit (framed on the last focus)";
    static_cast<void>(orbit);
}

// #260 T1: turning a 2D scene's view off shows the same place in perspective, from the front; the camera can then
// turn; turning it back on is the same orthographic view of what the 3D camera looks at.
TEST(EditorCameraTest, TwoDViewToggle)
{
    EditorCamera camera;
    camera.set2D(true);
    camera.setViewportHeight(500.0F);
    camera.focus({3.0F, 2.0F, 0.0F}, 5.0F);
    ASSERT_FLOAT_EQ(camera.lens().orthographicHeight, 11.0F);

    camera.set2D(false);
    const Math::CameraLens lens = camera.lens();
    EXPECT_EQ(lens.type, Math::ProjectionType::Perspective);
    const Math::Transform front = camera.transform();
    EXPECT_NEAR(forwardOf(front).z, 1.0F, 1e-5F) << "still from the front";
    EXPECT_NEAR(front.position.x, 3.0F, 1e-4F);
    EXPECT_NEAR(front.position.y, 2.0F, 1e-4F);
    // At the plane (z = 0) the perspective view shows 2 d tan(fov / 2): the 11 m the 2D view showed.
    const float shown = 2.0F * -front.position.z * std::tan(lens.verticalFov * 0.5F);
    EXPECT_NEAR(shown, 11.0F, 1e-3F);

    // In 3D it turns (an orbit drag), round the same point.
    camera.update({.mouseDelta = {80.0F, 0.0F}, .leftDrag = true}, 1.0F / 60.0F);
    EXPECT_LT(forwardOf(camera.transform()).z, 0.999F) << "turned";
    EXPECT_NEAR(distance(camera.transform().position, Math::Vec3{3.0F, 2.0F, 0.0F}), -front.position.z, 1e-3F);

    camera.set2D(true);
    EXPECT_EQ(camera.lens().type, Math::ProjectionType::Orthographic);
    EXPECT_NEAR(camera.transform().position.x, 3.0F, 1e-4F) << "centred on what the orbit looked at";
    EXPECT_NEAR(camera.transform().position.y, 2.0F, 1e-4F);
    EXPECT_NEAR(camera.lens().orthographicHeight, 11.0F, 1e-3F) << "as high as the 3D view showed there";
    EXPECT_NEAR(forwardOf(camera.transform()).z, 1.0F, 1e-6F);
    camera.set2D(true); // every frame: nothing changes
    EXPECT_NEAR(camera.lens().orthographicHeight, 11.0F, 1e-3F);
}

// Following an entity: the camera moves by as much and keeps its view; only moving it by hand counts as taking over.
TEST(EditorCameraTest, ShiftsAndSaysWhatMovesIt)
{
    EditorCamera camera;
    camera.focus({0.0F, 0.0F, 0.0F}, 2.0F);
    const Math::Vec3 offset{100.0F, -20.0F, 5.0F};
    const auto expectShifted = [&camera, &offset]
    {
        const Math::Transform before = camera.transform();
        camera.shift(offset);
        const Math::Transform after = camera.transform();
        EXPECT_NEAR(after.position.x - before.position.x, offset.x, 1e-3F);
        EXPECT_NEAR(after.position.y - before.position.y, offset.y, 1e-3F);
        EXPECT_NEAR(forwardOf(after).z, forwardOf(before).z, 1e-6F);
    };
    expectShifted();
    EXPECT_FALSE(camera.movedBy({.mouseDelta = {9.0F, 9.0F}, .wheel = 1.0F})) << "zooming keeps following";
    EXPECT_FALSE(camera.movedBy({.move = {1.0F, 0.0F, 0.0F}})) << "WASD does nothing while orbiting";
    EXPECT_FALSE(camera.movedBy({.leftDrag = true})) << "turning";
    EXPECT_FALSE(camera.movedBy({.rightDrag = true})) << "turning";
    EXPECT_TRUE(camera.movedBy({.middleDrag = true}));
    EXPECT_TRUE(camera.movedBy({.rightDrag = true, .move = {0.0F, 0.0F, 1.0F}})) << "flying off";
    camera.setMode(CameraMode::Fly);
    expectShifted();
    EXPECT_TRUE(camera.movedBy({.move = {1.0F, 0.0F, 0.0F}}));
    EXPECT_FALSE(camera.movedBy({.middleDrag = true})) << "does nothing while flying";
    camera.set2D(true);
    expectShifted();
    EXPECT_TRUE(camera.movedBy({.middleDrag = true}));
    EXPECT_TRUE(camera.movedBy({.rightDrag = true})) << "pans in 2D";
}

// Owner request 2026-12-28: turning while following circles what's followed, with either button, in both modes.
TEST(EditorCameraTest, CirclesWhatItLooksAt)
{
    const Math::Vec3 center{50.0F, 3.0F, -7.0F};
    for (const CameraMode mode : {CameraMode::Orbit, CameraMode::Fly})
    {
        EditorCamera camera;
        camera.setMode(mode);
        camera.focus(center, 2.0F);
        const auto distance = [&camera, &center]
        {
            const Math::Vec3 at = camera.transform().position;
            return std::hypot(at.x - center.x, at.y - center.y, at.z - center.z);
        };
        const float away = distance();
        for (const bool right : {false, true})
        {
            const Math::Vec3 before = camera.transform().position;
            camera.circle({.mouseDelta = {80.0F, 10.0F}, .leftDrag = !right, .rightDrag = right}, 0.016F);
            const Math::Transform after = camera.transform();
            EXPECT_TRUE(camera.turning());
            EXPECT_GT(std::hypot(after.position.x - before.x, after.position.z - before.z), 0.1F);
            EXPECT_NEAR(distance(), away, 1e-3F);
            const Math::Vec3 forward = forwardOf(after);
            EXPECT_NEAR(after.position.x + forward.x * away, center.x, 1e-3F) << "still looks at it";
            EXPECT_NEAR(after.position.y + forward.y * away, center.y, 1e-3F);
            EXPECT_NEAR(after.position.z + forward.z * away, center.z, 1e-3F);
        }
        camera.circle({.wheel = 1.0F}, 0.016F);
        EXPECT_FALSE(camera.turning());
        EXPECT_LT(distance(), away) << "zooms";
        // Flying off starts from here, without a jump.
        const Math::Vec3 before = camera.transform().position;
        camera.update({.rightDrag = true}, 0.016F);
        const Math::Vec3 after = camera.transform().position;
        EXPECT_NEAR(std::hypot(after.x - before.x, after.y - before.y, after.z - before.z), 0.0F, 1e-3F);
    }
}

// The cursor is held still while the camera turns (owner request): turning() says when. Panning and 2D drags move
// with the cursor, so they don't count.
TEST(EditorCameraTest, SaysWhenItTurns)
{
    Meow2::Editor::EditorCamera camera;
    camera.update({.mouseDelta = {10.0F, 0.0F}, .leftDrag = true}, 0.016F);
    EXPECT_TRUE(camera.turning()) << "orbiting with Alt and the left button";
    camera.update({.mouseDelta = {10.0F, 0.0F}, .rightDrag = true}, 0.016F);
    EXPECT_TRUE(camera.turning()) << "looking around while flying";
    camera.update({.mouseDelta = {10.0F, 0.0F}, .middleDrag = true}, 0.016F);
    EXPECT_FALSE(camera.turning()) << "panning";
    camera.update({}, 0.016F);
    EXPECT_FALSE(camera.turning()) << "nothing held";
    camera.set2D(true);
    camera.update({.mouseDelta = {10.0F, 0.0F}, .rightDrag = true}, 0.016F);
    EXPECT_FALSE(camera.turning()) << "2D drags pan";
}
