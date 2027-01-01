# Game

The **Game** subsystem (`Meow2/Game/`, namespace `Meow2::Game`) plays a scene. It's what the editor's **Play** and `Meow2Player` share, so a game behaves the same in both (M13 PR 2, #294). Before it, this code lived in the editor (`EditorWorld`, `EditorRenderer` and `PlayMode`'s simulation), and the Player had nothing to run.

| Class | What it does |
|---|---|
| `GameWorld` | The scene and what goes with it: opening and saving scene files, models and their GPU meshes, the transform hierarchy, sprites, the game UI's layout and input. |
| `GameRenderer` | The GPU side: the device, the pipelines, one `GpuScene` drawn into one or more viewports (window swapchains or offscreen textures), with the sky, sprites and the game UI. The editor adds its outline, picking, gizmo lines and debug tools on top. |
| `GameSession` | One play of the scene: the 3D and 2D physics worlds built from its components, its sound, and its scripts. `fixedUpdate()` steps physics, whose contact events reach the scripts; `update()` runs the scripts' `onUpdate`, the UI's events and sound. Destroying it ends the play. |
| `GameRun` | A whole game: sessions one after another as scripts change scenes, with a loading screen, kept values and saved games ([Scenes and saves](ScenesAndSaves.md)). The editor's Play and Meow2Player each run one. |
| `GameInput.h` | The game UI's pointer and keyboard/gamepad navigation, read from the `InputSystem`. |

## Using it

```cpp
Meow2::Game::GameWorld world{{.ids = ids, .jobs = jobs, .components = components, .assets = assets, .log = log}};
world.openScene("game/Scenes/Main.m2scene", freshGpu);

auto session = Meow2::Game::GameSession::start({.world = world, .jobs = jobs, .log = log,
                                                .physics = &physics, .physics2D = &physics2D, .input = &input,
                                                .dotnet = &dotnet, .audio = audio, .sounds = sounds,
                                                .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                                .compiledScripts = "cooked/scripts",
                                                .reloadScripts = false});
// each fixed step:  session->fixedUpdate(dt); input.endFixedStep();
// each frame:       world.interactUi(...); session->update(dt); world.update(gpu); renderer->renderFrame(cameras);
```

- **`compiledScripts`**: a virtual folder of C# scripts compiled when the game was packed (`<AssetId>.dll`, [Packaging](Packaging.md#c-scripts-are-compiled-when-packing)). A `.cs` script found there runs from its assembly and its source is never read; elsewhere (the editor) scripts are compiled from source.
- **`reloadScripts`**: the editor reloads scripts edited while playing; a packed game has nothing to reload.
- **`copyText`**: where an input field's Ctrl+C goes. The editor gives Qt's clipboard, the Player the system's (`Platform::setClipboardText`, and `clipboardText` for Ctrl+V).
- The caller ends each fixed step's input (`InputSystem::endFixedStep()`), because the editor and the Player step input differently.

## Meow2Player

`Meow2Player` is the composition root that runs a package:

1. It opens `--package <file>`, or else the one `.m2pak` next to the exe (`Packaging::findGamePackage`; with several it asks which). `Packaging::openGame` checks it and mounts its project at `game/` and its cooked shaders at `cooked/`.
2. The window takes the game's name. The start scene is opened, and a `GameRun` plays it with physics, scripts, sound and the game UI, drawn from the scene's main camera.
3. Without a package, or with one it can't open, it says why (in the log and on stdout) and shows an empty window, so a player sees a reason rather than nothing.
4. `player.render = false`, or the offscreen video driver, runs the game without drawing: the smoke tests play packed games that way.
5. `game.quit()` in a script closes it, like the window's close button. Saved games go to the player's folder, `player.saveFolder` or [the system's](ScenesAndSaves.md#where-saves-are).
6. At exit it prints which scene played last after how many changes, how many scripts ran and stopped, and whether the C# compiler was loaded (it must not be: a packed game runs compiled scripts); for a C# game also which .NET folder it ran on.
7. The editor's [export](Packaging.md#exporting-a-game) ships it renamed to the game, next to the package.

Settings: `--package <file>`, `player.render` (default true), `player.saveFolder`, `overlay.mode` and `overlay.key` (the [performance overlay](PerformanceOverlay.md)), `player.antiAliasing` ([anti-aliasing](AntiAliasing.md)), `player.upscaling`, `player.upscalingQuality` and `player.upscalingSharpness` ([Upscaling](Upscaling.md)), `rhi.backend` (`vulkan` or `d3d12`), `rhi.validation`, `audio.output` (`device` or `silent`), plus the usual window and loop settings ([Window](Window.md), [GameLoop](GameLoop.md)).

## How it works

- **Why a subsystem of its own:** playing a scene needs scenes, physics, scripts, sound, UI and rendering together. None of those modules should depend on all the others, and the editor and the Player must not drift apart, so the glue lives in one place above them.
- **No Qt:** the editor-only parts stayed in the editor (undo, the snapshot that Stop restores, commands, the clipboard), so the engine side builds without Qt.
- **Exit order:** the session goes before the world, the world before the renderer's device, and the .NET runtime and the physics libraries outlive them all. Each is a local of `main` declared in that order.
- **The scripts' API table** is built on first use and freed after `main` returns. The Player and Meow2Packer build it before their leak check takes its baseline, so it isn't reported as a leak.

## Tests

| Test | What it checks |
|---|---|
| `Game.GameSessionTest.PlaysPhysicsAndScripts` | a dynamic body falls, its Lua script runs every frame, nothing stops; ending the session stops the world playing |
| `Smoke.Player.RunsLuaPackage` | the Lua fixture game, packed by Meow2Packer, plays: its script checks that its body falls, writes into a UI label, saves, and starts its scene again through a loading screen |
| `Game.GameRunTest.*` | changing scenes, kept values, loading screens and saves ([Scenes and saves](ScenesAndSaves.md#tests)) |
| `Smoke.Player.RunsCSharpPackage` | the same in C#, from the scripts compiled at pack time, without loading the compiler |
| `Smoke.Player.RefusesBrokenPackage` | a file that isn't a package: the reason is printed and the empty window opens and closes |
| `Editor.PlayMode*` | the editor's Play on the same session |

The fixture projects are in `Meow2Player/tests/fixtures/` (`LuaGame`, `CSharpGame`), made with the headless editor over [MCP](Mcp.md); CTest packs them first (`Player.Pack.*`).
