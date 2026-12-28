/// @file
/// @brief EditorCamera (EditorCamera.h).

#include "Viewports/EditorCamera.h"

#include <algorithm>
#include <cmath>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

QString cameraModeName(CameraMode mode)
{
    return mode == CameraMode::Fly ? u"fly"_s : u"orbit"_s;
}

Math::CameraInput cameraInputFrom(const Input::InputSystem& input)
{
    using Input::Key;
    Math::CameraInput camera{};
    const Input::Vec2 delta = input.mouseDelta();
    camera.mouseDelta = {delta.x, delta.y};
    camera.wheel = input.wheelDelta().y;
    // Orbiting needs Alt (as in Unity and Maya): a plain left click selects (ViewportController).
    camera.leftDrag =
        input.isDown(Input::MouseButton::Left) && (input.isDown(Key::LeftAlt) || input.isDown(Key::RightAlt));
    camera.middleDrag = input.isDown(Input::MouseButton::Middle);
    camera.rightDrag = input.isDown(Input::MouseButton::Right);
    const auto axis = [&input](Key plus, Key minus)
    {
        return (input.isDown(plus) ? 1.0F : 0.0F) - (input.isDown(minus) ? 1.0F : 0.0F);
    };
    camera.move = {axis(Key::D, Key::A), axis(Key::E, Key::Q), axis(Key::W, Key::S)};
    camera.fast = input.isDown(Key::LeftShift) || input.isDown(Key::RightShift);
    return camera;
}

EditorCamera::EditorCamera()
{
    focus({0.0F, 0.0F, 0.0F}, 5.0F);
}

void EditorCamera::update(const Math::CameraInput& input, float deltaSeconds)
{
    if (m_2d)
    {
        m_turning = false;
        update2D(input, deltaSeconds);
        return;
    }
    const bool fly = m_mode == CameraMode::Fly || input.rightDrag;
    if (fly && !m_flying)
    {
        // Starting to fly from the orbit: from where the orbit puts the camera, looking the same way.
        m_fly = Math::flyFrom(Math::orbitTransform(m_orbit), m_fly.speed);
        m_flying = true;
    }
    else if (!fly && m_flying)
    {
        // Back to orbiting, around the point as far ahead as the orbit was: no jump.
        m_orbit = Math::orbitFrom(Math::flyTransform(m_fly), m_orbit.distance);
        m_flying = false;
    }
    m_turning = m_flying ? input.rightDrag : input.leftDrag;
    if (m_flying)
    {
        Math::updateFly(m_fly, input, deltaSeconds);
    }
    else
    {
        Math::updateOrbit(m_orbit, input, deltaSeconds);
    }
}

void EditorCamera::focus(const Math::Vec3& center, float radius)
{
    m_radius = std::max(radius, 1e-3F);
    // 2D: centred on it, the whole sphere high, with a 10 % margin.
    m_center2D = {center.x, center.y};
    m_height2D = std::clamp(m_radius * 2.2F, c_minHeight2D, c_maxHeight2D);
    m_orbit = Math::frameScene(center, m_radius);
    // Far enough back for the whole sphere to fit the view: a sphere of radius r fills a lens of vertical field of
    // view f at r / sin(f / 2) (2 r at 60°); 10 % more leaves a margin. (frameScene()'s 1.7 r clipped tall models.)
    m_orbit.distance = m_radius / std::sin(lens().verticalFov * 0.5F) * 1.1F;
    m_orbit.spin = false; // an editor camera stays where it's put
    m_fly = Math::flyFrom(Math::orbitTransform(m_orbit), std::max(m_radius * 0.5F, 0.1F));
    m_flying = m_mode == CameraMode::Fly;
}

void EditorCamera::shift(const Math::Vec3& offset)
{
    // All three, so switching to another later starts from what's followed.
    const auto move = [&offset](Math::Vec3& point)
    {
        point = {point.x + offset.x, point.y + offset.y, point.z + offset.z};
    };
    move(m_orbit.target);
    move(m_fly.position);
    m_center2D = {m_center2D.x + offset.x, m_center2D.y + offset.y};
}

bool EditorCamera::movedBy(const Math::CameraInput& input) const
{
    if (m_2d)
    {
        return input.leftDrag || input.middleDrag || input.rightDrag; // every drag pans
    }
    if (m_mode == CameraMode::Fly || input.rightDrag)
    {
        return input.move.x != 0.0F || input.move.y != 0.0F || input.move.z != 0.0F;
    }
    return input.middleDrag;
}

void EditorCamera::circle(const Math::CameraInput& input, float deltaSeconds)
{
    if (m_2d)
    {
        update(input, deltaSeconds); // nothing to circle: only the wheel gets here
        return;
    }
    // The orbit does it in both modes: looking around from where the camera is would lose what's followed.
    Math::CameraInput orbit = input;
    orbit.leftDrag = input.leftDrag || input.rightDrag;
    orbit.middleDrag = false;
    orbit.rightDrag = false;
    Math::updateOrbit(m_orbit, orbit, deltaSeconds);
    m_fly = Math::flyFrom(Math::orbitTransform(m_orbit), m_fly.speed); // so flying off starts from here
    m_flying = m_mode == CameraMode::Fly;
    m_turning = orbit.leftDrag;
}

void EditorCamera::viewAlong(const Math::Vec3& forward)
{
    if (m_2d)
    {
        return; // a 2D scene is always seen from the front
    }
    const float length = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    if (length <= 0.0F)
    {
        return;
    }
    // Yaw 0 looks towards +Z and π towards −Z; pitch is the angle above the horizon (CameraRig.h).
    constexpr float c_pitchLimit = 1.5F;
    const Math::Vec3 d{forward.x / length, forward.y / length, forward.z / length};
    if (m_flying)
    {
        m_orbit = Math::orbitFrom(Math::flyTransform(m_fly), m_orbit.distance);
    }
    // Straight up or down has no yaw of its own: keep the current one, so the view doesn't spin.
    if (std::abs(d.x) > 1e-4F || std::abs(d.z) > 1e-4F)
    {
        m_orbit.yaw = std::atan2(d.x, d.z);
    }
    m_orbit.pitch = std::clamp(std::asin(std::clamp(d.y, -1.0F, 1.0F)), -c_pitchLimit, c_pitchLimit);
    m_orbit.spin = false;
    m_fly = Math::flyFrom(Math::orbitTransform(m_orbit), m_fly.speed);
}

void EditorCamera::setMode(CameraMode mode)
{
    if (mode == m_mode)
    {
        return;
    }
    const Math::Transform current = transform();
    m_mode = mode;
    if (mode == CameraMode::Fly)
    {
        m_fly = Math::flyFrom(current, m_fly.speed);
        m_flying = true;
    }
    else
    {
        m_orbit = Math::orbitFrom(current, m_orbit.distance);
        m_flying = false;
    }
}

Math::Transform EditorCamera::transform() const
{
    if (m_2d)
    {
        // Far back on −Z looking along +Z (the identity rotation), so the XY plane faces it.
        return {.position = {m_center2D.x, m_center2D.y, -c_distance2D}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}};
    }
    return m_flying ? Math::flyTransform(m_fly) : Math::orbitTransform(m_orbit);
}
Math::CameraLens EditorCamera::lens() const
{
    if (!m_2d)
    {
        return Math::sceneLens(m_radius);
    }
    Math::CameraLens lens{};
    lens.type = Math::ProjectionType::Orthographic;
    lens.orthographicHeight = m_height2D;
    lens.nearZ = 0.1F;
    lens.farZ = c_distance2D * 100.0F;
    return lens;
}

void EditorCamera::set2D(bool twoD)
{
    if (twoD == m_2d)
    {
        return;
    }
    // Switching keeps the framing, so turning the 2D view off shows the same place in perspective and turning it back
    // on returns to what the 3D camera was looking at. A perspective lens of vertical field of view f shows a height
    // of 2 d tan(f / 2) at distance d, so that is what converts the 2D view's height to an orbit distance and back.
    const float halfFovTan = std::tan(Math::sceneLens(m_radius).verticalFov * 0.5F);
    if (twoD)
    {
        if (m_flying)
        {
            m_orbit = Math::orbitFrom(Math::flyTransform(m_fly), m_orbit.distance);
        }
        m_center2D = {m_orbit.target.x, m_orbit.target.y};
        m_height2D = std::clamp(2.0F * m_orbit.distance * halfFovTan, c_minHeight2D, c_maxHeight2D);
    }
    else
    {
        // From the front, as the 2D view was: looking along +Z at the plane's point at the view's centre.
        m_orbit.target = {m_center2D.x, m_center2D.y, 0.0F};
        m_orbit.yaw = 0.0F;
        m_orbit.pitch = 0.0F;
        m_orbit.distance = m_height2D / (2.0F * halfFovTan);
        m_orbit.spin = false;
        m_fly = Math::flyFrom(Math::orbitTransform(m_orbit), m_fly.speed);
        m_flying = m_mode == CameraMode::Fly;
    }
    m_2d = twoD;
}

void EditorCamera::setViewportHeight(float pixels)
{
    m_viewportHeight = std::max(pixels, 1.0F);
}

void EditorCamera::update2D(const Math::CameraInput& input, float deltaSeconds)
{
    // A drag moves the plane with the cursor: one pixel is the view's height over the viewport's.
    const float perPixel = m_height2D / m_viewportHeight;
    if (input.leftDrag || input.middleDrag || input.rightDrag)
    {
        m_center2D.x -= input.mouseDelta.x * perPixel;
        m_center2D.y += input.mouseDelta.y * perPixel; // the mouse's y runs down, the world's up
    }
    // WASD while the right button is held, as in 3D: a view's height per second (four with Shift).
    if (input.rightDrag)
    {
        const float speed = m_height2D * (input.fast ? 4.0F : 1.0F) * deltaSeconds;
        m_center2D.x += input.move.x * speed;
        m_center2D.y += (input.move.z + input.move.y) * speed; // W and E up, S and Q down
    }
    // Each wheel notch away zooms in by 15 %.
    if (input.wheel != 0.0F)
    {
        m_height2D = std::clamp(m_height2D * std::pow(0.85F, input.wheel), c_minHeight2D, c_maxHeight2D);
    }
}
} // namespace Meow2::Editor
