#pragma once

/// @file
/// @brief QtInputSource: Qt's keyboard and mouse events on the editor's viewports → the engine's InputSystem.

#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Platform/Input/InputTypes.h>

#include <cstdint>
#include <optional>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <vector>

class QWidget;

namespace Meow2::Editor
{
/// @brief The engine key for a Windows scan code (set 1), as Qt reports it in QKeyEvent::nativeScanCode(): the code in
///        the low byte, 0x100 for the extended (E0-prefixed) keys.
/// @param scanCode The native scan code.
/// @return The key (USB HID usage), or Key::Unknown for one the engine doesn't name.
[[nodiscard]] Input::Key keyFromWindowsScanCode(std::uint32_t scanCode);

/// @brief The engine key for a Linux evdev key code (`KEY_*` in `linux/input-event-codes.h`). X11 reports these plus
///        8 as its key codes, which is what Qt's xcb platform puts in QKeyEvent::nativeScanCode().
/// @param code The evdev code (the X11 key code minus 8).
/// @return The key, or Key::Unknown.
[[nodiscard]] Input::Key keyFromEvdevCode(std::uint32_t code);

/// @brief The engine key for a Qt key event's native scan code on this platform (Windows set 1, or X11's evdev + 8),
///        falling back to the Qt key for platforms without native codes (offscreen, Wayland without them).
/// @param nativeScanCode QKeyEvent::nativeScanCode(); 0 when there's none.
/// @param qtKey          QKeyEvent::key(), a `Qt::Key`.
/// @return The key; the physical key where a native code exists, so WASD stays WASD on any layout.
[[nodiscard]] Input::Key keyFromQt(std::uint32_t nativeScanCode, int qtKey);

/// @brief The engine button for a Qt mouse button.
/// @param button The Qt button.
/// @return The button, or nothing for one the engine doesn't name.
[[nodiscard]] std::optional<Input::MouseButton> mouseButtonFromQt(Qt::MouseButton button);

/// @brief Forwards keyboard and mouse events from the editor's viewports to the InputSystem (techstack.md §9).
///
/// It's an event filter on each viewport widget: keys, text, mouse buttons, motion and the wheel reach the
/// InputSystem **only while that viewport has focus**, so typing in a dock never moves the camera. A click on a
/// viewport gives it focus. When a viewport loses focus, every key and button still held is released, so nothing
/// stays stuck down. Events aren't consumed: Qt's shortcuts (Ctrl+Z, F) still work, and editor actions stay editor
/// commands rather than input (techstack.md §9, "editor rule").
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every QObject.
/// @par Lifetime
/// The InputSystem must outlive it; watched widgets may be destroyed first (Qt removes the filter with them).
class QtInputSource final : public QObject
{
public:
    /// @brief A source that forwards to `input`.
    /// @param input  Receives the events (InputSystem::submit()).
    /// @param parent Qt owner, usually the main window.
    explicit QtInputSource(Input::InputSystem& input, QObject* parent = nullptr);

    /// @brief Gives the cursor back if it's still held (holdCursor()).
    ~QtInputSource() override;

    QtInputSource(const QtInputSource&) = delete;            ///< A QObject: not copyable.
    QtInputSource& operator=(const QtInputSource&) = delete; ///< A QObject: not copyable.

    /// @brief Starts forwarding a viewport's events.
    /// @param viewport The viewport widget; it gets a strong focus policy so a click or Tab focuses it.
    void watch(QWidget* viewport);

    /// @brief The viewport that had focus at the last event (or null): whose camera the input drives.
    /// @return The widget, or null.
    [[nodiscard]] QWidget* activeViewport() const
    {
        return m_active;
    }

    /// @brief Holds the cursor still while the camera turns (owner request): hidden, and put back where the button
    ///        was pressed after every move, so a long drag never runs into the screen's edge and the cursor is where
    ///        it was when the button comes up. Motion is still reported, as the distance from there.
    /// @param hold True while the editor camera turns (EditorCamera::turning()); call it every frame. Ignored while
    ///             no viewport has focus.
    void holdCursor(bool hold);

    /// @brief Whether holdCursor() holds it now.
    /// @return True while held.
    [[nodiscard]] bool holdingCursor() const
    {
        return m_holdIn != nullptr;
    }

    /// @brief Locks the cursor into a viewport for a game that aims with the mouse (InputSystem::mouseLockWanted()):
    ///        hidden and held at the viewport's centre, so only its motion counts. Only while that viewport has focus.
    ///        Escape gives it back until the next click into the viewport, so the user can always get out.
    /// @param viewport The viewport to lock it into, or null to give it back; call it every frame.
    void lockCursor(QWidget* viewport);

    /// @brief Whether lockCursor() holds the cursor now.
    /// @return True while locked: false before the viewport has focus, and after Escape.
    [[nodiscard]] bool cursorLocked() const
    {
        return m_locked;
    }

    /// @brief Qt's hook: translates the watched viewports' events.
    /// @param watched The object the event is for.
    /// @param event   The event.
    /// @return Always false: the event goes on to Qt.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Submits a release for every key and button still down (focus lost).
    void releaseAll();

    /// @brief Hides the cursor and keeps it at a point of the active viewport (its coordinates).
    void grabCursor(const QPointF& anchor);

    /// @brief Shows the cursor again if it's held or locked.
    void releaseCursor();

    Input::InputSystem& m_input;
    std::vector<QWidget*> m_viewports;             ///< Watched; not owned.
    QWidget* m_active = nullptr;                   ///< The focused viewport, or null.
    std::vector<Input::Key> m_heldKeys;            ///< Keys pressed and not yet released, to release on focus loss.
    std::vector<Input::MouseButton> m_heldButtons; ///< Buttons likewise.
    QPointF m_lastMouse;                           ///< The last mouse position, for the motion delta.
    bool m_haveMouse = false;                      ///< m_lastMouse is valid.
    QPointF m_pressedAt;                           ///< Where the last button went down, in its viewport.
    QWidget* m_pressedIn = nullptr;                ///< The viewport it went down in, or null.
    QWidget* m_holdIn = nullptr;                   ///< The viewport the cursor is held in, or null.
    QPoint m_holdAt;                               ///< Where it's held, in screen coordinates.
    bool m_locked = false;                         ///< It's held for a game (lockCursor()), not for the camera.
    bool m_lockSuspended = false;                  ///< Escape was pressed: no lock until the next click.
};
} // namespace Meow2::Editor
