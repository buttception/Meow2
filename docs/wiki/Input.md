# Input

`InputSystem` holds the engine's keyboard, mouse and gamepad state. **Input sources** (SDL in Player and Renderer, Qt in the editor's viewport) translate their backend's events into engine input and submit it. Gameplay **polls** the state, and code that cares about a *change* (UI, rebinding, "gamepad connected") subscribes to **input events** on the [EventBus](Events.md).

- Headers:
  - `#include <Meow2/Platform/Input/InputSystem.h>`: `InputSystem`
  - `#include <Meow2/Platform/Input/InputTypes.h>`: `Key`, `MouseButton`, `GamepadButton`, `GamepadAxis`, `GamepadId`
  - `#include <Meow2/Platform/Input/InputEvents.h>`: what sources submit, and the bus events
  - `#include <Meow2/Platform/Input/InputControls.h>`: one key, button, trigger or stick direction by name
  - `#include <Meow2/Platform/Input/InputActions.h>`: named actions with their controls, and rebinding
  - `#include <Meow2/Platform/Input/SdlInputSource.h>`, `SdlGamepadSource.h`: the SDL sources
- Namespace: `Meow2::Input`.
- Status: ✅ M2 (#89, SDL sources #91). Player and Renderer get keyboard, mouse and gamepads from SDL. The editor's viewports get keyboard and mouse from Qt (`QtInputSource`, #214), and gamepads from SDL. Named actions, the mouse lock and rumble: M17 (#345).

```
Player / Renderer:   SDL events ───► SdlInputSource   ─┐
Editor viewport:     Qt events  ───► QtInputSource    ─┼─► InputSystem::submit(InputEvent)
All three:           SDL gamepads ─► SdlGamepadSource ─┘            │
                                                                    ├─► polling: isDown, wasPressed, mouseDelta, axis, …
                                                                    └─► bus events: KeyPressed, MouseMoved, GamepadConnected, …
```

## Polling (gameplay)

```cpp
using namespace Meow2::Input;

// fixedUpdate (physics, gameplay): use the latched edges, then end the step
if (input.fixedWasPressed(Key::Space)) { jump(); }
if (input.isDown(Key::W)) { moveForward(dt); }
input.endFixedStep();

// update (camera, UI): frame edges and per-frame deltas
camera.rotate(input.mouseDelta());
if (input.wasPressed(Key::Escape)) { openMenu(); }
for (const GamepadId pad : input.connectedGamepads())
{
    steer(input.axis(pad, GamepadAxis::LeftX));
}
```

| Query | Meaning |
|---|---|
| `isDown(Key)` / `isDown(MouseButton)` / `isDown(pad, GamepadButton)` | held now |
| `wasPressed(…)` / `wasReleased(…)` | went down / up **this frame** (for `update`) |
| `mouseButtonEdges()` | every mouse press and release of the frame, in order, each with where the mouse was: the flags above can't tell two quick clicks in one frame from one (the game UI uses this) |
| `fixedWasPressed(…)` / `fixedWasReleased(Key)` | went down / up **since the last `endFixedStep()`** (for `fixedUpdate`) |
| `mousePosition()` | in the window's client area, desktop units |
| `mouseDelta()` / `wheelDelta()` | summed over the frame |
| `connectedGamepads()`, `axis(pad, axis)` | sticks -1..1, triggers 0..1, no dead zone |

**Keys are physical positions.** `Key` values are USB HID usage IDs (the numbers SDL's scancodes use): `Key::W` is the key where W is on a US keyboard, which is Z on a French one, so WASD movement works on every layout. Typed **text** comes separately, as `TextEntered`, after the layout and IME.

## Controls and actions

An **input control** (`InputControl`) is one thing a player can press or push, with a name people can read:

| Kind | Names |
|---|---|
| Keys | `W`, `Space`, `LeftShift`, `Up`, … (the `Key` values) |
| Mouse | `MouseLeft`, `MouseRight`, `MouseMiddle`, `WheelUp`, `WheelDown`, … |
| Gamepad buttons | `PadSouth` (A on Xbox, Cross on PlayStation), `PadStart`, … |
| Triggers and sticks | `PadRightTrigger`, `PadLeftStickUp`, … one per direction |

`controlName()` and `controlFromName()` convert (any case); `input.controls` lists them all in the editor. Every control answers the same questions: `isDown`, `wasPressed`, `wasReleased` and `value` (0 to 1). A trigger or stick direction counts as down from half way. A gamepad control reads whichever connected gamepad is pushed furthest.

An **input action** (`InputAction`) is what the player means, "Fire", with the controls that do it and a dead zone:

- Any of its controls does it. Holding one and pressing another isn't a second press, and it's released when the last is let go.
- The **dead zone** (0.2 by default) is how far a stick or trigger moves before it counts, because sticks don't rest at exactly 0. Past it the value starts from 0 again, so slow movements stay possible.
- A name is letters, digits and `_`, and not a control's name: scripts ask for both with the same functions.

**The project's actions** are edited in the editor's Input window (Windows → Input) and kept in the project file, which ships inside the game's package:

```toml
[[actions]]
name = "Fire"
controls = ["MouseLeft", "PadRightTrigger"]
```

**Rebinding:** `InputActions` keeps the player's controls apart from the game's own, so `resetControls()` can go back and an update of the game that adds actions loses nothing. Scripts do it with `input.setControls`; `input.pressedControl()` names what was just pressed, for a "press a key" screen. Meow2Player keeps the player's choices in its settings (`controls.Fire = "F, PadSouth"`); in the editor they last until Stop. A choice this version doesn't know is skipped with a warning.

## Aiming with the mouse

`input.lockMouse(true)` in a script (`InputSystem::setMouseLockWanted()`) hides the mouse and holds it in the game, so it can move endlessly; `input.mouseDelta()` says how far it moved. The `InputSystem` only records the wish, because it knows no window:

- **Meow2Player** applies it to its window (`Window::setMouseLocked()`, SDL's relative mouse mode).
- **The editor** holds the cursor in the middle of the game view, only while that has focus. **Escape gives it back** (the game hears the key too), and a click on the game view takes it again.
- Game UI doesn't react to a locked mouse. Unlock it to show a menu.
- It ends when the game does, whatever the script left.

In `onFixedUpdate`, `mouseDelta()` and `wheel()` give what moved since the last fixed step, so no movement is lost or counted twice.

## Rumble

`input.rumble(low, high, seconds)` shakes the gamepad used last: `low` is the heavy motor (impacts, engines), `high` the light one (clicks, gunfire). Nothing happens when the player last used the keyboard or mouse. A new rumble replaces the last, one lasts at most 10 seconds, and it stops with the game.

## Why there are two kinds of edges

`fixedUpdate` runs 0..n times per frame ([GameLoop](GameLoop.md)), so frame edges don't fit it:
- On a fast frame with **no** fixed step, a tap would be gone by the next frame and the jump lost.
- On a slow frame with **three** fixed steps, each step would see the same press, so three jumps.

The **fixed-step latch** solves both: `fixedWasPressed` stays set from the press until the next `endFixedStep()`, which the app calls after each `fixedUpdate`. So the first step after a press sees it exactly once. Tests `FixedLatchSurvivesZeroSteps` and `FixedLatchSeenOnce` check exactly these two cases.

## Bus events

`beginFrame()` enqueues these after updating the state; they arrive at the loop's first `dispatchQueued()`.

| Event | When |
|---|---|
| `KeyPressed{key, repeat}` | key down; `repeat` for the OS's auto-repeat while held (not a new press for polling) |
| `KeyReleased{key}` | key up |
| `MouseButtonChanged{button, down, x, y}` | button down/up, with the position |
| `MouseMoved{x, y, dx, dy}` | once per frame if the mouse moved, summed |
| `MouseWheelScrolled{x, y}` | once per frame if the wheel turned, summed |
| `TextEntered{text}` | typed text (UTF-8) |
| `GamepadConnected{gamepad, name}` / `GamepadDisconnected{gamepad}` | a pad appeared / went away (its state is cleared) |
| `GamepadButtonChanged{gamepad, button, down}` | pad button down/up |

## Using it in an app

```cpp
Meow2::Input::InputSystem input{events};
// after the Platform (and destroyed before it):
const Meow2::Input::SdlInputSource keyboardAndMouse{*platform, input};
Meow2::Result<Meow2::Input::SdlGamepadSource> gamepads = Meow2::Input::SdlGamepadSource::create(*platform, input, log);
if (!gamepads) { /* warn; the app runs without gamepads */ }
Meow2::Time::GameLoop loop{clock, events, loopDesc,
    {.pumpEvents = [&] { platform.pumpEvents(); input.beginFrame(); },   // sources submit during the pump
     .fixedUpdate = [&](double dt) { game.fixedUpdate(dt); input.endFixedStep(); },
     .update = [&](double dt) { game.update(dt); }}};
```

- **Focus loss:** when another window has focus, the OS doesn't send releases for keys let go meanwhile. Player and Renderer call `input.releaseAll()` on `WindowFocusChanged{focused = false}`, so no key stays stuck.
- **Main thread only.** Sources run on the main thread, inside the pump.

## How it works

- **Queue, then apply.** `submit()` only queues. `beginFrame()` applies the queue in order, so the state is the same for every system all frame, and a press + release in one frame (a quick tap) still sets both edges.
- **Bitsets.** Keys (256), mouse buttons and each gamepad's buttons are a set of bitsets: held, pressed, released, fixed pressed, fixed released. A press for a key that's already down, or a release for one that isn't, changes nothing.
- **Gamepads** are kept in a small vector by `GamepadId`. Input for an id that isn't connected is ignored, and disconnecting drops its state.
- **Raw input is a `std::variant`** of plain structs, applied with `std::visit`. No virtual interfaces: sources are translators that hold an `InputSystem&` (techstack.md §9).

## The SDL sources

`Platform::pumpEvents()` gives every SDL event that isn't a window event to the registered sources (each registers in its constructor and unregisters in its destructor), and they translate:

| SDL | Engine |
|---|---|
| `KEY_DOWN`/`KEY_UP` (scancode, `repeat`) | `KeyInput`: the scancode **is** the `Key` value (both are HID usage IDs; checked with `static_assert`) |
| `MOUSE_MOTION` (`x`, `y`, `xrel`, `yrel`) | `MouseMotionInput` |
| `MOUSE_BUTTON_*` 1..5 | `MouseButtonInput`: Left, Middle, Right, X1, X2 |
| `MOUSE_WHEEL` | `MouseWheelInput`, negated when SDL says `FLIPPED` (natural scrolling), so +y is always away from the user |
| `TEXT_INPUT` | `TextInput`. SDL only sends text while text input is switched on; that comes with the first text field |
| `GAMEPAD_ADDED`/`REMOVED` | the pad is opened/closed; `GamepadConnection` with its name. `GamepadId` = SDL's joystick instance id |
| `GAMEPAD_BUTTON_*`, `GAMEPAD_AXIS_MOTION` | `GamepadButtonInput`, `GamepadAxisInput` (same order as SDL's standard layout; sticks −1..1, triggers 0..1) |

- **Gamepads are optional.** `SdlGamepadSource::create()` starts SDL's gamepad subsystem and returns an error if it can't; Player and Renderer then log a warning and run without gamepads. Pads already plugged in when it starts are reported like new ones.
- **Destroy the sources before the Platform** (it asserts that no source is still registered). Declaring them after it in `main` does that.
- **In the editor**, which has no `Platform`, `SdlGamepadSource::createStandalone()` starts only SDL's gamepad part and `update()` reads it each frame. The headless editor has no gamepads.
- **Tests** push SDL events by hand (`SDL_PushEvent`) and attach an **SDL virtual gamepad** (`SDL_AttachVirtualJoystick`), so the gamepad path is tested without hardware, on CI too. A real pad plugged into the test machine shows up as well; the test looks for its virtual pad by id.

## The Qt source

The editor feeds the same `InputSystem` from Qt: `QtInputSource` (editor code, `Meow2Editor/src/Viewports/`; Qt never enters the engine) is an event filter on the editor's two viewport widgets ([Editor → Viewports](Editor.md#viewports)).

| Qt | Engine |
|---|---|
| `KeyPress`/`KeyRelease` (`nativeScanCode()`, `isAutoRepeat()`) | `KeyInput`: the **physical** key from the native scan code: Windows scan code set 1 (`keyFromWindowsScanCode`, 0x100 marks the E0-prefixed keys), X11's evdev codes + 8 (`keyFromEvdevCode`); the Qt key only where there's no native code (`keyFromQt`) |
| the key event's `text()` | `TextInput` |
| `MouseMove` | `MouseMotionInput`, the delta from the last position |
| `MouseButtonPress`/`Release` | `MouseButtonInput`: Left, Middle, Right, X1, X2 |
| `Wheel` | `MouseWheelInput`, `angleDelta / 120` (one notch = 1) |

- **Only while a viewport has focus.** A click focuses it; events for an unfocused viewport are ignored, so typing in a dock never moves the camera. `activeViewport()` says which viewport's camera the input drives.
- **Focus lost → everything released.** Every key and button still held gets a release, so a key held while clicking a dock doesn't stay down.
- **Events go on to Qt** (the filter returns false), so Qt shortcuts still fire. Editor actions (undo, F to frame) are Qt shortcuts that issue commands and never read the `InputSystem` (techstack.md §9).
- **Tests** send Qt events to a viewport on the offscreen platform (`Editor.QtInputSourceTest.*`) and check the scan-code tables (`Editor.QtInputSourceKeys.MapsNativeScanCodes`).

## Not yet

- Telling gamepads apart, for several players on one screen: scripts read all of them as one.
- The mouse's position in scripts; game UI gets clicks as events ([GameUi](GameUi.md)).

See also: techstack.md §9, [GameLoop](GameLoop.md), [Events](Events.md), [Window](Window.md).

## Implementation summary

- `SdlInputSource` (keyboard, mouse, text) and `SdlGamepadSource` (`create()` → `Result`, opens pads on `GAMEPAD_ADDED`, `GamepadId` = SDL joystick id) in `src/Platform/Input/Sdl/`; `Platform::pumpEvents()` passes non-window SDL events to registered handlers. Tested with pushed SDL events and an SDL virtual gamepad.
