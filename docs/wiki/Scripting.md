# Scripting

Gameplay code outside the engine: scripts attached to entities, run while the game plays, and reloaded when you save
them. Lua 5.4 is the first language (M10 PR 1, #276; physics, properties and
`require` in PR 2, #278); .NET follows behind the same API (owner decision 2026-12-05).

- Public headers: `Meow2/Scripting/ScriptComponents.h`, `ScriptApi.h`, `ScriptScene.h`
- Private code: `src/Scripting/` (language-neutral), `src/Scripting/Lua/` (the Lua runtime)
- Libraries: Lua v5.4.9 and sol2 v3.5.0 (submodules, `meow2_lua`), only included under `src/Scripting/Lua/`
- Option: `MEOW2_SCRIPTING_LUA` (ON); off, `.lua` scripts are reported and skipped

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
  flags are check boxes. Edits are commands, so they undo, and work over MCP (`component.setField Script properties`).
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
- **Queries:** `physics.raycast(origin, direction, distance[, ignore])` returns the first body hit as
  `{entity, point, normal, distance}`, or nil; `physics.overlapSphere(center, radius)` the entities around a point.
  `physics2d.raycast` and `physics2d.overlapCircle` are the 2D ones (`{x, y}`). Sensors aren't hit.
- **Events** after each fixed step's physics, to the scripts of both entities: `onCollisionEnter(other, point, normal)`,
  `onCollisionExit(other)`, `onTriggerEnter(other)` and `onTriggerExit(other)` (both the sensor and the body hear it).
  `other` is nil when that entity is gone. 3D events come first, then 2D, each in the world's order.

## The API

Every language binds the same table, `Scripting::scriptApi()`: a module, a name, a description, typed parameters and a
result per function. In Lua the modules are globals, and the `entity` module's functions are methods of entities.

| Module | Functions |
|---|---|
| `entity` (methods) | `valid()`, `id()`, `name()`, `setName(n)`, `has(c)`, `add(c)`, `remove(c)`, `get(c, field)`, `set(c, field, value)`, `position()`, `setPosition(x, y, z)`, `parent()`, `setParent(e)`, `destroy()`, `addForce(x, y[, z])`, `addImpulse(x, y[, z])`, `setVelocity(x, y[, z])`, `velocity()` |
| `scene` | `find(name)`, `findById(id)`, `create(name)` |
| `input` | `isDown(key)`, `wasPressed(key)`, `wasReleased(key)` |
| `time` | `delta()`, `seconds()` |
| `log` | `info(text)`, `warn(text)`, `error(text)`; `print` writes to the log too |
| `physics` | `raycast(origin, direction, distance[, ignore])`, `overlapSphere(center, radius)` |
| `physics2d` | `raycast(origin, direction, distance[, ignore])`, `overlapCircle(center, radius)` |
| (global) | `require(path)` |

- **Components by name:** `get` and `set` reach any registered component's fields through the
  [component registry](SceneFiles.md), the same names the Inspector and the scene files use:
  `self.entity:set("SpriteRenderer", "tint", {1, 0, 0, 1})`. Vectors and colours are lists (`{x, y, z}`); tables with
  `x`, `y`, `z` (or `r`, `g`, `b`, `a`) fields are read too. Scene settings (the Environment) aren't components.
- **Transforms** set through `set("LocalTransform", ...)`, `setPosition` or `setParent` are passed to the transform
  hierarchy, so world transforms (and physics) follow. `setParent` refuses a loop; `destroy` takes the children too.
  `scene.create` makes an entity with a transform.
- **Keys** are named as in the engine's `Key` enum, any case (`"W"`, `"Space"`, `"LeftShift"`, `"Up"`), and mouse
  buttons as `"MouseLeft"`, `"MouseRight"`, `"MouseMiddle"`. In `onFixedUpdate`, `wasPressed` sees presses latched for the
  fixed step, so a press is never lost or seen twice (techstack.md §9).
- Wrong arguments are errors with the script's line: `entity.setPosition: x must be number, not string`. Parameters
  in brackets may be left out (or nil): `physics.raycast takes 3 to 4 arguments, not 2`.

## The editor

- **Play** (`play.start`) runs the scene's scripts after building its physics bodies; **Stop** calls `onDestroy` and puts
  the scene back as it was. `play.state` adds `scripts` (instances), `scriptsStopped` and `scriptErrors` (the latest, with
  file and line), so an agent sees what went wrong.
- **Assets dock:** `.lua` files are listed as scripts. Right-click → Create script writes a template with every lifecycle
  function (`script.create` over MCP, which returns its asset ID); double-click opens a script in the system's text
  editor.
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
- **Threading:** not thread-safe; the main thread, between the game loop's phases (techstack.md §19, §23).

## Not yet

.NET as the second language behind the same API (M10 PR 3); scripts in `Meow2Player` with export (M13).

## Tests

`Meow2EngineScriptingTests` (label `unit`): the API table and argument checks, the Script component in scene files, and
the language contract every language passes (lifecycle order, moving and making entities, input, syntax and runtime
errors with file and line, hot reload keeping state, the sandbox, unknown languages, memory tags, properties, `require`
and its hot reload, describing a script), skipped in a build without the language; `LuaPhysicsTest` adds forces,
queries and contact and sensor events in 3D and 2D (skipped without physics). The editor's `PlayModeTest.RunsScripts`,
`PlayModeTest.ScriptsHearCollisions`, `AssetCommands.CreatesScript`, `AssetCommands.DescribesScript` and
`InspectorDockTest.ScriptProperties` cover Play, `script.create`, `script.describe` and the Inspector.
