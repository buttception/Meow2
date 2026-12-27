#pragma once

/// @file
/// @brief InputSystem: the engine's input state. Sources submit raw input; gameplay polls; changes go on the bus.
///
/// @code
/// Meow2::Input::InputSystem input{events};
/// // per frame (in the game loop's pumpEvents phase):
/// platform.pumpEvents();   // SDL events -> SdlInputSource -> input.submit(...)
/// input.beginFrame();      // applies them; bus events are dispatched right after
/// // in fixedUpdate:
/// if (input.fixedWasPressed(Meow2::Input::Key::Space)) { jump(); }
/// input.endFixedStep();
/// // in update:
/// camera.rotate(input.mouseDelta());
/// @endcode
/// @see techstack.md §9, docs/wiki/Input.md

#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Platform/Input/InputControls.h>
#include <Meow2/Platform/Input/InputEvents.h>
#include <Meow2/Platform/Input/InputTypes.h>

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Input
{
/// @brief A 2D value: a position or movement in desktop units, or scroll in notches. Plain data.
struct Vec2
{
    float x = 0.0F; ///< Horizontal component.
    float y = 0.0F; ///< Vertical component.

    /// @brief Equal when both components are.
    friend bool operator==(const Vec2&, const Vec2&) = default;
};

/// @brief One mouse button going down or up, where the mouse was then (InputSystem::mouseButtonEdges()). Plain data.
struct MouseButtonEdge
{
    MouseButton button = MouseButton::Left; ///< Which button.
    bool down = false;                      ///< Pressed (`true`) or released.
    Vec2 position{};                        ///< The mouse position at that moment, in desktop units.
};

/// @brief Since when a press, a release or a movement counts.
enum class InputStep : std::uint8_t
{
    Frame, ///< Since the last beginFrame(); for `update`.
    Fixed, ///< Since the last endFixedStep(); for `fixedUpdate`.
};

/// @brief How hard a gamepad should shake, for SdlGamepadSource::update(). Plain data.
struct RumbleRequest
{
    GamepadId gamepad = 0; ///< Which gamepad.
    float low = 0.0F;      ///< The heavy, low motor, 0..1.
    float high = 0.0F;     ///< The light, high motor, 0..1.
    float seconds = 0.0F;  ///< For how long, 0..c_maxRumbleSeconds.
};

/// @brief The longest one rumble lasts, in seconds.
inline constexpr float c_maxRumbleSeconds = 10.0F;

/// @brief Keeps the current state of keys, mouse and gamepads, built from the raw input that sources submit.
///
/// **Per frame:** input sources call submit() while the platform pumps; beginFrame() then applies everything in
/// order, updates the state, records the frame's edges (wasPressed/wasReleased) and enqueues the bus events
/// (InputEvents.h). Nothing changes between two beginFrame() calls, so every system sees the same input all frame.
///
/// **Two kinds of edges:**
/// - wasPressed()/wasReleased(): happened since the last beginFrame(); for `update` (variable step).
/// - fixedWasPressed()/fixedWasReleased(): **latched** since the last endFixedStep(); for `fixedUpdate`. The app
///   calls endFixedStep() after each fixedUpdate, so a press made in a frame with no fixed step waits for the next
///   one (never lost), and when a frame runs several steps only the first sees it (never doubled).
///
/// A press and release within the same frame (a quick tap) shows up as both edges, while isDown() is `false`.
/// Auto-repeat key-downs are sent as KeyPressed with `repeat` set but don't create a new edge.
/// @par Thread safety
/// Not thread-safe; main thread only (input sources run on the main thread).
/// @par Lifetime
/// The EventBus must outlive the InputSystem.
class InputSystem
{
public:
    /// @brief Creates an input state with nothing held and no gamepads.
    /// @param events Where beginFrame() enqueues the bus events. Must outlive the InputSystem.
    explicit InputSystem(Events::EventBus& events);

    /// @brief Queues raw input from a source; applied by the next beginFrame().
    /// @param event What the source saw.
    void submit(InputEvent event);

    /// @brief Applies the queued input in order, updates the state and edges, and enqueues the bus events.
    ///
    /// Call once per frame, after the platform pump and before EventBus::dispatchQueued().
    void beginFrame();

    /// @brief Clears the fixed-step edges. Call after each fixedUpdate step.
    void endFixedStep();

    /// @brief Queues a release for every held key and mouse button, e.g. when the window loses focus (the OS
    ///        doesn't send releases for keys let go while another window has focus).
    void releaseAll();

    /// @brief Whether a key is held.
    /// @param key The key.
    /// @return `true` while it's down.
    [[nodiscard]] bool isDown(Key key) const;

    /// @brief Whether a key went down since the last beginFrame() (auto-repeat doesn't count).
    /// @param key The key.
    /// @return `true` for the one frame it was pressed in.
    [[nodiscard]] bool wasPressed(Key key) const;

    /// @brief Whether a key went up since the last beginFrame().
    /// @param key The key.
    /// @return `true` for the one frame it was released in.
    [[nodiscard]] bool wasReleased(Key key) const;

    /// @brief Whether a key went down since the last endFixedStep(); use in fixedUpdate.
    /// @param key The key.
    /// @return `true` until the next endFixedStep().
    [[nodiscard]] bool fixedWasPressed(Key key) const;

    /// @brief Whether a key went up since the last endFixedStep(); use in fixedUpdate.
    /// @param key The key.
    /// @return `true` until the next endFixedStep().
    [[nodiscard]] bool fixedWasReleased(Key key) const;

    /// @brief Whether a mouse button is held.
    /// @param button The button.
    /// @return `true` while it's down.
    [[nodiscard]] bool isDown(MouseButton button) const;

    /// @brief Whether a mouse button went down since the last beginFrame().
    /// @param button The button.
    /// @return `true` for the one frame it was pressed in.
    [[nodiscard]] bool wasPressed(MouseButton button) const;

    /// @brief Whether a mouse button went up since the last beginFrame().
    /// @param button The button.
    /// @return `true` for the one frame it was released in.
    [[nodiscard]] bool wasReleased(MouseButton button) const;

    /// @brief Whether a mouse button went down since the last endFixedStep(); use in fixedUpdate.
    /// @param button The button.
    /// @return `true` until the next endFixedStep().
    [[nodiscard]] bool fixedWasPressed(MouseButton button) const;

    /// @brief Every mouse button press and release the last beginFrame() applied, in the order they happened.
    ///
    /// The frame's flags (wasPressed(), wasReleased()) say only *whether* a button went down or up: two quick clicks
    /// within one frame look like one, and a release followed by a new press looks like a press then a release.
    /// Code that must see every click (the game UI) walks these instead.
    /// @return The changes; valid until the next beginFrame().
    [[nodiscard]] std::span<const MouseButtonEdge> mouseButtonEdges() const
    {
        return m_mouseButtonEdges;
    }

    /// @brief Everything typed in the last frame, in order (also published as TextEntered events).
    /// @return UTF-8; empty when nothing was typed.
    [[nodiscard]] std::string_view typedText() const
    {
        return m_typedText;
    }

    /// @brief The mouse position after the last beginFrame().
    /// @return Position in the window's client area, in desktop units.
    [[nodiscard]] Vec2 mousePosition() const;

    /// @brief Total mouse movement in the last frame.
    /// @return Movement in desktop units; (0, 0) when the mouse didn't move.
    [[nodiscard]] Vec2 mouseDelta() const;

    /// @brief Total wheel scroll in the last frame.
    /// @return Notches; positive y is away from the user.
    [[nodiscard]] Vec2 wheelDelta() const;

    /// @brief The gamepads connected now, in the order they appeared.
    /// @return Their ids.
    [[nodiscard]] std::span<const GamepadId> connectedGamepads() const;

    /// @brief Whether a gamepad button is held.
    /// @param gamepad The gamepad; an unknown id has nothing held.
    /// @param button  The button.
    /// @return `true` while it's down.
    [[nodiscard]] bool isDown(GamepadId gamepad, GamepadButton button) const;

    /// @brief Whether a gamepad button went down since the last beginFrame().
    /// @param gamepad The gamepad.
    /// @param button  The button.
    /// @return `true` for the one frame it was pressed in.
    [[nodiscard]] bool wasPressed(GamepadId gamepad, GamepadButton button) const;

    /// @brief Whether a gamepad button went down since the last endFixedStep(); use in fixedUpdate.
    /// @param gamepad The gamepad.
    /// @param button  The button.
    /// @return `true` until the next endFixedStep().
    [[nodiscard]] bool fixedWasPressed(GamepadId gamepad, GamepadButton button) const;

    /// @brief A gamepad axis's value.
    /// @param gamepad The gamepad; an unknown id reads 0.
    /// @param axis    The axis.
    /// @return -1..1 for sticks, 0..1 for triggers (no dead zone applied).
    [[nodiscard]] float axis(GamepadId gamepad, GamepadAxis axis) const;

    /// @brief Whether a control is held, on any connected gamepad for a gamepad's.
    ///
    /// Sticks and triggers count as held from half way, and until they are back below 0.4, so one resting near the
    /// middle doesn't flicker. The wheel can't be held: a turn counts as held for the frame (or fixed step) it's in.
    /// @param control The control.
    /// @param step    Only matters for the wheel.
    /// @return `true` while it's down.
    [[nodiscard]] bool isDown(InputControl control, InputStep step = InputStep::Frame) const;

    /// @brief Whether a control went down.
    /// @param control The control.
    /// @param step    Since when.
    /// @return `true` if it did.
    [[nodiscard]] bool wasPressed(InputControl control, InputStep step = InputStep::Frame) const;

    /// @brief Whether a control went up; also when its gamepad was unplugged while it was held.
    /// @param control The control.
    /// @param step    Since when.
    /// @return `true` if it did.
    [[nodiscard]] bool wasReleased(InputControl control, InputStep step = InputStep::Frame) const;

    /// @brief How far a control is pushed: the furthest of all connected gamepads for a gamepad's.
    /// @param control The control.
    /// @param step    Only matters for the wheel.
    /// @return 0..1, without a dead zone; 0 or 1 for keys and buttons.
    [[nodiscard]] float value(InputControl control, InputStep step = InputStep::Frame) const;

    /// @brief The first control pressed in the last frame, for "press a key" when the player chooses controls.
    /// @return The control; nothing when none was pressed.
    [[nodiscard]] std::optional<InputControl> pressedControl() const;

    /// @brief Total mouse movement.
    /// @param step Frame: in the last frame. Fixed: since the last endFixedStep(), so none is lost or seen twice.
    /// @return Movement in desktop units, +x right, +y down.
    [[nodiscard]] Vec2 mouseDelta(InputStep step) const;

    /// @brief Total wheel scroll.
    /// @param step Frame: in the last frame. Fixed: since the last endFixedStep().
    /// @return Notches; positive y is away from the user.
    [[nodiscard]] Vec2 wheelDelta(InputStep step) const;

    /// @brief Whether the player last used a gamepad rather than the keyboard and mouse, to show the right hints.
    /// @return `true` after a gamepad's button or a clear push of a stick or trigger, until a key, a click or a clear
    ///         movement of the mouse.
    [[nodiscard]] bool usingGamepad() const
    {
        return m_usingGamepad;
    }

    /// @brief The gamepad used last.
    /// @return Its id; the first connected one when none was used yet; 0 without any.
    [[nodiscard]] GamepadId lastGamepad() const;

    /// @brief Says whether the game wants the mouse: hidden and held in the game's view, so only its movement counts.
    ///
    /// The app carries it out (Player: SDL's relative mode; the editor: while the game viewport is used).
    /// @param wanted `true` to lock it, `false` to let it go.
    void setMouseLockWanted(bool wanted)
    {
        m_mouseLockWanted = wanted;
    }

    /// @brief Whether the game wants the mouse locked.
    /// @return What setMouseLockWanted() said last; `false` at first.
    [[nodiscard]] bool mouseLockWanted() const
    {
        return m_mouseLockWanted;
    }

    /// @brief Shakes the gamepad used last (lastGamepad()), replacing its last rumble. Nothing without a gamepad.
    /// @param low     The heavy, low motor, 0..1 (clamped).
    /// @param high    The light, high motor, 0..1 (clamped).
    /// @param seconds For how long, 0..c_maxRumbleSeconds (clamped).
    void rumble(float low, float high, float seconds);

    /// @brief Stops every gamepad's rumble.
    void stopRumble();

    /// @brief Hands over the rumbles asked for since the last call; the gamepad source carries them out.
    /// @return The requests, oldest first.
    [[nodiscard]] std::vector<RumbleRequest> takeRumbles();

private:
    /// @brief Held state and edges for one set of buttons (keys, mouse buttons, one gamepad's buttons).
    template <std::size_t N>
    struct ButtonSet
    {
        std::bitset<N> down;          ///< Held now.
        std::bitset<N> pressed;       ///< Went down this frame.
        std::bitset<N> released;      ///< Went up this frame.
        std::bitset<N> fixedPressed;  ///< Went down since the last fixed step.
        std::bitset<N> fixedReleased; ///< Went up since the last fixed step.

        void set(std::size_t index, bool isDown);
        void clearFrameEdges();
        void clearFixedEdges();
    };

    /// @brief One connected gamepad.
    struct Gamepad
    {
        GamepadId id = 0;                             ///< Its id.
        ButtonSet<c_gamepadButtonCount> buttons{};    ///< Button state.
        ButtonSet<c_halfAxisCount> halfAxes{};        ///< Sticks and triggers as buttons, by InputControl::code.
        std::array<float, c_gamepadAxisCount> axes{}; ///< Axis values.
    };

    void apply(const InputEvent& event);
    /// @brief Notes that a gamepad was used.
    void useGamepad(GamepadId gamepad);
    /// @brief Calls `use` with the button set a control is in and its index there, for each set that has it.
    template <class Use>
    void forEachSet(InputControl control, const Use& use) const;
    [[nodiscard]] Gamepad* findGamepad(GamepadId id);
    [[nodiscard]] const Gamepad* findGamepad(GamepadId id) const;

    Events::EventBus& m_events;
    std::vector<InputEvent> m_queue;
    ButtonSet<c_keyCount> m_keys;
    ButtonSet<c_mouseButtonCount> m_mouseButtons;
    ButtonSet<c_wheelDirectionCount> m_wheel; ///< Turns, pressed and released at once.
    Vec2 m_mousePosition;
    Vec2 m_mouseDelta;
    Vec2 m_wheelDelta;
    Vec2 m_fixedMouseDelta;                          ///< Since the last fixed step.
    Vec2 m_fixedWheelDelta;                          ///< Since the last fixed step.
    std::vector<MouseButtonEdge> m_mouseButtonEdges; ///< This frame's presses and releases, in order.
    std::string m_typedText;                         ///< This frame's typed text.
    std::vector<Gamepad> m_gamepads;
    Gamepad m_unplugged; ///< The releases of gamepads unplugged with something held; nothing in it is ever down.
    std::vector<GamepadId> m_gamepadIds;
    std::vector<RumbleRequest> m_rumbles; ///< Not carried out yet.
    GamepadId m_lastGamepad = 0;          ///< Used last; 0 when none was, or it's gone.
    bool m_usingGamepad = false;          ///< See usingGamepad().
    bool m_mouseLockWanted = false;       ///< See mouseLockWanted().
};
} // namespace Meow2::Input
