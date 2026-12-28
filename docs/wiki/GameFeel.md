# Game feel: slow motion and camera shake

What makes a hit feel like a hit: the picture shakes, and time stands still for an instant. Both are started from [scripts](Scripting.md), end by themselves, and stop when the game stops.

```lua
function Ship:explode()
    scene.spawn(self.explosion, { position = self.entity:position() })
    camera.shake(1, { position = self.entity:position(), radius = 80, seconds = 0.8 })
    time.slow(0.2, 0.4)                        -- a fifth of the speed for 0.4 s, then smoothly back
end
```

In C#: `Camera.Shake(1, new Record { { "position", Entity.Position() }, { "radius", 80 } })` and `Time.Slow(0.2, 0.4)`.

## Camera shake

`camera.shake(strength, options)`:

| Option | Default | Meaning |
|---|---|---|
| `strength` | (needed) | 0 to 1. 0.3 is a hit, 1 an explosion next to the camera |
| `seconds` | 0.5 | How long it takes to die down |
| `frequency` | 15 | Changes of direction per second: 5 sways like a ship, 25 rattles like an engine |
| `position` | none | Where it comes from: it gets weaker with the camera's distance. Without it, it's as strong everywhere |
| `radius` | 50 | With a `position`: how many metres it reaches |

- **Shakes add up**, but never past strength 1, so ten explosions don't throw the camera about. The picture moves with the *square* of the strength: small ones stay subtle, big ones hit.
- **Only the picture shakes.** The camera's entity stays where it is, so aiming, physics and scripts that read its position aren't disturbed. The editor's own view doesn't shake, only the Game window.
- A perspective camera turns but doesn't move, so it can't be pushed through a wall. A 2D camera slides and tilts a little.
- It runs in real time: a freeze frame still shakes.

## Slow motion

| Function | What it does |
|---|---|
| `time.slow(scale, seconds, fade)` | Runs the game at `scale` (0 to 1) for `seconds`, then back to normal over `fade` seconds (0.2 if left out) |
| `time.setScale(scale, fade)` | Runs it at `scale` until it's set again, for a "bullet time" button or a pause menu; changes over `fade` seconds (at once if left out) |
| `time.scale()` | How fast it runs now |
| `time.realDelta()` | The seconds that really passed, for what mustn't slow down |

All seconds here are real ones. When several slow-downs overlap, the slowest wins, so a freeze frame inside a slow-motion scene doesn't end it. A new scene starts at normal speed. Faster than normal isn't possible: physics gets less stable with longer steps.

**A freeze frame** is `time.slow(0, 0.05)`: 50 ms on a sword's hit is enough to feel.

| Slows down | Keeps its speed |
|---|---|
| Physics, scripts (their `dt`), behaviour trees, navigation, animation, particles, trails | The game UI, camera shake, sounds |

Below a speed of 0.01 the game counts as frozen: `onFixedUpdate` isn't called, and `onUpdate` is, with a `dt` of 0. Divide by `dt` with care. Keys pressed meanwhile reach the first `onFixedUpdate` after it.

For muffled sound in slow motion, change a bus's low-pass filter ([Audio](Audio.md)).

## How it works

- **`Time::TimeScale`** (owned by `Game::GameSession`) turns real seconds into the game's. The [fixed step](GameLoop.md) still runs 60 times a second, each step *shorter*. The usual way, fewer steps of the same length, needs positions interpolated between steps to look smooth: at a tenth of the speed physics would move 6 times a second. Shorter steps are smooth by themselves, and stable, since only long steps make physics unstable. The price is that a slowed game isn't step for step the same as one at normal speed.
- **`Scene::CameraShake`** (owned by `Game::GameWorld`) is added in `GameWorld::gameCamera()`, the last thing before drawing. Its movement is smooth noise over time, one curve per axis, rather than a new random place each frame: that would look different at every frame rate, and could hardly be seen at a high one.

## Tests

| Test | Checks |
|---|---|
| `Core.TimeScale.*` | holding, fading back, the slowest wins, freezing, `setScale` |
| `Scene.CameraShake.*` | dying down, distance, the limit, smoothness, 2D cameras |
| `Game.GameSessionTest.SlowMotionAndCameraShake` | steps and frames get shorter, a freeze stops steps, only the drawn camera shakes, a new session starts afresh |
| `Scripting.*FeelTest.ScriptsSlowTimeAndShakeTheCamera` | the script functions in Lua and C#, and what they refuse |
