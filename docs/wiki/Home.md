# Meow2 Wiki

Meow2 is a modular C++20 game engine: Vulkan and Direct3D 12 behind one RHI (switchable at runtime), SDL3 windowing, DirectXMath, Jolt and Box2D physics, Lua and C# scripts, miniaudio sound, HLSL shaders via DXC, and glTF 2.0 assets. Windows first; Linux and Android planned.

This wiki is the developer documentation: what each feature does, how to use it, and how it works. Each module gets a page as it is implemented.

## Projects

| Project | What it is |
|---|---|
| `Meow2Engine` | static library with all runtime code |
| `Meow2Renderer` | showcase and test bed for rendering (Dear ImGui) |
| `Meow2Editor` | Qt editor (Qt ≥ 6.8), drivable by AI agents over MCP |
| `Meow2Player` | standalone runtime: runs a game package ([Game](Game.md)) |
| `Meow2Packer` | tool: packs or exports a project folder from the command line ([Packaging](Packaging.md)) |

## Quick start (Windows)

From a *Developer PowerShell for VS 2022*:

```
git clone --recurse-submodules https://github.com/buttception/Meow2.git
cd Meow2
set CMAKE_PREFIX_PATH=C:\Qt\6.12.0\msvc2022_64  # Qt for the editor (optional; see Building → Qt)
cmake --workflow --preset windows-msvc-debug     # configure + build + test
```

You need Visual Studio 2022 (C++ workload), CMake ≥ 3.25 and Git; for the editor also Qt ≥ 6.8 with the **MSVC 2022 64-bit** kit ([Building → Qt](Building.md#qt)). Without Qt, everything but the editor builds.

See [Building](Building.md) for all presets and [Testing](Testing.md) for running and writing tests.

## Pages

| Module | Page | Status |
|---|---|---|
| Build system | [Building](Building.md) | ✅ M0 |
| Testing | [Testing](Testing.md) | ✅ M0 |
| Platform & config header | [Platform](Platform.md) | ✅ M0 |
| Asserts & debugger detection | [Asserts](Asserts.md) | ✅ M1 |
| Config files (TOML, `--set` overrides) | [Config](Config.md) | ✅ M1 |
| Frame clock (frame time, clamped delta) | [FrameClock](FrameClock.md) | ✅ M1 |
| Game loop (fixed timestep, update, render) | [GameLoop](GameLoop.md) | ✅ M2 |
| Input (keys, mouse, gamepads, events, SDL sources) | [Input](Input.md) | ✅ M2 |
| File system (virtual paths, folder and package mounts) | [FileSystem](FileSystem.md) | ✅ M2 |
| Packaging (exporting a game folder and a Windows installer from the editor, `.m2pak` game packages with zstd, packing a project and `Meow2Packer`, C# compiled when packing, one script language per project, opening a package to run it) | [Packaging](Packaging.md) | ✅ M13 |
| Game (`GameWorld`, `GameRenderer`, `GameSession`: a scene played the same in the editor's Play and `Meow2Player`, which runs packages) | [Game](Game.md) | ✅ M13 |
| Changing scenes, kept values, loading screens and saved games (`GameRun`, `SaveFiles`) | [ScenesAndSaves](ScenesAndSaves.md) | ✅ M17 |
| Physics (`PhysicsWorld`: bodies, shapes, layers, queries, contact events, joints, height fields, characters; Jolt or None) | [Physics](Physics.md) | ✅ M8 |
| Physics 2D (`PhysicsWorld2D`: bodies, circles to chains, one-way platforms, layers, queries, contact events; Box2D or None) | [Physics2D](Physics2D.md) | ✅ M9 |
| Animation (`Animator`, `SkinnedMesh`: skeletons and morph targets from glTF, played in Play and in games, bent on the GPU; fades, `AnimationBlend` by speed, events, the Animation window) | [Animation](Animation.md) | ✅ M14 |
| Sprites (`SpriteRenderer`, `SpriteAnimation`, `SpritePass`: atlases, sprite sheets, 9-slice, sorting) | [Sprites](Sprites.md) | ✅ M9 |
| Tilemaps (`Tilemap`: tile grids drawn as sprites, tilemap colliders, `tilemap.*` commands) | [Tilemaps](Tilemaps.md) | ✅ M9 |
| 2D scenes (`mode = "2d"`, the 2D editor view and gizmo, `RigidBody2D` and `Collider2D` in Play, test scenes) | [Scenes2D](Scenes2D.md) | ✅ M9 |
| Scripting (`Script` component, Lua 5.4 and C# on .NET side by side, one API for every language, hot reload, Play runs scripts) | [Scripting](Scripting.md) | ✅ M10 |
| Behaviour trees (`.m2tree`: selectors, sequences, conditions, decorators, sub-trees; actions in Lua or C#, a blackboard per character, interrupting; a graph window that lights up the branches a character goes through) | [Behaviour trees](BehaviorTrees.md) | ✅ M15 |
| Navigation (meshes built from the scene's colliders, path finding, agents that avoid each other, links for jumps and doors; 3D and top-down 2D; from scripts and over MCP) | [Navigation](Navigation.md) | ✅ M15 |
| Audio (`AudioSystem`, `AudioSource`, `AudioListener`: miniaudio, buses with fades, ducking and effects, 3D and 2D, sound groups and variation, decoded or streamed sounds, from scripts and the editor) | [Audio](Audio.md) | ✅ M11 |
| Game UI (`UiCanvas`, `UiRect`, `UiImage`, `UiText`, layout groups: anchors, canvas scaling, 9-slice images, distance-field text from `.ttf` fonts with rich-text tags, drawn over the scene; buttons, toggles, sliders, input fields, scroll views, drop-downs; scripts hear their events) | [GameUi](GameUi.md) | ✅ M12 |
| Regex (linear-time regular expressions for the engine, input fields and scripts) | [Regex](Regex.md) | ✅ M12 |
| Window (SDL3, settings in the config) | [Window](Window.md) | ✅ M2 |
| Editor (Qt main window, viewports, commands and undo, scenes, editing docks, gizmos, debug tools, frame capture) | [Editor](Editor.md) | ✅ M7 |
| MCP server: the editor driven by AI agents, headless mode, screenshots | [Mcp](Mcp.md) | ✅ M7 |
| Error handling (`Result<T>`) | [ErrorHandling](ErrorHandling.md) | ✅ M1 |
| Events (`EventBus`) | [Events](Events.md) | ✅ M1 |
| IDs (128-bit, kind tag, lock-free generator) | [Ids](Ids.md) | ✅ M2 |
| Math (types, SIMD, random numbers, colours, quaternions, transforms, splines, camera, bounds, rays, packing) | [Math](Math.md) | ✅ M3 |
| Scene (entities and components on EnTT, command buffers) | [Scene](Scene.md) | ✅ M2 |
| Shaders (HLSL through DXC) | [Shaders](Shaders.md) | ✅ M4 |
| Assets (stable IDs, `.meta` sidecars, loading) | [Assets](Assets.md) | ✅ M4 |
| Effects (`ParticleEmitter`, `Trail`, `Beam`: explosions, exhausts, lasers) | [Effects](Effects.md) | ✅ M17 |
| Nebulas (`Nebula`, `LightningTarget`: clouds to fly through, lightning that strikes) | [Nebulas](Nebulas.md) | ✅ M17 |
| Compute shaders in a project (`.m2compute`, `ComputeEffect`: flocks and swarms on the GPU) | [ComputeShaders](ComputeShaders.md) | ✅ M17 |
| Flight (ships, drones and fish that steer through open space: chase, flee, orbit, formations; around each other and colliders; from scripts and over MCP) | [Flight](Flight.md) | ✅ M17 |
| Game feel (slow motion, freeze frames, camera shake) | [GameFeel](GameFeel.md) | ✅ M17 |
| Sky (day, night, moon, stars, nebulas, open space, suns of every kind) | [Sky](Sky.md) | ✅ M17 |
| Prefabs (`.m2prefab`: copies that follow, overrides, the prefab editor, spawning from scripts) | [Prefabs](Prefabs.md) | ✅ M17 |
| Scene files (`.m2scene`: merging, versions, migrations, unknown components kept), component field descriptors | [SceneFiles](SceneFiles.md) | ✅ M7 |
| glTF import (`.gltf`/`.glb`, images, sample fetch) | [Gltf](Gltf.md) | ✅ M6 |
| Materials and textures (`.m2material` files and instances, texture import settings, slot overrides, the material editor and texture viewer) | [Materials](Materials.md) | ✅ M14 (pulled forward) |
| Materials and shading (PBR, normal maps, mips, double-sided, mirrored, blended, meshlets) | [Rendering](Rendering.md) | ✅ M6 |
| 2D lighting and bloom (lit sprites and tilemaps, shadows from colliders, normal maps, emission) | [Lights2D](Lights2D.md) | ✅ M14 |
| Bounced light in 3D scenes (global illumination from ray-traced light probes) | [BouncedLight](BouncedLight.md) | ✅ M14 |
| Ambient occlusion and screen reflections | [ScreenSpace](ScreenSpace.md) | ✅ M14 |
| Fog and light shafts | [Fog](Fog.md) | ✅ M14 |
| Colour grading and camera effects (depth of field, motion blur, vignette, grain, fringing) | [CameraEffects](CameraEffects.md) | ✅ M14 |
| Occlusion culling (two phases, the depth pyramid) | [Occlusion culling](Occlusion.md) | ✅ M14 |
| Levels of detail (simpler meshes, fewer poses far away) | [Levels of detail](LevelsOfDetail.md) | ✅ M14 |
| Lights and automatic exposure (point and spot lights, tiled culling, the luminance histogram) | [Lights](Lights.md) | ✅ M14 |
| Meow2Renderer (ImGui shell, scene picker, stats, debug views) | [Renderer](Renderer.md) | ✅ M6 |
| Theme: colours, fonts, app and asset icons (Renderer and Editor) | [Theme](Theme.md) | ✅ |
| RHI (Vulkan and D3D12, bindless, render graph, GPU-driven drawing, switching backends while running) | [Rhi](Rhi.md) | ✅ M5 |
| Jobs (`JobSystem`, enkiTS) | [Jobs](Jobs.md) | ✅ M1 |
| Anti-aliasing (MSAA, FXAA) | [AntiAliasing](AntiAliasing.md) | ✅ |
| Upscaling and temporal anti-aliasing (FSR, TAA) | [Upscaling](Upscaling.md) | ✅ M14 |
| Performance overlay (F3) | [Performance overlay](PerformanceOverlay.md) | ✅ M14 |
| Profiling (Tracy) | [Profiling](Profiling.md) | ✅ M1 |
| Releases (zip, GitHub Releases) | [Releases](Releases.md) | ✅ M1 |
| Reporting bugs found while making a game | [ReportingBugs](ReportingBugs.md) | ✅ M17 |
| Crash dumps (minidumps) | [CrashDumps](CrashDumps.md) | ✅ M1 (Windows) |
| Logging (spdlog) | [Logging](Logging.md) | ✅ M1 |
| Memory (arenas, tracking, leak check, memory tags) | [Memory](Memory.md) | ✅ M1 |
| Code style & warnings | [CodeStyle](CodeStyle.md) | ✅ M0 |
| CI (GitHub Actions) | [CI](CI.md) | ✅ M0 |
| Architecture (DI, globals, threading) | [Architecture](Architecture.md) | ✅ M0 |
| Working with AI agents (Claude Code, worktrees) | [AgentWorkflow](AgentWorkflow.md) | ✅ M0 |

## Roadmap

M0 (foundation), **M1 (core runtime, `v0.2.x`)**, **M2 (platform & scene foundation, `v0.3.0`)**, **M3 (math, `v0.4.0`)**, **M4 (shaders and assets, `v0.5.0`)**, **M5 (the RHI, `v0.6.0`)** **M6 (glTF scenes and Meow2Renderer, `v0.7.0`)**, **M7 (the editor, `v0.8.0`)** and **M8 (physics, `v0.9.0`)** are done: logging, crash dumps, memory tracking, config, events, jobs, Tracy, sanitizers, release zips, the game loop, window and input events, IDs, the scene with command buffers, and the virtual file system, and the math: transforms and their hierarchy, camera and reversed-Z projections, bounding volumes and culling, rays and picking, random numbers, colours, easing and splines, and vertex packing ([Math](Math.md)), [shaders](Shaders.md) and [assets](Assets.md), and the [RHI](Rhi.md): Vulkan and D3D12, bindless and GPU-driven, switchable while running; and [glTF scenes](Gltf.md) drawn with metallic-roughness PBR, a physically based sky and meshlets in [Meow2Renderer](Renderer.md), checked by golden images ([Testing](Testing.md#golden-images)). And the Qt [editor](Editor.md): two viewports, scene files, a Hierarchy and an Inspector, gizmos, the debug tools and frame capture, all driven by commands that AI agents use over [MCP](Mcp.md); and [physics](Physics.md) on Jolt, with Play in the editor. Next up is **M9**: 2D. The full roadmap is in [milestones.md](../../milestones.md).

## API reference

The generated Doxygen reference for the public engine API is at **https://buttception.github.io/Meow2/**. It's rebuilt on every merge to `main`, and the wiki explains concepts and usage, while the reference lists every class, function and macro.

See also: [techstack.md](../../techstack.md) (stack and conventions), [AGENTS.md](../../AGENTS.md) (how agents work on this repo).
