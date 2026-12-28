#pragma once

/// @file
/// @brief EditorCamera: the editor viewport's own camera, an orbit with fly on the right mouse button.

#include <Meow2/Math/CameraRig.h>
#include <Meow2/Platform/Input/InputSystem.h>

#include <QString>

namespace Meow2::Editor
{
/// @brief How the editor camera moves without a button held.
enum class CameraMode
{
    Orbit, ///< Left drag turns around a point, middle drag pans, the wheel zooms; right drag flies meanwhile.
    Fly    ///< WASD/QE move, right drag looks, Shift is faster, the wheel changes speed.
};

/// @brief The mode's name for commands and the config: `orbit` or `fly`.
/// @param mode The mode.
/// @return Its name.
[[nodiscard]] QString cameraModeName(CameraMode mode);

/// @brief The camera input of a frame, from the InputSystem: mouse delta and wheel, buttons, WASD/QE and Shift. A
///        left drag counts only with Alt held, so a plain left click is free to select.
/// @param input The input system, after its beginFrame().
/// @return The input for the rigs.
[[nodiscard]] Math::CameraInput cameraInputFrom(const Input::InputSystem& input);

/// @brief The editor viewport's camera: the engine's orbit and fly rigs (Math/CameraRig.h), switched without jumps.
///
/// In Orbit mode, holding the right button flies (WASD while looking around, as in Unreal), and letting go orbits
/// again around the point ahead. focus() frames a sphere, e.g. the scene's bounds (and later the selection).
/// @par Thread safety
/// Not thread-safe; GUI thread only.
class EditorCamera
{
public:
    /// @brief A camera framing a 10 m scene around the origin, in Orbit mode.
    EditorCamera();

    /// @brief Moves the camera by a frame's input.
    /// @param input        The frame's input (cameraInputFrom()); empty when the viewport doesn't have focus.
    /// @param deltaSeconds The frame's length.
    void update(const Math::CameraInput& input, float deltaSeconds);

    /// @brief Frames a sphere: orbits its centre from the front, far enough to see all of it.
    /// @param center Its centre.
    /// @param radius Its radius; > 0.
    void focus(const Math::Vec3& center, float radius);

    /// @brief Moves the camera and what it looks at by the same amount, e.g. along with an entity it follows. It keeps
    ///        looking the same way, from as far; in 2D it moves in the plane.
    /// @param offset How far, in world units.
    void shift(const Math::Vec3& offset);

    /// @brief Applies a frame's input while following an entity: a turning drag (Alt + left, or right, which looks
    ///        around otherwise) circles what the camera looks at, in Fly mode too, and the wheel zooms.
    /// @param input        The frame's input; one that movedBy() says yes to belongs in update() instead.
    /// @param deltaSeconds The frame's length.
    void circle(const Math::CameraInput& input, float deltaSeconds);

    /// @brief Whether an input takes the camera away from what it looks at: panning, or the movement keys while flying
    ///        (the right button held, or Fly mode). Turning and the wheel don't.
    /// @param input The frame's input.
    /// @return True when it does.
    [[nodiscard]] bool movedBy(const Math::CameraInput& input) const;

    /// @brief Changes the mode, keeping where the camera is and where it looks.
    /// @param mode The new mode.
    void setMode(CameraMode mode);

    /// @brief The mode.
    /// @return Orbit or Fly.
    [[nodiscard]] CameraMode mode() const
    {
        return m_mode;
    }

    /// @brief Where the camera is and which way it looks.
    /// @return Its transform.
    [[nodiscard]] Math::Transform transform() const;

    /// @brief The lens: the default one with a near plane suited to the framed size; in 2D, orthographic, the view's
    ///        height in world units.
    /// @return The lens.
    [[nodiscard]] Math::CameraLens lens() const;

    /// @brief Switches to a 2D scene's view: from the front (looking along +Z), orthographic; drags pan, the wheel
    ///        zooms, focus() centres. Switching keeps the framing: the 2D view is centred on what the orbit looked
    ///        at and as high as the perspective view showed there, and back in 3D the orbit looks at the 2D view's
    ///        centre from the front, from as far as shows the same height. Cheap to call every frame (only a change
    ///        does anything).
    /// @param twoD Whether to show the 2D view.
    void set2D(bool twoD);

    /// @brief Whether it shows the 2D view (set2D()).
    /// @return True in 2D.
    [[nodiscard]] bool is2D() const
    {
        return m_2d;
    }

    /// @brief The viewport's height, so a 2D pan moves the plane exactly with the cursor.
    /// @param pixels Its height in pixels.
    void setViewportHeight(float pixels);

    /// @brief Turns the camera to look along a direction, around the point it looks at and from as far, e.g. from +X
    ///        towards −X (the view-axis gizmo). Straight up or down stops just short, at the rigs' pitch limit.
    /// @param forward The direction to look in (need not be unit length; zero does nothing).
    void viewAlong(const Math::Vec3& forward);

    /// @brief Whether it's flying now: Fly mode, or the right button held in Orbit mode (WASD moves it then, so
    ///        letter shortcuts such as the gizmo's W/E/R must not fire).
    /// @return True while flying.
    [[nodiscard]] bool flying() const
    {
        return !m_2d && (m_flying || m_mode == CameraMode::Fly);
    }

    /// @brief Whether the last update() turned the camera: the right button held while flying, Alt and the left
    ///        button while orbiting (3D only; 2D drags pan). The cursor is held still then
    ///        (QtInputSource::holdCursor()).
    /// @return True while turning.
    [[nodiscard]] bool turning() const
    {
        return m_turning;
    }

private:
    static constexpr float c_distance2D = 100.0F;  ///< 2D: how far back on −Z the camera stands.
    static constexpr float c_minHeight2D = 0.01F;  ///< 2D: the most it zooms in (view height, world units).
    static constexpr float c_maxHeight2D = 1.0e5F; ///< 2D: the most it zooms out.

    /// @brief A frame of 2D input: pans and zooms.
    void update2D(const Math::CameraInput& input, float deltaSeconds);

    CameraMode m_mode = CameraMode::Orbit;
    Math::OrbitCamera m_orbit;
    Math::FlyCamera m_fly;
    bool m_flying = false;             ///< Flying now: Fly mode, or the right button held in Orbit mode.
    bool m_turning = false;            ///< turning().
    float m_radius = 5.0F;             ///< The size last framed, for the lens and the fly speed.
    bool m_2d = false;                 ///< set2D().
    Math::Vec2 m_center2D{0.0F, 0.0F}; ///< 2D: the point of the plane at the view's centre.
    float m_height2D = 11.0F;          ///< 2D: the view's height in world units.
    float m_viewportHeight = 720.0F;   ///< setViewportHeight().
};
} // namespace Meow2::Editor
