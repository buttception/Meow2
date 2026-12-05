# Scripting

Gameplay code outside the engine: scripts attached to entities, run while the game plays, and reloaded when you save
them. Lua 5.4 is the first language (M10 PR 1, #276); .NET follows behind the same API (owner decision 2026-12-05).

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

## The API

Every language binds the same table, `Scripting::scriptApi()`: a module, a name, a description, typed parameters and a
result per function. In Lua the modules are globals, and the `entity` module's functions are methods of entities.

| Module | Functions |
|---|---|
| `entity` (methods) | `valid()`, `id()`, `name()`, `setName(n)`, `has(c)`, `add(c)`, `remove(c)`, `get(c, field)`, `set(c, field, value)`, `position()`, `setPosition(x, y, z)`, `parent()`, `setParent(e)`, `destroy()` |
| `scene` | `find(name)`, `findById(id)`, `create(name)` |
| `input` | `isDown(key)`, `wasPressed(key)`, `wasReleased(key)` |
| `time` | `delta()`, `seconds()` |
| `log` | `info(text)`, `warn(text)`, `error(text)`; `print` writes to the log too |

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
- Wrong arguments are errors with the script's line: `entity.setPosition: x must be number, not string`.

## The editor

- **Play** (`play.start`) runs the scene's scripts after building its physics bodies; **Stop** calls `onDestroy` and puts
  the scene back as it was. `play.state` adds `scripts` (instances), `scriptsStopped` and `scriptErrors` (the latest, with
  file and line), so an agent sees what went wrong.
- **Assets dock:** `.lua` files are listed as scripts. Right-click → Create script writes a template with every lifecycle
  function (`script.create` over MCP, which returns its asset ID); double-click opens a script in the system's text
  editor.
- Attach a script with the Inspector's Script component, or `component.add` and `component.setField` with the script's ID.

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
    `load`; no `io`, `os`, `package`, `require` or `debug`. Scripts reach files and the OS only through the API.
  - **Memory:** the state allocates through the tracking allocator under `MemTag::Scripting`.
- **Threading:** not thread-safe; the main thread, between the game loop's phases (techstack.md §19, §23).

## Not yet

Physics and events from scripts, script properties in the Inspector, `require` between scripts (M10 PR 2); .NET as the
second language behind the same API (M10 PR 3); scripts in `Meow2Player` with export (M13).

## Tests

`Meow2EngineScriptingTests` (label `unit`): the API table and argument checks, the Script component in scene files, and
the language contract every language passes (lifecycle order, moving and making entities, input, syntax and runtime
errors with file and line, hot reload keeping state, the sandbox, unknown languages, memory tags), skipped in a build
without the language. The editor's `PlayModeTest.RunsScripts` and `AssetCommands.CreatesScript` cover Play and
`script.create`.
