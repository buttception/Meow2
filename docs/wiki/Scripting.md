# Scripting

Gameplay code outside the engine: scripts attached to entities, run while the game plays, and reloaded when you save
them, in Lua 5.4 or C# on .NET, side by side, picked per script by its file's extension (owner decision 2026-12-05).
Lua came first (M10 PR 1, #276; physics, properties and `require` in PR 2, #278), C# with M10 PR 3 (#280).

- Public headers: `Meow2/Scripting/ScriptComponents.h`, `ScriptApi.h`, `ScriptScene.h`
- Public headers also: `DotNetLibrary.h` (the process's .NET runtime, created by the app)
- Private code: `src/Scripting/` (language-neutral), `src/Scripting/Lua/` (the Lua runtime), `src/Scripting/DotNet/`
  (the .NET host, and its managed side in `DotNet/Managed/`, a C# project built into `dotnet/` next to the exes)
- Libraries: Lua v5.4.9 and sol2 v3.5.0 (submodules, `meow2_lua`), only included under `src/Scripting/Lua/`
- Options: `MEOW2_SCRIPTING_LUA` (ON); off, `.lua` scripts are reported and skipped. `MEOW2_SCRIPTING_DOTNET` (ON,
  off in the sanitizer presets): needs the .NET 10 SDK to build ([Building](Building.md)); off, `.cs` scripts are
  reported and skipped
- Running C# needs the .NET 10 runtime: on the machine (the SDK brings it), or beside the game, where an
  [exported C# game](Packaging.md#exporting-a-game) has its own, so players install nothing

## Writing a script

A script is a file that returns a table: its functions are the lifecycle, and its other values are defaults every
instance starts with.

```lua
local Spinner = {
    speed = 90, -- degrees a second; each instance can change its own
}

function Spinner:onStart()
    self.turned = 0
    log.info("spinning " .. self.entity:name())
end

function Spinner:onFixedUpdate(dt)          -- every fixed step (1/60 s), before the physics
    if input.wasPressed("Space") then self.speed = -self.speed end
end

function Spinner:onUpdate(dt)               -- every frame
    self.turned = self.turned + self.speed * dt
    local p = self.entity:position()
    self.entity:setPosition(p[1], math.sin(time.seconds()), p[3])
end

function Spinner:onDestroy()                -- at Stop, or when the entity is destroyed
end

return Spinner
```

- **Attach it:** an entity's `Script` component lists script assets (`scripts`, a list of asset IDs). Each listed script
  gets one **instance** per entity: a table of its own with `self.entity`, reading missing keys from the script's
  table. So `self.speed` starts at the script's `speed`, and assigning it changes only this instance.
- **Order:** every instance's `onStart` when Play starts (entities in `EntityId` order, then list order), then each
  fixed step `onFixedUpdate(dt)`, then each frame `onUpdate(dt)`, and `onDestroy` at the end. A function a script
  doesn't define is skipped.
- **Errors** carry the file and line: `project/Assets/Scripts/Spinner.lua:12: attempt to index a nil value`. A script
  that doesn't load makes no instances; an instance whose function raises an error stops (no more calls) and the
  others go on. The error is logged once.
- **Hot reload:** saving the file while playing reloads it within half a second. Instances keep their state (`self`) and
  use the new functions; stopped ones start again. An edit with a syntax error is reported and the old version runs on.

## Properties

A script's top-level values that are flags, numbers, texts or lists of numbers are its **properties**: the defaults
every instance starts with. An entity can start its instance with other values, without a copy of the script:

```lua
local Turret = { range = 12.5, shots = 3, team = "red", armed = true, aim = { 0, 1, 0 }, _cooldown = 1 }
```

- **In the Inspector**, the Script component shows each listed script's properties with their defaults. Editing one
  stores a `name=value` entry in the component's `properties` list (shown bold, with ↺ to go back to the default);
  flags are check boxes. A text that holds an asset's ID, such as the `prefab` a script spawns, shows the asset's name
  in a drop-down; an empty text has a **…** button to pick an asset. Edits are commands, so they undo, and work over MCP (`component.setField Script properties`).
- **In the scene file** the overrides are text, so they merge like everything else:
  `properties = ["range=20", "team=blue"]`. A value reads as its default's kind: `true`/`false`, a whole number (a
  whole-number default takes `5.5` too), a number, the text as it is, or numbers separated by spaces or commas.
- **On Play** each new instance gets its entity's overrides before `onStart`. A value that doesn't read as its kind,
  a name none of the entity's scripts has, or an entry without `=` is reported (Play's warnings, `play.state`) and the
  default stays.
- Names starting with `_` are private: not properties. Tables by name and functions aren't either.
- **`script.describe`** (MCP) lists a script's properties with their kinds (`bool`, `int`, `number`, `string`,
  `numbers`) and defaults, or says why the script doesn't load.

## Modules: require

`require(path)` runs another Lua file once per Play and returns what it returned (`true` when nothing), so scripts share
code and data:

```lua
local mathx = require("lib/mathx")       -- Scripts/lib/mathx.lua, next to this script's folder
local tuning = require("../tuning.lua")  -- a folder up
```

- The path is relative to the **requiring file's folder**, with `/` between folders; `.lua` is added when the last part
  has no extension. It can't go above the project folder, and absolute paths are refused.
- Each file runs once; every script that requires it gets the same value (a shared table). A file that requires itself
  through others is an error, and so is a missing file, with the requiring line:
  `Assets/Scripts/Main.lua:2: require "nope": Assets/Scripts/nope.lua doesn't exist`.
- **Hot reload:** saving a required file reloads every script (their instances keep their state), because each kept
  the old value in a local.

## Physics

Scripts push bodies, query the worlds and hear contacts. A "body" is the one PhysicsScene made for the entity (a
`RigidBody`, or a `Collider` of its own), 3D first, then 2D (`RigidBody2D`, `Collider2D`).

```lua
function Player:onFixedUpdate(dt)
    if input.wasPressed("Space") then self.entity:addImpulse(0, 5) end   -- z may be left out
    local ground = physics.raycast(self.entity:position(), { 0, -1, 0 }, 1.1, self.entity)
    self.grounded = ground ~= nil
end

function Player:onCollisionEnter(other, point, normal)  -- normal: from this entity towards `other`
    if other:name() == "Spikes" then self.entity:setPosition(0, 2, 0) end
end

function Pickup:onTriggerEnter(other) other:destroy() end  -- a sensor Collider
```

- **Bodies:** `addForce(x, y, z)` (newtons, this step: call it every fixed step for a steady push), `addImpulse(x, y, z)`
  (newton-seconds, at once: a jump), `setVelocity(x, y, z)`, `velocity()`. 2D bodies use x and y. An entity without a
  body is an error.
- **Spin:** `addTorque(x, y, z)` (newton-metres, this step), `addAngularImpulse(x, y, z)` (at once),
  `setAngularVelocity(x, y, z)` and `angularVelocity()`, in degrees per second around the world's axes. 2D bodies use
  only z.
- **Characters:** `walk(x, z)` walks an entity's `CharacterController` at a velocity in m/s, until it's called again:
  walls stop it, it climbs steps and falls. `walk(0, 0)` stops it. The script turns the entity itself. `jump()` jumps
  from the ground, `isOnGround()` says whether it stands on something, and `velocity()` is what it really moved at, so
  a character held by a wall reads as slow. `setPosition()` teleports it, through walls: walk with `walk()`. A
  `CharacterController2D` walks along x (`walk(x)`). Leave `playerInput` off, or the keyboard steers it too. An entity
  without a controller is an error.
- **Queries:** `physics.raycast(origin, direction, distance[, ignore][, layers])` returns the first body hit as
  `{entity, point, normal, distance}`, or nil. `physics.sweepSphere(origin, radius, direction, distance, …)` and
  `physics.sweepBox(origin, size, rotation, direction, distance, …)` move a shape along the line instead, so a wide
  beam or a fast shot doesn't slip past an edge. `physics.overlapSphere(center, radius, …)` and
  `physics.overlapBox(center, size, rotation, …)` list the entities in a shape. Sizes are full widths, rotations Euler
  degrees. `physics2d` has `raycast`, `sweepCircle`, `sweepBox`, `overlapCircle` and `overlapBox`, with `{x, y}` and
  one angle. Sensors aren't hit.
- **What a query may hit:** every query ends with `ignore`, one entity to skip, and `layers`, a list of the project's
  [collision layers](Physics.md#layers-in-a-project). Left out (or nil), it hits them all; a name the project doesn't
  have is an error:
  ```lua
  local hit = physics.sweepSphere(muzzle, 0.5, self.entity:forward(), 200, self.entity, { "Enemies", "Rocks" })
  ```
- **Events** after each fixed step's physics, to the scripts of both entities: `onCollisionEnter(other, point, normal)`,
  `onCollisionExit(other)`, `onTriggerEnter(other)` and `onTriggerExit(other)` (both the sensor and the body hear it).
  `other` is nil when that entity is gone, also when an earlier callback of the same step destroyed it (C#:
  `Entity.None`). 3D events come first, then 2D, each in the world's order.
- **Animation events** after each update's animations: `onAnimationEvent(name)` at a moment marked in the editor's Animation window, `onAnimationEnd(name)` when an animation that doesn't loop ends ([Animation](Animation.md#from-scripts)).
- **Lightning** before `onUpdate`: `onLightning(point, strength, nebula)` on what a storm struck ([Nebulas](Nebulas.md#lightning-and-scripts)).
- **Game UI events** before `onUpdate`, to the widget's scripts: `onClick()` for a button, `onValueChanged(value)` for
  a toggle (1 or 0), a slider or a drop-down (the chosen index), `onTextChanged(text)` and `onSubmit(text)` for an
  input field ([GameUi](GameUi.md#input-fields-scroll-views-and-drop-downs)).

## Turning and aiming

Angles are in degrees, as in the Inspector: `{pitch, yaw, roll}` around x, y and z.

```lua
function Turret:onUpdate(dt)
    local target = scene.find("Player")
    if not target then return end
    local p = target:worldPosition()
    local left = self.entity:turnTowards(p[1], p[2], p[3], 90 * dt)   -- at most 90 degrees a second
    if left < 5 then self:shoot(self.entity:forward()) end
end
```

- **Where it is and faces:** `worldPosition()` (`position()` is relative to the parent), `rotation()` and
  `setRotation(x, y, z)` (relative to the parent), `rotate(x, y, z)` (around its own axes, added to what it has),
  `forward()`, `right()` and `up()` as world directions.
- **Between its own axes and the world's:** `worldDirection(x, y, z)`, `localDirection(x, y, z)`.
- **Facing a point:** `lookAt(x, y[, z])` at once; `turnTowards(x, y, z, degrees)` by at most that much, returning
  the degrees left. Both keep +Y up. In a 2D scene they turn around Z only, so the entity's **right side** (+X) faces
  the point.
- **With a body**, these and `setPosition` move the body too. To have physics turn it, use torque or an angular
  velocity instead.

## Where things are on screen

`camera.worldToScreen(position[, margin])` says where a point of the world is in the game's picture:

| Field | Meaning |
|---|---|
| `x`, `y` | 0 to 1 from the **bottom left** corner, the way UI anchors count; beyond that it's beside the picture |
| `visible`, `behind` | inside the picture; behind the camera |
| `distance` | metres from the camera |
| `edgeX`, `edgeY` | the same place, held `margin` (0 to 0.5) inside the picture's edge: where an arrow goes |
| `angle` | which way that arrow points, degrees counter-clockwise from right |

It's nil in a scene without a camera. A marker is then a `UiRect` whose anchors are set to the place:

```lua
local s = camera.worldToScreen(target:worldPosition(), 0.05)
if s then
    for field, value in pairs({ anchorMinX = s.edgeX, anchorMaxX = s.edgeX, anchorMinY = s.edgeY, anchorMaxY = s.edgeY }) do
        self.marker:set("UiRect", field, value)
    end
end
```

A lead indicator is the same call on the point where shot and target meet, worked out from the target's velocity.

## Sound

Scripts play their entity's `AudioSource` and one-shot sounds (or sound groups), set the buses' volumes, fade them and change their ducking and effects ([Audio](Audio.md#from-scripts)):

```lua
function Speaker:onStart()
    self.entity:playSound(0.5)                                   -- its AudioSource, fading in over half a second
    audio.play(self.click, { bus = "ui", volume = 0.5 })         -- a sound asset by ID, with options
    audio.setBusVolume("music", 0.25)
    audio.setBusMix("effects", { lowPass = true, lowPassCutoff = 600 })  -- muffled, only the fields named change
    audio.fadeBus("music", 0, 2.0)                               -- music out over two seconds
    audio.playMusic(self.theme)                                  -- goes on when the scene changes
end
```

Options are a **record**: a Lua table with names (`{ bus = "ui" }`), in C# `new Record { { "bus", "ui" } }`. An unknown
option is an error, which `pcall` (Lua) or `catch (ScriptException)` (C#) can catch.

## Behaviour trees

An entity with a `BehaviorTree` component has its script functions called by the tree: actions every fixed step, conditions
when they're checked ([Behaviour trees](BehaviorTrees.md)). `entity:blackboard(key)`, `entity:setBlackboard(key, value)`
and `entity:restartBehavior()` reach the tree from any script.

## The API

Every language binds the same table, `Scripting::scriptApi()`: a module, a name, a description, typed parameters and a
result per function. In Lua the modules are globals, and the `entity` module's functions are methods of entities.

| Module | Functions |
|---|---|
| `entity` (methods) | `valid()`, `id()`, `name()`, `setName(n)`, `has(c)`, `add(c)`, `remove(c)`, `get(c, field)`, `set(c, field, value)`, `position()`, `setPosition(x, y, z)`, `worldPosition()`, `rotation()`, `setRotation(x, y, z)`, `rotate(x, y, z)`, `forward()`, `right()`, `up()`, `worldDirection(x, y, z)`, `localDirection(x, y, z)`, `lookAt(x, y[, z])`, `turnTowards(x, y, z, degrees)` ([above](#turning-and-aiming)), `parent()`, `setParent(e)`, `destroy()`, `addForce(x, y[, z])`, `blackboard(key)`, `setBlackboard(key, value)`, `restartBehavior()`, `moveTo(x, y[, z])`, `stopMoving()`, `isMoving()`, `flyTo(x, y, z)`, `chase(target[, distance])`, `flee(target[, distance])`, `orbit(target[, distance])`, `follow(leader[, offset])`, `stopFlying()`, `isFlying()`, `flightVelocity()`, `setFlightVelocity(v)` ([Flight](Flight.md#from-scripts)), `playAnimation(name[, options])`, `stopAnimation([fade])`, `isPlayingAnimation([name])`, `animationLength(name)`, `playEffect()`, `stopEffect()`, `isPlayingEffect()`, `emitParticles(count)` ([Effects](Effects.md#explosions-from-scripts)), `setComputeValue(name, value)`, `writeCompute(buffer, index, numbers[, first])`, `computeAge(buffer)`, `readCompute(buffer)`, `restartCompute()` ([ComputeShaders](ComputeShaders.md#from-scripts)), `setAnimationBlend(value)`, `addImpulse(x, y[, z])`, `setVelocity(x, y[, z])`, `velocity()`, `addTorque(x, y, z)`, `addAngularImpulse(x, y, z)`, `setAngularVelocity(x, y, z)`, `angularVelocity()`, `walk(x[, z])`, `jump()`, `isOnGround()`, `playSound([fadeIn])`, `stopSound([fade])`, `isPlayingSound()`, `setSoundVolume(volume[, fade])`, `text()`, `setText(text)`, `uiValue()`, `setUiValue(v)`, `setInteractable(on)`, `options()`, `setOptions(list)` ([GameUi](GameUi.md)). `get` and `set` reach every component's fields, e.g. `set("Light", "intensity", 4)` ([Lights](Lights.md)) |
| `regex` | `test(pattern, text[, flags])`, `match(pattern, text[, flags])` (the whole match and its groups, empty when none), `findAll(pattern, text[, flags])`, `replace(pattern, text, replacement[, flags])` (`$1`, `${name}`, ``text()`, `setText(text)`, `uiValue()`, `setUiValue(v)`, `setInteractable(on)` ([GameUi](GameUi.md)) |`, `$`), `split(pattern, text[, flags])`; flags `i`, `m`, `s`. The engine's linear-time [regex](Regex.md), the same in every language; a bad pattern is an error naming where |
| `scene` | `find(name)`, `findById(id)`, `create(name)`, `spawn(prefab[, options])`, `preload(prefab)` ([Prefabs](Prefabs.md#from-scripts)), `open(scene[, options])`, `current()`, `loadingProgress()`, `holdLoading(hold)` ([Scenes and saves](ScenesAndSaves.md)), `setting(setting, field)`, `setSetting(setting, field, value)` (the scene's settings, such as its [sky](Sky.md#from-scripts)), `randomizeSky(seed[, keepColors])` |
| `game` | `set(name, value)`, `get(name[, default])`, `clear()`, `quit()`: values kept between scenes ([Scenes and saves](ScenesAndSaves.md#values-kept-between-scenes)) |
| `save` | `write(name, values[, version])`, `read(name)`, `version(name)`, `exists(name)`, `delete(name)`, `list()` ([Scenes and saves](ScenesAndSaves.md#saving-the-game)) |
| `input` | `isDown(name)`, `wasPressed(name)`, `wasReleased(name)`, `value(name)`, `axis(negative, positive)`, `vector(left, right, down, up)`, `mouseDelta()`, `wheel()`, `lockMouse(locked)`, `isMouseLocked()`, `gamepadConnected()`, `usingGamepad()`, `rumble(low, high, seconds)`, `controls(action)`, `setControls(action, controls)`, `resetControls([action])`, `pressedControl()` ([below](#input)) |
| `time` | `delta()`, `seconds()`, `slow(scale, seconds[, fade])`, `setScale(scale[, fade])`, `scale()`, `realDelta()` ([Game feel](GameFeel.md#slow-motion)) |
| `camera` | `shake(strength[, options])` ([Game feel](GameFeel.md#camera-shake)), `worldToScreen(position[, margin])` ([above](#where-things-are-on-screen)) |
| `log` | `info(text)`, `warn(text)`, `error(text)`; `print` writes to the log too |
| `physics` | `raycast(origin, direction, distance)`, `sweepSphere(origin, radius, direction, distance)`, `sweepBox(origin, size, rotation, direction, distance)`, `overlapSphere(center, radius)`, `overlapBox(center, size, rotation)`, all with `[, ignore][, layers]` at the end |
| `physics2d` | `raycast(origin, direction, distance)`, `sweepCircle(origin, radius, direction, distance)`, `sweepBox(origin, size, angle, direction, distance)`, `overlapCircle(center, radius)`, `overlapBox(center, size, angle)`, likewise |
| `navigation` | `findPath(from, to)`, `nearestPoint(position[, distance])`, `raycast(from, to)`, `randomPoint(around, radius)` ([Navigation](Navigation.md)) |
| `audio` | `play(sound[, options])`, `stop(voice[, fade])`, `setVolume(voice, volume[, fade])`, `isPlaying(voice)`, `setBusVolume(bus, volume)`, `busVolume(bus)`, `playMusic(sound[, options])`, `stopMusic([fade])`, `music()` ([music that plays on between scenes](Audio.md#music-that-plays-on-between-scenes)) |
| (global) | `require(path)` |

- **Components by name:** `get` and `set` reach any registered component's fields through the
  [component registry](SceneFiles.md), the same names the Inspector and the scene files use:
  `self.entity:set("SpriteRenderer", "tint", {1, 0, 0, 1})`. Vectors and colours are lists (`{x, y, z}`); tables with
  only `x`, `y`, `z` (or `r`, `g`, `b`, `a`) fields are read too. Scene settings (the Environment) aren't components.
- **Transforms** set through `set("LocalTransform", ...)`, `setPosition` or `setParent` are passed to the transform
  hierarchy, so world transforms (and physics) follow. `setParent` refuses a loop; `destroy` takes the children too.
  `scene.create` makes an entity with a transform.
- **Keys** are named as in the engine's `Key` enum, any case (`"W"`, `"Space"`, `"LeftShift"`, `"Up"`), and mouse
  buttons as `"MouseLeft"`, `"MouseRight"`, `"MouseMiddle"`. In `onFixedUpdate`, `wasPressed` sees presses latched for the
  fixed step, so a press is never lost or seen twice (techstack.md §9).
- <a id="input"></a>**Input** is asked for by an action's name (Windows → Input, e.g. `"Fire"`) or a control's
  (`"PadSouth"`); actions keep working when the player chooses other controls ([Input](Input.md#controls-and-actions)):
  ```lua
  function Ship:onStart() input.lockMouse(true) end
  function Ship:onUpdate(dt)
      local move = input.vector("MoveLeft", "MoveRight", "MoveBack", "MoveForward")  -- {x, y}, at most 1 long
      local mouse = input.mouseDelta()                                              -- {x, y}, y down
      self.yaw = self.yaw + mouse[1] * 0.1 + input.axis("LookLeft", "LookRight") * 120 * dt
      if input.wasPressed("Fire") then input.rumble(0.2, 0.6, 0.1) end
  end
  ```
  In C#: `Input.Vector(...)`, `Input.MouseDelta()[0]`, `Input.SetControls("Fire", ["F", "PadSouth"])`.
- Wrong arguments are errors with the script's line: `entity.setPosition: x must be number, not string`. Parameters
  in brackets may be left out (or nil): `physics.raycast takes 3 to 5 arguments, not 2`.

## C# scripts

A `.cs` script is a class deriving from `Meow2.Script`, named after its file (or the file's only such class). The
engine calls its methods by their names in PascalCase, with the same lifecycle and callbacks as Lua; trailing
parameters may be left off (`OnCollisionEnter(Entity other)`).

```csharp
using Meow2;

public class Spinner : Script
{
    public float Speed = 90;        // a property: a public field of a plain type, overridable per entity
    private double _turned;         // private (or starting with _): not a property

    public void OnStart() => Log.Info("spinning " + Entity.Name());

    public void OnFixedUpdate(float dt)
    {
        if (Input.WasPressed("Space")) Speed = -Speed;
    }

    public void OnUpdate(float dt)
    {
        _turned += Speed * dt;
        double[] p = Entity.Position();
        Entity.SetPosition(p[0], System.Math.Sin(Time.Seconds()), p[2]);
    }

    public void OnCollisionEnter(Entity other, double[] point, double[] normal) => Log.Info("hit " + other.Name());
}
```

- **The API** is the [same table](#the-api), generated into C# when the runtime starts: a static class per module
  (`Scene`, `Input`, `Time`, `Log`, `Physics`, `Physics2D`, `Audio`, `Regex`) and the `entity` module's functions as methods of `Entity`
  (`Entity.SetPosition(...)`, `other.Name()`), all in PascalCase. Numbers are `double` (whole numbers `long`), lists of
  numbers `double[]`, entities `Entity` (`Entity.None` for none, `IsNone` to check; `Valid()` says whether it still
  exists), records (components' values, options) `Record`, made with a collection initializer:
  `new Record { { "volume", 0.5 } }`.
  The engine's `Regex` class has the name of .NET's `System.Text.RegularExpressions.Regex`: a script that imports
  both writes `Meow2.Regex.Test(...)` (or aliases one), and should prefer ours for patterns that come from players,
  since .NET's backtracks.
  An API error is a `Meow2.ScriptException`, which stops the instance like any exception, with the script's line.
- **Properties** are public, non-readonly fields of `bool`, whole and real numbers, `string`, numeric arrays and
  `System.Numerics` vectors (`Vector2`, `Vector3`, `Vector4`), with their initialisers as defaults. `script.describe`
  compiles the script to list them.
- **Hot reload** compiles the new code and moves each instance to it: a fresh object of the new class whose fields take
  the old one's values by name (a field whose type changed keeps its new default).
- **`using`** other C# files isn't supported yet: each script is compiled on its own (Lua's `require` has no C# twin).
- **Not sandboxed:** C# reaches the whole .NET library (files, network, threads); scripts are trusted like the game's own
  code. Lua stays the sandboxed language. The garbage-collected heap isn't counted under a `MemTag` (its size is
  `DotNetRuntime::usedBytes()`).

## The editor

- **One language per project** (owner decision 2026-12-13): a project's scripts are all Lua or all C#, chosen when it's made and saved in its project file ([Packaging](Packaging.md#one-script-language-per-project)). `script.create` makes scripts only in that language, and Play runs only those: a script in the other one is listed in `play.state`'s errors and runs nothing (`ScriptSceneDeps::projectLanguage`; unset, as in Meow2Renderer and tests, runs every language).
- **Play** (`play.start`) runs the scene's scripts after building its physics bodies; **Stop** calls `onDestroy` and puts
  the scene back as it was. `play.state` adds `scripts` (instances), `scriptsStopped` and `scriptErrors` (the latest, with
  file and line), so an agent sees what went wrong.
- **Assets dock:** `.lua` and `.cs` files are listed as scripts. Right-click → Create Lua script or Create C# script
  writes a template with every lifecycle function (`script.create` over MCP with a `.lua` or `.cs` path, which returns its
  asset ID; a C# class is named after the file); double-click opens a script in the system's text editor.
- Attach a script with the Inspector's Script component, or `component.add` and `component.setField` with the script's ID.
  The component's properties section edits the [properties](#properties); `script.describe` lists them over MCP.
- Scripts run with the physics: each fixed step is scripts' `onFixedUpdate`, the 3D and 2D physics steps, then the
  contact and sensor callbacks.

## How it works

- **`ScriptScene`** (language-neutral) reads every script through a callback the app provides (the editor reads the
  asset's source through its `AssetManager`), picks the language by file extension (`scriptLanguageOf`), makes the
  instances and calls the phases. Every compiled-in language is a member under `#if MEOW2_SCRIPTING_<LANG>`, chosen at
  build time like the rest of the engine (techstack.md §3): no virtual calls, and a game ships only the languages it
  uses. In the editor all of them are built in, side by side, one per script by its extension (as Godot does).
- **`ApiContext`** is what an API call works on (the scene, the hierarchy, the registry, the log, input, the phase and
  its delta). `callApi()` checks the argument count and kinds before calling, so every language gets the same checks and
  the same error text.
- **`LuaRuntime`** owns one `lua_State` per Play:
  - **Compiled as C++:** Lua's sources are built as C++ (`meow2_lua`), so a Lua error is a C++ exception that unwinds
    our destructors instead of a `longjmp` past them. sol2 (`SOL_USING_CXX_LUA`, all safety checks on) holds tables and
    functions.
  - **Instances** are tables whose metatable's `__index` is the script's module. Reloading swaps `__index` for the new
    module, which is why state survives a reload.
  - **Entities** are userdata (`Meow2.Entity`) with the `entity` module's functions as methods, `==` and `tostring`.
  - **API functions** are C closures over the `ApiFunction`; arguments become `ScriptValue`s and results come back as
    Lua values.
  - **Chunks are named `@path`**, which is how Lua's own messages get the file and line.
  - **Sandbox:** only the base, string, table, math, utf8 and coroutine libraries, without `dofile`, `loadfile` and
    `load`; no `io`, `os`, `package` or `debug`. Our `require` replaces Lua's: it reads through the app's callback
    (`ScriptSceneDeps::readFile`), keeps paths inside the requiring file's mount, and caches each file's value per state.
    Scripts reach files and the OS only through the API and `require`.
  - **Memory:** the state allocates through the tracking allocator under `MemTag::Scripting`.
  - **Properties:** after an instance is made, each override is parsed as the kind of the module's default (read raw,
    without metamethods) and set on the instance's own table. `describeScript()` runs a script in a fresh state without
    the API, with an instruction-count hook that stops a top level that never returns, and lists the returned table.
- **Physics:** `ScriptSceneDeps::physics` hands scripts the PhysicsScenes (entity → body) and worlds. The body
  functions and queries are API functions like the rest; `ScriptScene::dispatchPhysicsEvents()` turns the worlds' contact
  and sensor events into callbacks (the body's user data is its entity), flipping the normal for the second body.
- **.NET** (`src/Scripting/DotNet/`):
  - **Hosting:** `DotNetLibrary` (created by the app, like the physics library) finds `hostfxr` (its own `dotnet/` folder
    first, for an exported game; then `DOTNET_ROOT`, `PATH`, the usual install folders), starts the runtime from `dotnet/Meow2.Scripting.runtimeconfig.json` at the first C#
    script, and gets the managed host's exports as `[UnmanagedCallersOnly]` function pointers. A runtime can't be
    unloaded, so it stays for the process; Play and Stop make and drop *sessions* in it.
  - **The managed host** (`Meow2.Scripting.dll`, built by `dotnet build` as the `meow2_scripting_dotnet` target)
    compiles each script with **Roslyn** (Microsoft.CodeAnalysis.CSharp, in-process: no `dotnet` command at run time)
    into its own **collectible `AssemblyLoadContext`**, so a reloaded or stopped script's code is unloaded. The API
    bindings are generated from `scriptApi()` once and compiled the same way.
  - **Calls** cross as plain bytes: `DotNetValues` encodes `ScriptValue`s (a tag byte per value), the host decodes them.
    API calls come back through one native function (`DotNetRuntime::callApiFromDotNet`) that runs `callApi()`, so C#
    gets the same checks and error text as Lua. Exceptions never cross the boundary: each side returns an error text.
  - **Errors** are `path:line: Type: message`, from the exception's stack trace (scripts are compiled with their path
    and portable PDBs); compile errors are Roslyn's `path:line: error CSxxxx: message`.
  - **Sanitizers:** the CLR doesn't run under ASan or TSan (it has its own signal handling and memory manager), so the
    sanitizer presets build without it.
- **Threading:** not thread-safe; the main thread, between the game loop's phases (techstack.md §19, §23).

## Not yet

Scripts in `Meow2Player` with export (M13), and with it which languages a game ships; C# scripts using each other's
classes; a debugger attached to C# scripts; sandboxing C# (if a game takes scripts from players).

## Tests

`Meow2EngineScriptingTests` (label `unit`): the API table and argument checks, the Script component in scene files, and
the language contract every language passes (lifecycle order, moving and making entities, input, syntax and runtime
errors with file and line, hot reload keeping state, the sandbox, unknown languages, memory tags, properties, `require`
and its hot reload, describing a script), skipped in a build without the language; `LuaPhysicsTest` adds forces,
queries, contact and sensor events in 3D and 2D and walking characters (skipped without physics), and an entity destroyed in one callback
reaching the next as nil; `LuaAudioTest` and `CSharpAudioTest` play sounds from scripts (skipped without sound). `CSharpScriptTest` and
`CSharpPhysicsTest` run the same contract on C# (skipped without `MEOW2_SCRIPTING_DOTNET`), plus every API function
bound in C#, C# and Lua side by side, and a C# script without a `DotNetLibrary`. The editor's `PlayModeTest.RunsScripts`,
`PlayModeTest.ScriptsHearCollisions`, `AssetCommands.CreatesScript`, `AssetCommands.CreatesCSharpScript`, `AssetCommands.DescribesScript` and
`InspectorDockTest.ScriptProperties` cover Play, `script.create`, `script.describe` and the Inspector.
