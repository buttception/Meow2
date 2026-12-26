# Meow2

[![CI](https://github.com/buttception/Meow2/actions/workflows/ci.yml/badge.svg)](https://github.com/buttception/Meow2/actions/workflows/ci.yml)

A modular C++20 game engine with Vulkan and Direct3D 12 behind a common RHI (switchable at runtime). Windows first; Linux and Android planned.

| Project | Type | What it is |
|---|---|---|
| **Meow2Engine** | static library | Core, memory arenas, logging, crash dumps, platform (SDL3), math (DirectXMath), RHI (Vulkan/D3D12), HLSL shaders via DXC, renderer, physics (Jolt), built-in game UI |
| **Meow2Renderer** | executable | Rendering/shader test bed and showcase (Khronos glTF 2.0 sample scenes), Dear ImGui UI |
| **Meow2Editor** | executable | Qt editor (Qt ≥ 6.8) that exports games as standalone executables |
| **Meow2Player** | executable | Standalone game runtime bundled by the editor on export |

## Status

🚧 Pre-alpha. **M14 (advanced rendering) and M15 (game AI) are done, version 0.16.0.** M14 brought point and spot lights by the hundred with automatic exposure, soft and ray-traced shadows, bounced light with or without ray tracing, lighting and bloom for 2D scenes, animated characters that blend their animations, occlusion culling and levels of detail, AMD's FSR upscaling, clear coat and sheen, glass and liquids, ambient occlusion and screen reflections, fog with light shafts, and colour grading with depth of field and motion blur. M15 brought behaviour trees with an editor that lights up the branches a character takes, and navigation meshes with agents that walk around walls and each other. M13 (export, 0.14.0): a game is exported from the editor as a folder that runs on a Windows PC with nothing to install (Meow2Player under the game's name, one compressed `.m2pak` file and, for C# games, the .NET runtime), and as a Windows installer. M12 (game UI, 0.13.0) brought a game UI made of entities, edited on the canvas Unity-style in the editor: anchored rectangles, layout groups, 9-sliced images and distance-field text with rich-text tags, buttons, toggles, sliders, progress bars, input fields, scroll views and drop-downs, driven by the mouse, keyboard and gamepad, with their events in Lua and C# scripts, and a linear-time regex engine for checking what players type. M11 (audio, 0.12.0) brought sound on miniaudio, with music, effects and 3D and 2D sounds on entities, played when the game starts or from Lua and C# scripts, varied by sound groups and random pitch and volume, mixed into buses with fades, ducking and effects (low-pass, high-pass, echo, reverb), and heard in the editor's Play with an Audio dock showing the mix. M10 (scripting, 0.11.0) brought scripts on entities in Lua or C# (on .NET), side by side, run by the editor's Play and reloaded when saved, with physics, collision callbacks and per-entity properties edited in the Inspector. M9 (2D, 0.10.0) brought sprites with sprite-sheet animation and 9-slice, tilemaps painted in the editor, 2D scenes with an orthographic front view, 2D physics on Box2D with joints and a platformer character, parallax layers, and sprites culled per camera with tilemaps built in chunks. M8 (0.9.0) brought rigid bodies, joints, height-field terrain and a walking character controller on Jolt Physics behind the engine's own interface, as `RigidBody`, `Collider`, `Joint` and `CharacterController` components that the editor plays (Play, Pause, Stop puts the scene back), with W, A, S, D and Space for the player. M7 (0.8.0) brought Meow2Editor, a Qt editor with an editor and a game viewport, `.m2scene` scene files that merge in git, a project folder and Assets dock, Hierarchy and Inspector docks, gizmos and GPU picking, the rendering debug tools and frame capture, and an MCP server so AI agents (Claude Code) can build scenes in it, also headless. M6 (0.7.0) brought glTF 2.0 models drawn with metallic-roughness PBR (normal maps, BC7/BC5 textures, transparency) under a physically based sky, as meshlets culled in task shaders where the GPU has mesh shaders; Meow2Renderer with a Dear ImGui shell, a scene browser, cameras, a log console, rendering debug views, a live render-graph view and in-memory frame capture; and golden-image tests of 25 Khronos samples on both backends. M5 (0.6.0) brought Vulkan and Direct3D 12 behind one interface, bindless and GPU-driven (compute culling, indirect draws), a render graph recorded in parallel on jobs, headless rendering and readback, RenderDoc capture, device-loss reports, and switching between the two APIs while running (F10 in Meow2Renderer). M4 (0.5.0) brought HLSL compiled to DXIL and SPIR-V through a pinned DXC, an asset manager with stable IDs, shader permutations, cooking in the build and hot reload. M3 (0.4.0) brought DirectXMath with an AVX2 baseline, deterministic random numbers, colours, quaternions, transforms and a parallel transform hierarchy in the scene, easing curves and splines, reversed-Z projections and camera maths (with camera-relative rendering), bounding volumes and frustum culling, rays and picking, and vertex packing. M2 (0.3.0) brought a fixed-timestep game loop, window and input events (keyboard, mouse, gamepads), 128-bit IDs, an entity/component scene on EnTT with command buffers for jobs, and a virtual file system; M1 (0.2.x) brought logging, crash dumps, memory tracking with leak checks, config files, events, a job system, the Tracy profiler, sanitizer CI and release zips (see [Releases](docs/wiki/Releases.md)). See [milestones.md](milestones.md) for what comes next.

## Documentation

- [techstack.md](techstack.md) — libraries, architecture, conventions
- [milestones.md](milestones.md) — roadmap and progress
- [AGENTS.md](AGENTS.md) — development workflow (issues, branches, tests, PRs, reviews)
- [docs/wiki](docs/wiki/Home.md) — feature documentation (mirrored to the GitHub wiki)

## Building

Requirements (Windows):
- Visual Studio 2022 with the *Desktop development with C++* workload, CMake ≥ 3.25 on `PATH`, and Git.
- **For the editor:** Qt ≥ 6.8 with the **MSVC 2022 64-bit** kit (tested with 6.12.0); see [Building → Qt](docs/wiki/Building.md#qt). Without Qt, everything except the editor builds, and configure says how to add it.
- **For C# scripts:** the .NET 10 SDK (`winget install Microsoft.DotNet.SDK.10`); without it, everything builds except C# scripting, and configure says so ([Building → .NET SDK](docs/wiki/Building.md#net-sdk)).
- **To run** the apps: a 64-bit CPU with **AVX2** (Intel since 2013, AMD since 2015). Older CPUs get a clear message at startup; `-DMEOW2_SIMD=SSE4.2` builds for them ([Math → SIMD](docs/wiki/Math.md#simd)).
- Configuring downloads the pinned shader compiler (DXC, about 30 MB) once per checkout; `-DMEOW2_SHADER_TOOLS=OFF` skips it. The Vulkan SDK is optional: it adds the validation layers that Debug builds turn on.

Requirements (Linux): Clang 18 or GCC 13+, CMake ≥ 3.25, Ninja, Git, the X11/Wayland development packages SDL3 builds against ([Building](docs/wiki/Building.md#linux-packages)) and, for the editor, Qt ≥ 6.8 (`gcc_64`); for C# scripts, the .NET 10 SDK.

### Quick start: any command prompt (Visual Studio solution)

Works from a **standard** cmd or PowerShell window, with no developer prompt and no `vcvars`. CMake's Visual Studio generator finds the compiler itself.

```
git clone --recurse-submodules https://github.com/buttception/Meow2.git
cd Meow2
set CMAKE_PREFIX_PATH=C:\Qt\6.12.0\msvc2022_64  # where Qt is (cmd; PowerShell: $env:CMAKE_PREFIX_PATH="...")
cmake --preset windows-vs2022                   # generate the solution
cmake --build --preset windows-vs2022-debug     # build
ctest --preset windows-vs2022-debug             # run the tests
```

- **Qt only has to be found once.** CMake remembers it in the build folder, so later runs don't need `CMAKE_PREFIX_PATH`. To skip the editor instead, leave it out (configure warns and goes on).

- The first command generates the solution, **`build/vs2022/Meow2.sln`**. Open it in Visual Studio if you want the IDE; set a project (e.g. `Meow2Renderer`) as startup project to run or debug it.
  - In Solution Explorer, projects are grouped into **Apps, Engine, Tests, External, Tools**, and each project's **filters mirror the folders** on disk (`Core`, `Core\Win32`, later `Graphics\Rhi\D3D12`, …; see [techstack.md §2](techstack.md)).
- The second builds everything. Executables land in **`build/vs2022/bin/Debug/`** (`Meow2Renderer.exe`, `Meow2Editor.exe`, `Meow2Player.exe`, the test executables).
- The third runs all tests.
- Other configurations: `windows-vs2022-relwithdebinfo` and `windows-vs2022-release`. One solution holds all three.
- Without presets the same is `cmake -S . -B build/vs2022 -G "Visual Studio 17 2022" -A x64`, `cmake --build build/vs2022 --config Debug`, `ctest --test-dir build/vs2022 -C Debug`.

**Updating the solution without building.** After you change a `CMakeLists.txt` (e.g. add a source file), pull changes, or switch branches, refresh `Meow2.sln` and the `.vcxproj` files without compiling anything:
```
cmake --build --preset windows-vs2022-regenerate   # re-runs CMake only if CMake files changed; compiles nothing
cmake --preset windows-vs2022                       # always re-runs CMake (also picks up new options/tools)
```
Visual Studio then asks to **reload** the changed projects. (A normal build also regenerates automatically first, through the `ZERO_CHECK` project; these commands do it without the build.) Source files are listed explicitly in `CMakeLists.txt`, so a new `.cpp` on disk appears only after you add it there.

**After `git pull` this happens automatically:** configuring once points git at the repo's hooks (`.githooks/`). After a pull, rebase or branch switch that changes CMake files, they run the regenerate step, and Visual Studio offers to reload. Details and how to turn it off: [Building](docs/wiki/Building.md#automatic-regeneration-after-git-pull-git-hooks).

**Logs, crash dumps and leaks:** every app writes `logs/Meow2<App>_<date>_<time>.log` next to its `.exe`. Release builds open no console window; Debug and RelWithDebInfo also print the log to a console. In Debug and RelWithDebInfo its last line says "No memory leaks" or lists what leaked, per subsystem ([Memory](docs/wiki/Memory.md)). Started from Visual Studio, logs go to the repository's `logs/` folder instead. If a program crashes, a `.dmp` with the same name appears next to its log (open it in Visual Studio; see [Crash dumps](docs/wiki/CrashDumps.md)). See [Logging](docs/wiki/Logging.md).

**Windows:** Meow2Renderer and Meow2Player open an SDL window, Meow2Editor a Qt main window with an editor viewport (orbit or fly with the mouse, F to frame) and a Game dock showing a test scene. Each runs until you close it, and its size, position, maximized state and fullscreen mode are remembered in the settings file. See [Window](docs/wiki/Window.md) and [Editor](docs/wiki/Editor.md).

**Settings:** each app reads `Meow2<App>.toml` next to its `.exe` (from Visual Studio: the repository's git-ignored `config/` folder; `--config <path>` to choose another). Override any setting for one run with `--set key=value`, e.g. `--set window.width=800`. See [Config](docs/wiki/Config.md).

### Presets (Ninja; developer prompt)

The presets are what CI uses. They build with Ninja (faster incremental builds, one folder per configuration), but Ninja needs the compiler on `PATH`, so run them from a **Developer PowerShell / Command Prompt for VS 2022** (or open the folder in Visual Studio, which picks up the presets automatically):

```
cmake --workflow --preset windows-msvc-debug     # configure + build + test in one go
```

For the editor, set `CMAKE_PREFIX_PATH` to your Qt kit first, as in the quick start above.

| Preset | Use |
|---|---|
| `windows-msvc-debug` / `linux-clang-debug` | day-to-day development |
| `windows-msvc-relwithdebinfo` / `linux-clang-relwithdebinfo` | optimised + debug info: profiling, crash dumps |
| `windows-msvc-release` / `linux-clang-release` | shipping builds (LTO on) |

Step by step: `cmake --preset <p>`, `cmake --build --preset <p>`. Output: `build/<preset>/bin/`.

## Running tests

```
ctest --preset windows-vs2022-debug                    # Visual Studio solution, any prompt
ctest --preset windows-msvc-debug                      # presets, developer prompt
ctest --preset windows-msvc-debug -L unit              # by label (unit, smoke, lint, ...)
```

GPU tests, golden images included, need a GPU and `-DMEOW2_GPU_TESTS=ON`; golden images also need the samples (`cmake -P cmake/FetchGltfSample.cmake <Model>`) and run with `-L visual` ([Testing → Golden images](docs/wiki/Testing.md#golden-images)).

More detail: [Building](docs/wiki/Building.md), [Testing](docs/wiki/Testing.md), [CI](docs/wiki/CI.md).

Forgot `--recurse-submodules`? Run `git submodule update --init --recursive`.

## API documentation

**Read it online: https://buttception.github.io/Meow2/** (the API reference for `main`, rebuilt on every merge).

To generate it yourself, for example to preview your own changes:

The engine's public API (`Meow2Engine/include/Meow2/`) is documented with Doxygen comments, and you can generate a browsable HTML reference from it:

1. Install [Doxygen](https://www.doxygen.nl) ≥ 1.9.8 once, then open a **new** command prompt so it's on `PATH`:
   ```
   winget install DimitriVanHeesch.Doxygen
   ```
2. Configure as in [Building](#building), or re-run the configure step if you configured before installing Doxygen. It should print `-- Doxygen <version>: …`.
3. Build the `docs` target:
   ```
   cmake --build --preset windows-vs2022-debug --target docs      # Visual Studio solution
   cmake --build --preset windows-msvc-debug --target docs         # or: presets (developer prompt)
   ```
4. Open **`build/vs2022/docs/html/index.html`** (or `build/<preset>/docs/html/index.html`) in a browser.

Without Doxygen everything else still builds; only the `docs` target and the `Docs.PublicApi.IsDocumented` test are skipped. The comment rules are in [CodeStyle](docs/wiki/CodeStyle.md#documentation-comments-doxygen).

## Profiling

Meow2 is instrumented for the [Tracy](https://github.com/wolfpld/tracy) profiler (from M1): CPU zones, worker threads, locks, memory by tag, and later GPU timings for Vulkan and D3D12.
- Instrumentation is compiled into **Debug** and **RelWithDebInfo** builds and removed from Release. It listens on localhost only, and only when a viewer connects.
- The Tracy **viewer is not included in this repo.** Download `tracy-profiler` from [Tracy's releases](https://github.com/wolfpld/tracy/releases), using the **same version** as the `external/tracy` submodule (see [techstack.md](techstack.md) §4), start the app, and click *Connect*.

## License

See [LICENSE](LICENSE).
