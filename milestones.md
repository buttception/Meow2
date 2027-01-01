# Meow2 — Milestones

A map of where the engine is heading, not a schedule. Work happens **as the owner asks for it**, in groups of related features (1 group = 1 issue, 1 branch, 1 PR, AGENTS.md §2) at a time.
If a requested feature needs something from an earlier milestone that doesn't exist yet, the agent says so before starting.

Status: ⬜ not started · 🟨 in progress · ✅ done

Issues are labelled `milestone:M<n>` on GitHub.

---

## M0 — Foundation ✅
**Goal:** a repo that builds an empty engine, editor, renderer and player in all three configs and runs tests from the CLI.
**Depends on:** —

| Feature | Status | Issue / PR |
|---|---|---|
| `.gitattributes` (line endings) | ✅ | #1 / PR #3 |
| Planning docs (techstack, AGENTS, milestones, README, wiki home) | ✅ | #2 / PR #4 |
| CMake skeleton: `Meow2Engine` (static), `Meow2Renderer`, `Meow2Editor`, `Meow2Player`, tests | ✅ | #5 / PR #9 |
| `CMakePresets.json`: Debug / RelWithDebInfo / Release | ✅ | #6 / PR #10 (landed via PR #21) |
| Test framework + CTest integration | ✅ | #7 / PR #11 (landed via PR #21) |
| `.clang-format`, warnings-as-errors | ✅ | #8 / PR #12 (landed via PR #21) |
| CI: GitHub Actions (hosted Linux + self-hosted Windows runner) | ✅ | #13 / PR #17 |
| Architecture rules: dependency injection, no globals, threading | ✅ | #14 / PR #18 |
| Platform/config header (`Meow2/Core/Platform.h`) | ✅ | #15 / PR #19 |
| `.editorconfig` + text-file lint test | ✅ | #16 / PR #20 |
| Claude Code setup: `CLAUDE.md`, worktree workflow, Environments rewrite | ✅ | #22 / PR #23 |
| CI: RelWithDebInfo jobs (Windows MSVC + Linux Clang) | ✅ | #24 / PR #26 |
| Naming: plain data struct fields without `m_`; clang-format pinned to 19 | ✅ | #25 / PR #26 |
| README: build from a standard prompt (Visual Studio solution) | ✅ | #27 / PR #28 |
| Versioning rule (MINOR per milestone, tags, PATCH for release fixes) | ✅ | #29 / PR #30 |

**Released as `v0.1.0`.** Each milestone ends with a version bump in its closing PR (techstack.md §21).

**Done when:** `cmake --preset … && cmake --build … && ctest …` succeeds on Windows for all three configs, and CI runs it on every PR.

## M1 — Core runtime ✅
**Goal:** everything the engine needs before it opens a window: see what it's doing (logs, profiler), survive and diagnose crashes, manage memory with full attribution, run work on all cores, and ship a release zip.
**Depends on:** M0

Rough order: asserts → logging → crash dumps → config → clock → memory → events → jobs → profiler; sanitizers and packaging alongside.

| Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|
| Asserts: `MEOW2_ASSERT` (off in Release), `MEOW2_VERIFY` (always evaluates), debug break, failure handler | §3 | ✅ | #35 / PR #36 |
| `CHANGELOG.md` (Keep a Changelog), used as release notes | §21 | ✅ | #35 / PR #36 |
| API reference published to GitHub Pages (`docs.yml`) | §16.1 | ✅ | #37 / PR #38 |
| Visual Studio workflow: `windows-vs2022` presets (incl. regenerate-only), filters by Subsystem/Module/Backend, solution folders | §2 | ✅ | #37 / PR #38 |
| `Result<T>` = `tl::expected` (submodule; swap to `std::expected` with C++23) | §3, §4 | ✅ | #44 / PR #45 |
| Logging: spdlog, levels debug/info/warn/error/fatal, `[hh:mm:ss.ms]<level> Name: msg`, `Engine` + per-app loggers, file sink (log folder) + console sink (Debug/RWDI), `fatal` flushes and crashes | §7 | ✅ | #39 / PR #41 |
| Release exes use the Windows GUI subsystem (no console window) | §5, §7 | ✅ | #60 / PR #61 |
| Crash dumps: minidump on crash in **all configs**, log flush, skipped under a debugger, child-process crash test | §8 | ✅ (Windows) | #46 / PR #47 |
| Config: TOML via toml++, defaults → `config.toml` → command line, write-back | §3, §4 | ✅ | #54 / PR #55 |
| `FrameClock`: high-resolution time, delta time, frame counter | §23 | ✅ | #62 / PR #63 |
| Memory: `TrackingAllocator` (thread-safe, `MemTag`s, per-tag stats, leak report), `MallocResource` | §6 | ✅ | #50 / PR #51 |
| Memory: `BlockArena` (size-class block lists, reset keeps blocks, trim) as a `std::pmr::memory_resource`, `MemTag` | §6 | ✅ | #48 / PR #49 |
| Memory: global `operator new`/`delete` override (Debug/RWDI) + allocator hooks for libraries that have them, thread-local tag scopes | §6, §18 | ✅ (hooks land with each library) | #52 / PR #53 |
| Events: typed `EventBus` (immediate + queued, RAII subscriptions) | §22 | ✅ | #66 / PR #67 |
| Job system: enkiTS behind `JobSystem` (pinned main-thread tasks, custom allocator, per-thread index) | §19 | ✅ | #70 / PR #71 |
| Profiler: Tracy client (Debug/RWDI, localhost, on demand), zones in engine code, memory events from `TrackingAllocator`, enkiTS thread names | §3, §4 | ✅ (memory as per-tag plots) | #72 / PR #73 |
| Sanitizer presets + CI jobs: `linux-clang-asan` (ASan + UBSan) from the start, `linux-clang-tsan` with the job system | §19 | ✅ | #74 / PR #75 |
| Build metadata: git commit in the version string (`0.1.0+g1a2b3c4`) | §21 | ✅ | #68 / PR #69 |
| API docs: Doxyfile + `docs` CMake target (skipped if Doxygen isn't installed), existing headers converted to Doxygen comments, CI job that fails on undocumented public API | §16.1 | ✅ | #33 / PR #34 |
| Release packaging: CMake install rules + CPack ZIP (exes, PDBs, MSVC runtime DLLs), `release.yml` builds it on a `v*` tag and publishes a GitHub Release | §21 | ✅ | #76 / PR #77 |
| Git hooks: regenerate the Visual Studio solution after pull/rebase/branch switch when CMake files change | §2 | ✅ | #40 / PR #41 |
| Closing PR bumps the version to **0.2.0** (tag `v0.2.0`, first release zip) | §21 | ✅ | #78 / PR #79 |

**Done when:** an app logs to file and console, writes a `.dmp` on a forced crash in every config, reports leaks by tag at exit, runs jobs on all cores visible in Tracy, and the ASan/UBSan/TSan CI jobs are green.

**Released as `v0.2.1`.** `v0.2.0` was tagged on the merge of PR #79 (with the owner's go-ahead), but its release run stopped on a workflow bug after building the zip (#84), so the first GitHub Release is the patch `v0.2.1` from `release/0.2` (same engine). Crash dumps are Windows-only for now (Linux with M16). "Jobs visible in Tracy" needs the Tracy viewer, which the owner checks once by connecting it to a Debug build.

## M2 — Platform & scene foundation ✅
**Goal:** a window on screen, a real game loop and input, shared by Renderer and Player (the editor feeds the same input system from Qt in M7), plus the IDs and the entity/component store everything after it builds on.
**Depends on:** M1

Rough order: window events → game loop → input → IDs → scene/ECS → file system.

| Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|
| SDL3 window: one window, API-neutral, native handle; size/position/mode in the config | §9 | ✅ | #56 / PR #57 |
| Window events (resize, move, state, focus, DPI, close, quit) on the `EventBus`; polled getters stay for current values | §9, §22 | ✅ | #82 / PR #83 |
| Game loop: `tick()` with fixed timestep (`fixedUpdate` 0..n times), `update`, `render(alpha)`, clamped frame time; the editor ticks from a Qt timer | §23 | ✅ | #87 / PR #88 |
| `InputSystem`: engine `Key` (HID scan codes), mouse, gamepad; polling (`isDown`, `wasPressed`, …) + input events on the `EventBus`; presses latched for `fixedUpdate` | §9 | ✅ | #89 / PR #90 |
| `SdlInputSource` (keyboard/mouse/text) and `SdlGamepadSource` (Player and Renderer; the editor gets `QtInputSource` in M7) | §9 | ✅ | #91 / PR #92 |
| IDs: 128-bit `Uuid` (snowflake-style UUIDv8: time, sequence, kind, random node), `EntityId`/`AssetId` wrappers, lock-free `UuidGenerator`, text form | §24 | ✅ | #93 / PR #94 |
| Scene/ECS: EnTT in `Scene`, `EntityId` ↔ `entt::entity`, pools created at startup, `MemTag::Scene` (part 1); command buffers for jobs, transient entities (part 2) | §25 | ✅ | #95 / PR #96, #97 / PR #98 |
| Virtual file system (`FileSystem`): virtual paths, folder mounts (read-only / read-write), atomic writes, thread-safe | §3 | ✅ | #99 / PR #100 |
| Closing PR bumps the version to **0.3.0** | §21 | ✅ | #101 / PR #102 |

**Done when:** Renderer and Player run a fixed-timestep loop driven by SDL input and window events from the `EventBus`, and a `Scene` creates, finds by `EntityId` and destroys entities, with structural changes from jobs applied through command buffers (TSan job green). Transforms wait for M3's math.

**Released as `v0.3.0`** (tag on the merge of PR #102, with the owner's go-ahead).

## M3 — Math ✅
**Goal:** one coordinate convention, used consistently: math types and helpers, transforms and the transform hierarchy in the scene, a camera with reversed-Z projections, the bounding volumes and rays that culling (M5/M6) and editor picking (M7) need, and the general-purpose tools around them: SIMD batches, deterministic random numbers, colours, easing and splines, vertex packing.
**Depends on:** M0 (math), M2 (the transform hierarchy lives in the `Scene`)

Rough order: DirectXMath + types → SIMD baseline → scalar helpers, random numbers, colours → quaternions → transforms → easing and splines → projections and camera → bounds and culling → rays → packing → transform hierarchy.

| Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|
| DirectXMath submodule (`may2026`, owner-approved) + `sal.h` shim for Linux; `Meow2/Math` types: `Vec2/3/4`, `Quat`, `Mat4` for storage vs `XMVECTOR`/`XMMATRIX` for computation, load/store, constants, `nearlyEqual`, `std::formatter` and GoogleTest printers | §10 | ✅ | #103 / PR #104 |
| SIMD: **AVX2 baseline on x64** (owner decision 2026-11-05; with FMA3 and F16C: `/arch:AVX2`, `-mavx2 -mfma -mf16c`, DirectXMath's `_XM_AVX2_INTRINSICS_`), a CMake option (`MEOW2_SIMD=AVX2|SSE4.2`) so it can be lowered; a CPU check at startup that shows a clear message on a CPU without AVX2 instead of crashing on an illegal instruction; NEON on arm64; alignment rules; batch helpers over arrays (transform N points, N spheres vs a frustum) for the systems that process thousands of items | §10, §19 | ✅ | #105 / PR #106 |
| Scalar helpers: radians ↔ degrees, `lerp`, `clamp`, `saturate`, `wrapAngle`, `smoothstep` | §10 | ✅ | #107 / PR #108 |
| Random numbers: a small, fast, seedable generator (PCG32 or xoshiro), one per system or thread, never global; our own ranges and distributions (floats, ints, unit vectors, points in a sphere), because `std::` distributions give different results on MSVC and libstdc++; the same sequence on every platform for replays | §10, §18 | ✅ | #109 / PR #110 |
| Colours: linear `Color` (float RGBA) and `Color8` (8-bit sRGB), exact sRGB ↔ linear conversion, HSV, premultiplied alpha, named constants | §10 | ✅ | #111 / PR #112 |
| Quaternions: axis-angle, Euler angles with a documented order (yaw Y, pitch X, roll Z), look rotation, `slerp`, normalise, angle between | §10 | ✅ | #113 / PR #114 |
| `Transform` (TRS: position, rotation, scale): to/from matrix, compose, inverse, transform a point/direction, interpolate (for `render(alpha)`) | §10, §23 | ✅ | #115 / PR #116 |
| Easing and splines: the standard easing curves (quad, cubic, sine, expo, back, elastic, bounce; in/out/in-out); Catmull-Rom, cubic Bézier and Hermite splines for points and rotations; arc-length parameterisation (constant speed along a path) | §10 | ✅ | #117 / PR #118 |
| Projections: reversed infinite-Z perspective and reversed-Z orthographic (left-handed, depth 0..1); the Vulkan Y-flip convention checked by tests | §10, §11 | ✅ | #119 / PR #120 |
| Camera: view matrix from a transform, field of view/aspect/near, screen ↔ world (project/unproject), its frustum; camera-relative positions for rendering (§10 large worlds) | §10 | ✅ | #121 / PR #122 |
| Bounding volumes and culling: AABB, sphere, oriented box, frustum (DirectXCollision); contains/intersects; frustum vs AABB/sphere | §10, §13 | ✅ | #123 / PR #124 |
| Rays and picking: a ray from a screen point; ray vs plane, sphere, AABB, triangle (editor picking, M7) | §10 | ✅ | #125 / PR #126 |
| Vertex packing and quantisation: half floats, unorm/snorm 8/16, octahedral normals (2 × 16 bit), tangent frames as a packed quaternion, positions quantised to 16 bit inside a mesh's bounds; round-trip error bounds tested | §10, §11 | ✅ | #127 / PR #128 |
| Transform hierarchy in the `Scene`: `LocalTransform`, `WorldTransform`, `Parent`; world transforms updated by depth level in parallel jobs with the SIMD batch helpers; dirty flags; the previous transform kept for `render(alpha)` | §23, §25 | ✅ | #129 / PR #130 |
| Closing PR bumps the version to **0.4.0** | §21 | ✅ | #131 / PR #132 |

**Done when:** the projection matrices match hand-checked values in tests, a parented hierarchy of 100k entities updates its world transforms in parallel (TSan job green), a ray from a screen point picks the right AABB, the same seed gives the same random sequence on Windows and Linux CI, and packed vertices round-trip within their documented error.

**Released as `v0.4.0`** (tag on the merge of PR #132, with the owner's go-ahead). Stacked PRs #108 → #130 implemented the rows; each one says what it covers.

**Not in M3:** noise (Perlin/simplex): most noise is generated on the GPU in shaders; a CPU version comes with the first CPU user (terrain heights for physics, camera shake, procedural placement). Large-world precision: see techstack §10; only the cheap parts (camera-relative rendering, one `WorldPosition` type) are planned now.

## M4 — Shaders and assets ✅
**Goal:** one HLSL source compiled to DXIL and SPIR-V, managed as assets (source → cooked object) with permutations and macros set in one place, built by CMake, reloadable while an app runs, and ready for a bindless, GPU-driven renderer.
**Depends on:** M2 (file system, IDs, events), M1 (jobs, config)

Rough order: DXC → compiler → asset core → shader assets and permutations → cooker → build step → bindless contract → hot reload.

| Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|
| DXC dependency: pinned release v1.9.2609, downloaded at configure time with a SHA-256 check, same version on Linux and Windows and in CI; development only for now (not in the release zip, see techstack §4) | §4, §12 | ✅ | #135 / PR #136 |
| `ShaderCompiler`: HLSL → DXIL and SPIR-V (SM 6.6, Vulkan 1.3), debug and optimised, defines, includes through the VFS, errors with file and line as `Result` | §12 | ✅ | #137 / PR #138 |
| Asset core: `AssetManager`, `.meta` sidecars with stable `AssetId`s, typed handles, loading through the VFS, thread-safe, `MemTag::Assets` | §13a, §24 | ✅ | #139 / PR #140 |
| Shader assets and permutations: entry points, option axes and defines in the `.meta`, `ShaderVariantKey`, unknown options rejected, a warning on too many variants | §12 | ✅ | #141 / PR #142 |
| Cooker and `.m2shader`: bytecode per variant, entry point and target, versioned file, cache key from source, includes, `.meta`, flags and compiler version; `ShaderAsset` loads it with no compiler | §12 | ✅ | #143 / PR #144 |
| Build step: `Meow2ShaderCompiler` tool, `meow2_add_shaders()` in CMake, `shaders/` folder; only changed shaders recook | §12 | ✅ | #145 / PR #146 |
| Bindless contract: `Common.hlsli`, heap access through `ResourceDescriptorHeap`, push-constant layout, structs shared between C++ and HLSL with size checks | §11, §12 | ✅ | #147 / PR #148 |
| Hot reload: watch sources and `.meta` files, recompile on a job, `ShaderReloaded` on the `EventBus`; a failed compile keeps the old shader | §12, §22 | ✅ | #149 / PR #150 |
| Closing PR bumps the version to **0.5.0** | §21 | ✅ | #151 / PR #152 |

**Done when:** one shader with permutations cooks to DXIL and SPIR-V on Windows and to SPIR-V on Linux CI; the SPIR-V passes `spirv-val`; the same bindless HLSL compiles for both targets; editing an included file recooks only what depends on it, and a second cook does nothing; Player loads a `.m2shader` with no DXC present; a broken edit during hot reload logs file and line and keeps the old shader.

**Released as `v0.5.0`** (tag on the merge of PR #152, with the owner's go-ahead). DXC isn't in the release zip yet: `dxil.dll`'s licence refers to a distributables list the release doesn't contain.

**Not in M4:** GPU pipelines or running a shader (M5); glTF and textures as assets (M6, on the same asset core); the material system; a custom shader language; SPIRV-Reflect (bindless has one fixed binding layout, so reflection isn't needed; add it if a user appears).

## M5 — RHI ✅
**Goal:** draw through one interface on Vulkan and D3D12, bindless and GPU-driven from the start, and switch between them while running.
**Depends on:** M2, M3, M4

Planned as six PRs, each a group of related rows (AGENTS.md §2). New submodules and tools need the owner's approval first.

| PR | Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|---|
| 1 Vulkan bring-up | Submodules: Vulkan-Headers, volk, VulkanMemoryAllocator | §4 | ✅ | #155 / PR #156 |
| 1 | `IRhiDevice`, `IRhiCommandList`, `IRhiSwapchain`, `createRhiDevice(backend, desc)`, typed handles (index + generation) | §11 | ✅ | #155 / PR #156 |
| 1 | Device and queues, validation messages to the `RHI` logger, object names | §11 | ✅ | #155 / PR #156 |
| 1 | Capability check at startup: required features, a clear message on an unsupported GPU, a written minimum spec | §11 | ✅ | #155 / PR #156 |
| 1 | Swapchains: more than one per device (ImGui viewports, the Qt viewport), resize, minimise; clear screen in Renderer | §9, §11 | ✅ | #155 / PR #156 |
| 2 Resources and first triangle | Buffers, textures, samplers through VMA under `MemTag::Rhi` | §6 | ✅ | #157 / PR #158 |
| 2 | Deferred destruction: resources and bindless indices are freed only after the GPU has finished with them | §11 | ✅ | #157 / PR #158 |
| 2 | Barriers (synchronization2), dynamic rendering | §11 | ✅ | #157 / PR #158 |
| 2 | Bindless heap: one layout, index allocator, push constants, on the M4 `Common.hlsli` contract | §11, §12 | ✅ | #157 / PR #158 |
| 2 | Graphics and compute pipelines from `.m2shader`, pipeline cache on disk, up-front creation | §11 | ✅ | #157 / PR #158 |
| 2 | Pipelines rebuilt on `ShaderReloaded` | §12, §22 | ✅ | #157 / PR #158 |
| 2 | Triangle through bindless: the first time an M4 shader really runs | §12 | ✅ | #157 / PR #158 |
| 3 Frame infrastructure | `FrameArena` (reset by fence), upload ring, CPU readback | §6 | ✅ | #159 / PR #160 |
| 3 | Frame packet / extract step in the game loop | §23 | ✅ | #159 / PR #160 |
| 3 | Headless rendering: draw to a texture with no window and read it back (M6 golden images, CI) | §13 | ✅ | #159 / PR #160 |
| 3 | Debug tools: pass markers, RenderDoc in-app capture; Tracy GPU zones; GPU memory stats per tag | §3, §11 | ✅ | #159 / PR #160 |
| 3 | Command lists per job thread, submitted in a given order; lookups that don't block each other | §11, §19 | ✅ | #159 / PR #160 |
| 3 | RenderDoc loaded by the app; F11 opens the capture in its window | §11 | ✅ | #161 / PR #162 |
| 4 GPU-driven path | Render graph, small at first: passes and automatic barriers, compiled on the main thread and recorded in parallel, one job per pass or group of small passes (owner decision 2026-11-07); transient memory aliasing later | §3, §11, §19 | ✅ | #163 / PR #164 |
| 4 | Vertex pulling with the `Packing.h` formats | §10 | ✅ | #163 / PR #164 |
| 4 | Indirect draws with a count buffer, compute frustum culling | §11 | ✅ | #163 / PR #164 |
| 4 | Many-instance test scene, reversed-Z depth check | §10 | ✅ | #163 / PR #164 |
| 5 D3D12 parity | Submodules: D3D12MemoryAllocator, DirectX-Headers; Agility SDK | §4 | ✅ | #165 / PR #166 |
| 5 | Everything above on D3D12, the same shared tests on both backends; PIX markers | §11 | ✅ | #165 / PR #166 |
| 5 | Device loss reports: DRED on D3D12, `VK_EXT_device_fault` on Vulkan | §8 | ✅ | #165 / PR #166 |
| 5 | Look into capturing from the app with PIX (D3D12) and Nsight Graphics (NVIDIA), as with RenderDoc; each needs its own SDK or library approved first | §11 | ✅ | #165 / PR #166 |
| 6 Hot swap and close | Resource registry, recreate from CPU descriptions, swap on the same window | §11 | ✅ | #167 / PR #168 |
| 6 | Closing PR bumps the version to **0.6.0** | §21 | ✅ | #167 / PR #168 |

**Done when:** the same scene renders on both backends with validation clean; 100k instances are culled in compute and drawn indirectly; a second run creates pipelines from the cache; a Vulkan ↔ D3D12 swap works while running; readback returns the right pixels; a RenderDoc capture of a bindless frame opens and shows named passes.

**Released as `v0.6.0`** once PR #168 is merged and tagged (with the owner's go-ahead).

**Not in M5:** mesh shaders and meshlets, ray tracing, HZB occlusion culling, HDR output, async compute (mesh shaders and meshlets in M6, the rest in M14).

## M6 — glTF scenes and Meow2Renderer ✅
**Goal:** open the Khronos glTF 2.0 sample scenes in Meow2Renderer through the same `Scene` the editor and player use, draw them with metallic-roughness PBR on both backends, catch regressions with golden images, and give Renderer its ImGui shell. The old M7 was merged in (owner decision 2026-11-07); scene files moved to M7, the Editor (owner decision 2026-11-09); the rest of advanced rendering is M14.
**Depends on:** M5

Planned as four PRs (PR 2, scene files, moved to M7), plus PRs 6, 7 and 8 for the owner's feedback on the debug tools, deferred shading and shadows. glTF is an import source, never the scene format: the engine's own `.m2scene` holds scenes (M7).

| PR | Feature | Notes (techstack.md) | Status | Issue / PR |
|---|---|---|---|---|
| 1 glTF import and first light | cgltf v1.15 (submodule) and `stb_image.h` (copied in), owner-approved | §4 | ✅ | #169 / PR #170 |
| 1 | Importer: `.gltf`/`.glb` through the VFS, data URIs, right- to left-handed, node tree, materials, PNG/JPEG images | §10, §13 | ✅ | #169 / PR #170 |
| 1 | `MeshRenderer` and the bridge to the GPU scene: UVs, textures and materials in `GpuScene` (restored after a backend switch), instances gathered from the `Scene` | §25 | ✅ | #169 / PR #170 |
| 1 | On-demand sample fetch (`cmake/FetchGltfSample.cmake`), `renderer.scene` | §13 | ✅ | #169 / PR #170 |
| 3 PBR | Metallic-roughness PBR, normal maps with tangents, occlusion, emissive, vertex colours | §11 | ✅ | #174 / PR #177 |
| 3 | `.m2texture`: cooked textures with a format field and mips, BC7 and BC5 through DirectXTex (owner-approved), a texture cache; glTF samplers; texture transforms | §13a | ✅ | #174 / PR #177, #183 / PR #185 |
| 3 | Double-sided materials and mirrored (negative-scale) nodes; alpha blending, sorted | §11 | ✅ | #174 / PR #177 |
| 3 | Image-based lighting from an environment map: a physically based sky (Hillaire, owner choice) lights the scene | §11 | ✅ | #180 / PR #181 |
| 4 Renderer app | Dear ImGui docking shell (submodule, owner request), frame and memory stats per tag; scaled for the display, 1080p default window | §2, §7 | ✅ | #172 / PR #173, #175 / PR #176 |
| 4 | Backend switch button, capture button (the same as F11) | §11 | ✅ | #172 / PR #173 |
| 4 | Scene browser: the sample list, which are downloaded, fetch on click, open any `.gltf`/`.glb` | §13 | ✅ | #172 / PR #173 |
| 4 | Theme (owner request): pure black with a red accent in Renderer and Editor, Barlow Semi Condensed and Consolas, app icons (cat; E and R badges), asset icons | §2 | ✅ | #178 / PR #179 |
| 4 | Log console (the engine's `ConsoleBuffer`, in Consolas), settings window for debug tools saved to the TOML config, saved window layout | §7, §11 | ✅ | #188 / PR #189 |
| 4 | Cameras until the editor's rigs (owner request): orbit, fly (noclip), the file's glTF cameras; glTF node animations played on the scene, so animated cameras work | §10 | ✅ | #188 / PR #189 |
| 4 | Rendering debug tools (owner request): the scene in HDR with a tone-map pass and separate opaque/sky/blended passes; a live render-graph view with a pass view; in-memory frame capture (F9); debug views, wireframe, overdraw, frozen culling; windows docked as tabs. Only in Renderer (and later the editor), never in games | §11 | ✅ | #190 / PR #191 |
| 4 | Window sizes in logical units (follow display scaling), first-run size 80 % of the display (owner decision 2026-11-10) | §9 | ✅ | #190 / PR #191 |
| 5 Verification, meshlets and close | **meshoptimizer** (submodule, owner-approved 2026-11-09): vertex cache and overdraw optimisation at import | §4 | ✅ | #192 / PR #193 |
| 5 | **Meshlets** (owner request, pulled forward from M14): clusters from meshoptimizer, culled per cluster, drawn with mesh shaders where the GPU has them; the indirect path stays for the rest; tested on a glTF sample scene | §11 | ✅ | #192 / PR #193 |
| 5 | Golden-image tests per backend (label `visual`), from fixed glTF cameras; new goldens only with the owner's sign-off | §13 | ✅ | #194 / PR #195 |
| 5 | The 25 suggested scenes: test scenes first, then the showcase ones (DamagedHelmet the first goal) | §13 | ✅ | #194 / PR #195 |
| 5 | Closing PR bumps the version to **0.7.0** | §21 | ✅ | #194 / PR #195 |
| 6 Debug tools | Owner feedback on the debug tools: the render graph as a node graph (pins, wires coloured by kind, click a pin to see its resource), the frozen camera's frustum drawn as lines, an infinite grid drawn in compute, view buttons; RHI line-list pipelines | §11 | ✅ | #196 / PR #197 |
| 7 Deferred shading | Owner requests: deferred shading (G-buffer, lighting from depth, forward kept as a setting), the Position debug view from a debug-only pass, debug passes dashed in the render graph, screenshots of the Renderer's own frame, translucent windows; RHI: several colour targets, swapchain readback | §11 | ✅ | #198 / PR #199 |
| 8 Shadows (last of M6) | Owner request: cascaded shadow maps for the sun (four cascades, stable and texel-snapped, soft PCF edges) in forward and deferred shading; static casters drawn into a cached map only when it goes stale, movable casters drawn every frame over a copy of it; Renderer marks what glTF animations move; SHADOWS setting, Cascades view; RHI depth-only passes | §11 | ✅ | #202 / PR #203 |

**Suggested scenes:** first light (Box, BoxTextured, Duck, Avocado); coordinates (OrientationTest, NegativeScaleTest, TextureCoordinateTest); PBR (MetalRoughSpheres, MetalRoughSpheresNoTextures, EnvironmentTest); normal maps (NormalTangentTest, NormalTangentMirrorTest); textures and colour (TextureSettingsTest, TextureTransformTest, VertexColorTest); transparency (AlphaBlendModeTest); showcase (DamagedHelmet, FlightHelmet, WaterBottle, BoomBox, Lantern, Corset, SciFiHelmet); stress (Sponza, ABeautifulGame).

**Done when:** the suggested scenes open in Renderer on both backends with validation clean and match their golden images; a meshlet-drawn sample scene matches the indirect path.

**Released as `v0.7.0`** once PR #203, M6's last PR (owner decision 2026-11-14: shadows moved into M6), is merged and tagged on its merge commit (with the owner's go-ahead). The version was set to 0.7.0 by PR #195. Every suggested scene matches its reference screenshot except where the reference uses another view or environment; ABeautifulGame's glass (`KHR_materials_transmission`) drew opaque until M14 (#335).

**Not in M6** (M14): skinning, morph targets, Draco and meshopt compression, Basis Universal textures, `KHR_materials_*` extensions. Node animation is played in Renderer only, without an animation system.

## M7 — Editor ✅
**Goal:** a Qt (≥ 6.8) editor with an editor and a game viewport, fully drivable by AI agents over MCP, saving scenes as mergeable, versioned `.m2scene` files (moved here from M6, owner decision 2026-11-09), with the Renderer's debug tools rebuilt in Qt.
**Depends on:** M6, M5, M1

From M7 on, features are tracked as GitHub issues and this file keeps only the map (owner decision 2026-11-09); the workflow change in AGENTS.md is M7's first PR. Planned as six PRs (owner decisions 2026-11-14: Qt's `QJsonDocument` for JSON, cpp-httplib for MCP's HTTP, TOML for `.m2scene`, one field-descriptor registry per component, the debug tools remade in Qt; no play/pause until physics or scripting gives it something to run).

- ✅ Qt main window with a native viewport, size/position/mode in the config — #58 / PR #59
- ✅ **PR 1 Foundation** — #210 / PR #211
  - The AGENTS.md workflow change (issue-based tracking)
  - Command system: every editor action is an undoable command in `EditorCommandRegistry` (techstack §20), parameter schemas as `QJsonDocument`; read-only queries registered the same way; one undo/redo stack; menus, toolbar and shortcuts only issue commands
  - Log console dock on the engine's `ConsoleBuffer`, only the level coloured (as in PowerShell), filters, copy
  - Settings window (editor preferences in the TOML config) and a toolbar (undo, redo, save; gizmo modes from PR 4)
- ✅ **PR 2 Viewports and the GPU scene**, split in two (2026-11-14): the engine half (several views per frame and the instance buffer, #212 / PR #213), then the editor half (#214 / PR #215)
  - An editor viewport and a game viewport (a swapchain each, on the Qt widgets' native windows), driven by `tick()` from a Qt timer; dock layout
  - A viewport that isn't visible draws nothing: no editor-camera rendering while the editor viewport is hidden
  - A `Camera` component, one marked as the game's main camera, drawn by the game viewport
  - Game viewport render scale (a drop-down: 100, 75, 50, 25 %): the scene drawn smaller, then scaled up to the viewport, for less GPU load
  - Editor camera rigs (orbit, fly, focus on the selection with F), replacing Renderer's stopgap cameras
  - `QtInputSource`: viewport keyboard/mouse → `InputSystem` while a viewport has focus
  - **GPU instance buffer, Unreal-style:** a persistent instance buffer with stable slots (free list, entity → slot); per frame only the changed transforms (from `TransformHierarchy`'s dirty flags) go into the upload ring, and a compute **scatter** pass writes them into the buffer before culling; transforms as 3×4 with the previous frame's beside them; mesh and material indices in a separate, rarely changing buffer; the camera subtracted on the GPU (room for split high/low or tile + offset positions later), so moving the camera dirties nothing
- ✅ **PR 3 Scenes and assets**, split in two (2026-11-15): the engine half (scene files, the component registry, stable mesh IDs, Meow2Renderer opening and saving `.m2scene`; #218 / PR #219), then the editor half (project folder, Assets dock, file commands, importing models; #222 / PR #223). Prefabs and cooking textures at import moved to a later PR (they need their own design)
  - **Scene files** (§25): `.m2scene` in TOML (toml++ parses, our writer keeps the order), one text file per scene, entities sorted by `EntityId`, deterministic saving so git merges edits to different entities; a format version and one per component, up and down migrations, unknown components kept, renames through aliases; each app registers the components it knows and skips the rest (Renderer ignores scripts)
  - Components describe their fields once (field-descriptor registry): files, the inspector and MCP schemas all come from it
  - Rotations: quaternions stored and used everywhere; the inspector shows Euler angles and keeps the ones the user typed as a display hint, so values don't jump between equivalent angles
  - Transform mobility field reserved (`Auto`, `Static`, `Movable`; inferred from components in M8/M14), so files need no migration later
  - A project folder (mounted through the VFS) and an asset browser dock on the `.meta` `AssetId`s, scene files first: double-click opens one; new, open, save, save-as, recent files, unsaved-changes marker and prompt
  - glTF import writes assets with `.meta` sidecars and a prefab, so re-importing keeps edits (and textures are cooked at import)
  - Scene environment (sun, sky, exposure) saved with the scene
  - Renderer opens `.m2scene`
- ✅ **PR 4 Editing**, split in three (2026-11-15): the hierarchy, inspector and edit commands first (#224 / PR #225), then GPU picking and the selection outline (#226 / PR #227), then gizmos (#228 / PR #229)
  - Scene hierarchy (create, delete, duplicate, rename, re-parent by dragging) and an inspector generated from the field descriptors (add and remove components)
  - Selection and a selection outline
  - GPU picking through a framebuffer: on a click, a scissored pass around the cursor appends `{entity, depth}` per pixel; sorted on the CPU, repeated clicks step down through transparent layers; alpha cutoff in the pick shader; gizmos win; `registry.valid()` checked after the delayed readback
  - Gizmos: translate, rotate, scale; snapping (grid, angle, scale steps); local or world space
- ✅ **PR 5 Debug tools in Qt**, split in two (owner decision 2026-11-22): the debug views, wireframe, frozen culling and its frustum, the grid and the Stats dock first, the tools moved into the engine (#230 / PR #231, with camera icons), then the render graph and frame capture (F9) (#232 / PR #233). No live pass view in the editor (Meow2Renderer is the tool for that): captured textures are read back and shown as images
  - The Renderer's ImGui tools remade as Qt docks on the same engine data: the render graph node view (pins, kinds, dashed debug passes), frame capture (F9), debug-view buttons (Position dotted), wireframe, frozen culling and its frustum, the grid, frame and memory stats
  - Capture and debug-tool settings as editor commands (nothing to undo), so MCP can use them too; saved to the TOML config
- ✅ **PR 6 MCP, headless and close** — #234 / PR #235
  - **MCP server** on cpp-httplib (submodule, pinned release): commands and queries as MCP tools, a viewport screenshot query (swapchain readback), localhost only, a per-session token, `Origin` checked, off unless `--mcp`
  - Headless mode (`--headless`): drawing without a swapchain; MCP integration tests in CI
  - Closing PR bumps the version to **0.8.0**

**Done when** (besides the list): a scene saved as `.m2scene` loads in Renderer with unknown components skipped, and an old-version scene file upgrades; an agent builds and saves a scene over MCP; moving one object uploads one transform.

**Released as `v0.8.0`** (tag on the merge of PR #235, with the owner's go-ahead). An agent building and saving a scene over MCP is the `Editor.McpHeadlessTest.AgentBuildsAScene` test. Not in M7, moved to later PRs: prefabs and cooking textures at import, MCP resources and prompts.

## M8 — Physics ✅
**Goal:** rigid bodies, modular: the backend is chosen at build time and can be turned off entirely. Before scripting, so scripts can use physics (owner decision 2026-11-09).
**Depends on:** M1, M3

Owner decisions 2026-11-26: Jolt first, behind an interface a later library (Box3D) can replace; 2D gets its own milestone (M9) with Box2D instead of a 3D world locked to a plane.

- ✅ **PR 1 Interface and Jolt** — #236 / PR #238
  - `PhysicsWorld` in `Meow2/Physics`: bodies (static, kinematic, dynamic), shapes (sphere, box, capsule, convex hull, mesh, compound), collision layers, forces and kinematic moves, ray / shape-cast / overlap queries, contact and sensor events; engine types only in the interface
  - Backends (`MEOW2_PHYSICS_BACKEND`): Jolt v5.7.0 (submodule, owner-approved), `None` builds without physics; contract tests every backend passes
  - `PhysicsLibrary` owns the library's process-wide state; its memory under `MemTag::Physics`, its jobs on enkiTS
- ✅ **PR 2 Physics in scenes and the editor** — #244 / PR #245
  - `RigidBody` and `Collider` components (field descriptors, scene files), synced with the world in `fixedUpdate`; Unity-style rules (owner decisions 2026-11-27): a Collider without a RigidBody is static, a RigidBody and its descendants' colliders are one compound, world scale scales colliders, mesh colliders are triangles when static and a convex hull on bodies
  - Editor: physics components in the Inspector, Play/Stop (Stop restores the scene; undo and file commands off while playing), the selection's collision shapes drawn as debug lines, MCP commands
- ✅ **PR 3 Characters, joints, terrain and close** — #248 / PR #249
  - A character controller (walk, jump, steps, slopes, moving platforms) and the `CharacterController` component, driven by W, A, S, D and Space in the editor's Play
  - Joints (fixed, hinge, slider, distance) and the `Joint` component; height-field terrain from a grayscale texture (`heightField` Collider)
  - Closing PR bumps the version to **0.9.0**

**Released as `v0.9.0`** once PR #249 is merged and tagged (with the owner's go-ahead). Not in M8: double precision (with the terrain/streaming work), joint motors and breakable joints, Box3D.

## M9 — 2D ✅
**Goal:** 2D games: a 2D scene project in the editor, with 2D physics and sprites, on the same engine (owner decision 2026-11-26).
**Depends on:** M7, M8

- ✅ **PR 1 2D physics** — #252 / PR #253: **Box2D** v3.2 (MIT, submodule, owner-approved 2026-11-29) in a `Physics2D` module (`PhysicsWorld2D`), modular like the 3D one (`MEOW2_PHYSICS2D_BACKEND=Box2D|None`): chain shapes for terrain, one-way platforms, 2D queries and events; scene components, joints and a 2D character come with 2D projects
- ✅ **PR 2 Sprites** — #254 / PR #255: `SpriteRenderer` (atlas regions, tint, pivot, flips, sorting layer and order, nearest or linear, 9-slice) and `SpriteAnimation` (sprite sheets), drawn by an engine `SpritePass` in the editor and Meow2Renderer after the 3D scene, tested against its depth. Built on the CPU and drawn in one instanced draw from a per-frame buffer rather than through the instance buffer (see techstack §11)
- ✅ **PR 4 Tilemaps** — #258 / PR #259: a `Tilemap` component (a tileset, tile size and spacing, cells as a list of integers) drawn through the sprite pass; `polygon`, `chain` and `tilemap` Collider2D shapes (tilemap cells traced into outlines); `tilemap.*` commands; int-list and float-list field types
- ✅ **PR 5 2D view, picking and depth** — #260 / PR #261 (owner request 2026-12-01): the toolbar's 2D button (`viewport.set2DView`) lets the editor camera orbit and fly in a 2D scene, keeping the framing; sprites and tiles picked by clicking; parallax from a perspective camera and Z; each viewport's sprites drawn with its own camera
- ✅ **PR 6 Painting tiles** — #263 / PR #265: a Tile palette dock (the tileset's tiles, Select/Brush/Fill/Erase), painting in the editor viewport with the hovered cell outlined, one undo step per stroke, Ctrl + click to pick a tile; `tilemap.floodFill`, `tilemap.setTiles` `preview`/`from`, `tilePalette.*`
- ✅ **PR 3 2D scenes** — #256 / PR #257 (owner request 2026-11-29): a scene setting (`Environment.mode`, `background`), File → New 2D scene, the editor's orthographic front view and planar gizmo, the background instead of the sky; `RigidBody2D` and `Collider2D` (box, circle, capsule, one-way, sensor) run by Play on Box2D; test scenes in the local test project
- ✅ **2D joints and a 2D character** — #270 / PR #271: `Joint2D` (fixed, hinge, slider, distance) and `CharacterController2D` (walks, jumps, steps, slopes, one-way platforms, moving platforms) on Box2D's joints and mover functions, driven by A, D and Space in Play
- ✅ **2D performance: culling and tilemap chunks** — #272 / PR #273: measured on 87 000 tiles and 20 000 sprites (sorting and uploading every quad, every view, every frame was the cost); each camera now culls before sorting, and tilemaps are built in 32 × 32 chunks only when they change. Sorting and upload follow what's on screen ([Sprites → Cost](docs/wiki/Sprites.md#cost))
- ✅ **Parallax layers and close** — #274 / PR #275: a `Parallax2D` component moves its entity's sprites and tilemaps, and those under it, at its own speed as the camera moves, and can repeat them endlessly; applied by the game viewport and Meow2Renderer, not the editor viewport. Closing PR bumps the version to **0.10.0**. (The selection outline for sprites came with #266 / PR #267; framing sprites with F and the XY grid with #268 / PR #269.)
- Later: **more 2D performance** (owner request 2026-11-29), measured first, each where a game needs it (after #273 none was needed for the measured level):
  - **A spatial grid** for separate sprites, if tens of thousands of them make culling one by one show up
  - **Static and dynamic sprites:** scenery and tilemap chunks in persistent GPU buffers uploaded once, only what moved uploaded each frame (after culling, the upload is what's on screen)
  - **Animation on the GPU:** the sprite sheet's frame picked from time in the shader, so animated sprites need no upload
  - **Atlases:** an atlas packer at import (sprites packed into one texture with padding between them, so mipmaps don't bleed), and trimmed transparent margins
  - **Overdraw:** tight meshes around a sprite's opaque pixels instead of rectangles, and opaque sprites drawn front to back with depth so hidden pixels are skipped
  - **Smaller textures:** compressed formats for painted art, smaller formats and palettes for pixel art
  - **Level streaming:** large levels in chunks (tiles, sprites, colliders) loaded and dropped around the camera; this comes before virtual texturing (M14)

**Released as `v0.10.0`** once PR #275 is merged and tagged (with the owner's go-ahead). Not in M9: Live2D-style animation (moved to M14, owner decision 2026-12-05) and the 2D performance items above, which wait until a game needs them.

## M10 — Scripting ✅
**Goal:** gameplay code outside the engine: scripts that drive entities and physics, edited and reloaded from the editor (owner request 2026-11-09).
**Depends on:** M7, M8

Owner decisions 2026-12-05: **Lua and .NET**, both built into the editor and picked per script by its file extension (as Godot does), one picked at build time for exported games; one shared `Scripting` module (the Script component, the lifecycle, one API description every language binds) with shared contract tests; Lua first. Lua 5.4 and sol2 approved as submodules; the .NET SDK needs approval when its PR starts.

- ✅ **PR 1 Scripting core and Lua** — #276 / PR #277: the `Script` component, `ScriptScene` (lifecycle, errors with file and line, hot reload keeping state), the language-neutral API (`entity`, `scene`, `input`, `time`, `log`), Lua 5.4 through sol2 in a sandbox under `MemTag::Scripting`; the editor's Play runs scripts, `script.create`, scripts in the Assets dock
- ✅ **PR 2 Physics, events and properties** — #278 / PR #279: forces, impulses and velocities, ray and overlap queries and contact and sensor callbacks from scripts (3D and 2D); script properties (the script's plain values) overridden per entity as `name=value` text in the Script component (version 2), edited in the Inspector, listed by `script.describe`; `require` between scripts, relative to the requiring file, reloaded when a required file changes
- ✅ **PR 3 .NET and close** — #280 / PR #281: C# scripts on .NET 10 (hosted through `hostfxr`, compiled in-process by Roslyn into collectible load contexts; SDK and Roslyn owner-approved 2026-12-06) behind the same API and contract tests, picked by `.cs`, side by side with Lua; `script.create` writes C# templates; closing PR bumps the version to **0.11.0**

## M11 — Audio ✅
**Goal:** sound in games: music, effects and 3D sound sources on entities, played from scripts and placed in the editor (owner decision 2026-11-14: after scripting, before export).
**Depends on:** M1 (jobs, memory), M2 (scene), M4 (assets), M7, M10

Owner decisions 2026-12-06: **miniaudio** (submodule, approved); planned as one PR, then a second (owner request: "continue working on it") closes the milestone instead.

- ✅ **PR 1 Audio** — #282 / PR #283
  - `AudioSystem` on miniaudio 0.11.26 (`MEOW2_AUDIO_BACKEND=Miniaudio|None`): sounds, voices with fades, buses (master, music, effects, ui), 3D placement from a listener, mixed on miniaudio's thread; device, silent and manual (test) outputs; memory under `MemTag::Audio`
  - Sound assets (`.wav`, `.mp3`, `.flac`, `.ogg`) with an `AssetId` and a `.meta` setting: decoded once or streamed (auto above 1 MiB); `SoundBank` loads them on first use
  - `AudioSource` and `AudioListener` components (scene files, Inspector, MCP); `AudioScene` plays them while the game runs, following moving sources
  - Scripts (Lua and C#): an entity's `playSound`, `stopSound`, `setSoundVolume`; `audio.play` with options as a record (Lua tables, C# `new Record { … }`), voices and bus volumes; an entity destroyed in one physics callback reaches the next as nil
  - Editor: Play plays sound, Pause pauses it; bus volumes in Settings; sounds in the Assets dock (double-click previews), the Inspector lists sounds by path; `sound.info`, `sound.setSettings`, `sound.preview`, `sound.stopPreview`, `audio.state` over MCP
  - Set the version to **0.12.0**
- ✅ **PR 2 Mix, variation, 2D and close** — #284 / PR #285
  - Buses: a `voice` bus; fades (`fadeBus`); ducking under another bus; per-bus effects (low-pass, high-pass, echo, reverb), saved as the scene's `MasterBus` … `VoiceBus` settings and changed by scripts
  - Variation: sound groups (`.m2soundgroup`: random, no repeat, sequence, shuffle) and per-play volume and pitch variation from a seeded random generator
  - 2D: in a 2D scene, sources are panned by X and attenuated in the XY plane
  - Editor: an Audio dock (buses and voices), a sound group window, source ranges drawn in the viewport, bus settings in Scene settings; `soundGroup.*` over MCP
  - OGG Vorbis has played since PR 1; no test plays a real `.ogg` file yet (no encoder to make one)

**Released as `v0.12.0`** once PR #285 is merged and tagged (with the owner's go-ahead). Not in M11: Doppler, sound in `Meow2Player` (with export, M13).

## M12 — Game UI ✅
**Goal:** the built-in UI used by exported games.
**Depends on:** M5

Owner decisions 2026-12-12: text through **stb_truetype** as signed distance fields; UI made of **entities with UI components** (uGUI-style), so it lives in scenes, the Inspector, scripts and MCP; **anchors and layout groups**; every common widget. Planned as three PRs.

- ✅ **PR 1 Canvas, layout, images and text** — #286 / PR #287: `UiCanvas` (scaled from a reference resolution), `UiRect` (anchors, pivot), `UiImage` (9-slice), `UiText` (SDF fonts from `.ttf`/`.otf` assets, outline, shadow, wrapping), `UiLayoutGroup` and `UiLayoutElement`; `UiPass` after the tone map with clip rectangles; drawn by the editor's game viewport and Meow2Renderer; `ui.create`, `ui.layout`, `font.info`; scripts set text
- ✅ **PR 2 Canvas editing, input and widgets** — #288 / PR #289: Unity-style canvas editing in the editor viewport (the UI view, the Rect tool, anchor presets; owner request 2026-12-12); focus and navigation (mouse, keyboard, gamepad), button, toggle, slider, progress bar, colour tints, script events
- ✅ **PR 3 Text input, scrolling, regex, rich text and close** — #290 / PR #291: input fields (content types, limits, character and validity patterns, caret, selection, clipboard), scroll views with masks and scrollbars, drop-downs, the mouse wheel on sliders and explicit navigation links; our own linear-time regex (owner request: engine, input fields and scripts) and TextMeshPro-style rich text (owner request); closing PR bumps the version to **0.13.0**

**Released as `v0.13.0`** once PR #291 is merged and tagged (with the owner's go-ahead). Not in M12: drag-and-drop, IME composition, elastic scrolling.

## M13 — Export ✅
**Goal:** the editor produces a standalone game.
**Depends on:** M7, M10, M11, M12

Owner decisions 2026-12-13: **one package file** with a table of offsets, files compressed with **zstd** (submodule approved) and unpacked only at run time; **one script language per project**, chosen when it's made and never changed (older projects ask once on open; scripts in the other language are errors, not deleted); the **.NET runtime shipped beside** a C# game; a **WiX MSI** installer. Planned as four PRs.

- ✅ **PR 1 Package format, zstd and the project language** — #292 / PR #293: `.m2pak` (`Package`, `PackageWriter`, read-only package mounts in the VFS), `ProjectFile` and `packGame`; `project.info`, `project.setScriptLanguage`, `project.setStartScene`, `project.pack`; Play and `script.create` keep to the project's language
- ✅ **PR 2 Player runs a package** — #294 / PR #295: a `Game` subsystem (`GameWorld`, `GameRenderer`, `GameSession`) shared by the editor's Play and `Meow2Player`, which opens a package (`--package`, or the one beside it), names its window after the game and runs the start scene with physics, scripts, sound and UI; C# compiled when packing (owner decision 2026-12-13), one assembly per script, so games never load Roslyn; the `Meow2Packer` tool; Lua and C# fixture games played by smoke tests
- ✅ **PR 3 Export** — #296 / PR #297: File → Export game… and `project.export`: a folder with `Meow2Player` renamed to the game, the package, the runtime DLLs and, for C# games, .NET (without Roslyn), built in the background and swapped in whole; the best player of the editor's version is shipped, with a warning for a Debug one; `Meow2Packer --export`; the Player's clipboard
- ✅ **PR 4 Installer and close** — #298 / PR #299: an optional `.msi` built with WiX 7 (owner-approved 2026-12-18) with every export: per user, shortcuts, updates through a game ID kept in the project file; the C++ runtime stays beside the game instead of `vc_redist` (owner decision 2026-12-18); closing PR bumps the version to **0.14.0**

**Released as `v0.14.0`** once PR #299 is merged and tagged (with the owner's go-ahead). Not in M13: exporting for other platforms (M16), code signing, an icon per game, a setup wizard.

## M14 — Advanced rendering ✅
**Goal:** what comes after PBR, once the editor is up (owner decision 2026-11-07).
**Depends on:** M6, M7

- ✅ **Materials and textures** (owner request 2026-11-28, pulled forward) — #246 / PR #247: `.m2material` files and material instances (Unreal-style, on the PBR shader), per-slot overrides on MeshRenderer, texture import settings, a material editor and texture viewer window per asset; a node graph later
- **Lights and shadows** (owner request 2026-12-18), planned as four PRs:
  - ✅ **PR 1 Lights, tiled rendering and automatic exposure** — #300 / PR #301: the `Light` component (point, spot) in the editor, scripts, MCP and glTF files; tiled light culling for deferred, forward (Forward+) and blended surfaces; exposure from a luminance histogram
  - ✅ **PR 2 Shadow maps with soft penumbras** — #302 / PR #303: spot and point light shadows in one atlas, static casters cached; penumbras that widen with distance (PCSS), for the sun too
  - ✅ **PR 3 Ray-traced shadows** — #304 / PR #305: ray queries on both backends, for the sun and the four lights largest on screen, denoised with AMD's FidelityFX shadow denoiser (owner decision 2026-12-19); the shadow maps stay as the fallback and for forward and blended surfaces; motion vectors in the G-buffer
  - ✅ **2D lighting and bloom** (owner request 2026-12-20, ahead of DDGI) — #306 / PR #307: lit sprites and tilemaps, point, spot and global 2D lights, soft shadows from colliders, normal maps, emission; bloom for 2D and 3D scenes
  - ✅ **2D bounced light** — #308 / PR #309: global illumination for 2D scenes by radiance cascades; glowing sprites and lit walls light their surroundings, colliders block it; off by default
  - ✅ **PR 4 DDGI** — #310 / PR #311: our own probe-based indirect light for 3D scenes: probes on four grids around the camera, traced with ray queries or, on other GPUs, through voxels (owner request); off by default
  - ✅ Performance overlay in the editor, Meow2Renderer and the player (F3), with GPU time per pass (owner request, #320 / PR #321)
  - ✅ Upscaling: AMD's FSR and our own temporal anti-aliasing behind one step (owner decision 2026-12-25: FSR first) — #323 / PR #324
  - Later: DLSS behind the same step (approval needed), frame generation
- **More shadows** (cascaded sun shadows with a static cache are in M6, #203): shadow casters through the meshlet path, hardware comparison samplers, virtual shadow maps if needed
- **Inferred mobility**: static or movable from the components (rigid bodies, animation, scripts that write transforms, a movable parent), a runtime demotion when a "static" object moves anyway (logged in Debug), an optional override; used by every cache (shadows, ray-tracing BVH, baked data)
- **3D animation** (owner request 2026-12-24), planned as two PRs:
  - ✅ **PR 1 Skinned models** — #312 / PR #313: skins, morph targets and animations from glTF, an `Animator` that plays them in Play and in games, bent once per frame in compute so shadows, rays and motion vectors follow
  - ✅ **PR 2 Blending** — #314 / PR #315: fades between animations, an `AnimationBlend` by speed (idle, walk, run), script functions and callbacks, animation events, an Animation window in the editor
  - Later: a state machine graph (owner decision 2026-12-25: after PR 2): states and transitions edited as boxes and arrows, for what scripts do by hand until then
- **Live2D-style 2D animation**, our own (owner decisions 2026-11-29 and 2026-12-05, moved here from M9): layered 2D meshes that deform with parameters (breathing, blinking, head turns) and bones, edited in the editor; no Cubism SDK
- Compression: Draco and meshopt meshes, Basis Universal textures
- **Material extras** (glTF's `KHR_materials_*` extensions; owner decision 2026-12-25: before trying a game), planned as two PRs:
  - ✅ **PR 1 Coatings** — #331 / PR #332: clear coat, sheen, reflection strength and tint, index of refraction, stronger glow; in models, material files, the material editor and MCP
  - ✅ **PR 2 Glass and liquids** — #335 / PR #336: see-through, frosted and tinted glass that bends what is behind it and deepens in colour with its thickness; in models, material files, the material editor and MCP
- ✅ **Ambient occlusion and screen-space reflections** (owner request 2026-12-26, before glass) — #333 / PR #334: corners and contacts darken, and polished surfaces reflect what is on screen; both scene settings, off by default
- ✅ **Fog and light shafts** (owner decision 2026-12-26) — #337 / PR #338: distance and height fog lit by the sun, the sky and the lamps, with their beams where shadows cut them; a scene setting, off by default
- ✅ **Colour grading and camera effects** (owner decision 2026-12-26) — #339 / PR #340: contrast, saturation, white balance and tints per scene; depth of field, motion blur, vignette, film grain and colour fringing; off by default
- **Virtual texturing** (megatexture-style), only if a game needs it (owner question 2026-11-29): huge unique textures split into tiles and streamed in at the detail the camera needs, through a feedback pass, a page table and a tile cache; for 3D terrain and large hand-painted 2D worlds. 2D level streaming (M9) comes first
- ✅ Occlusion culling (two phases against a depth pyramid, per object and per meshlet), and crowds of animated characters measured and made faster: #316
- ✅ Levels of detail (owner request): simpler meshes picked by their error on screen, and characters posed less often when small or unseen: #318
- HDR output, async compute, ray tracing (PIX and Nsight for the ray-tracing pipeline)

**Released as `v0.16.0`**, together with M15, once PR #342 is merged and tagged (with the owner's go-ahead). The entries without ✅ and those marked "Later" aren't done: they wait until a game needs them (DLSS, HDR output, compressed models and textures, Live2D-style animation, the animation state machine, inferred mobility, virtual texturing).

## M15 — Game AI ✅
**Goal:** characters that find their way and decide what to do, and an editor that shows why they did it (owner request 2026-12-25).
**Depends on:** M7, M8, M10; the animation blending in M14 so they walk well

- ✅ **PR 1 Behaviour trees** — #325 / PR #326: a `.m2tree` asset with selectors, sequences, decorators, conditions and sub-trees; actions written in Lua or C#; a blackboard of values per character; interruption; what each node did is recorded
- ✅ **PR 2 Behaviour tree editor** — #327 / PR #328: in the style of the tool shown for *The Division* (owner request): the tree is edited as a graph, and while the game runs the branches the selected character goes through light up, with the result of each node
- ✅ **PR 3 Navigation** — #329 / PR #330 (owner decisions 2026-12-25: Recast Navigation v1.6.0, 3D and top-down 2D): the walkable surface built from the scene's static colliders for an agent's size, slope and step height, saved beside the scene, drawn in the viewport and rebuilt where the level changes; path finding and a `NavAgent` that steers around others; links for jumps and doors; from scripts and MCP
- Later: several agent sizes in one scene, areas that cost more to cross, platformer navigation

**Released as `v0.16.0`**, together with M14 (PR #342); 0.15 is skipped, since a version is its milestone's number plus one.

## M16 — Platforms ⬜
**Goal:** Linux and Android.
**Depends on:** M5 (Vulkan)

- Linux (X11/Wayland) build + CI
- Android (NDK, GameActivity, APK packaging)

## M17 — Gameplay foundations ✅
**Goal:** what a real 3D action game needs besides graphics, found by checking the owner's game design (a space combat roguelike, 2026-12-26) against the engine.
**Depends on:** M14 (owner decision 2026-12-26: all graphics first), M10, M12, M15. Comes before M16, whose number stays because code and docs refer to it.

- **Gameplay basics**, which most games need:
  - ✅ **PR 1 Prefabs** — #343 / PR #344: an entity with its children saved as an asset, with overrides per copy and prefabs inside prefabs; a prefab editor (owner request); spawned from scripts (no pools: measured, not needed)
  - ✅ **PR 2 Input for scripts** — #345 / PR #346: mouse movement and lock, gamepads and rumble, and named actions ("Fire" = left button or right trigger) edited in the editor and rebound by players
  - ✅ **PR 3 Scenes and saves** — #347 / PR #348: changing scenes from scripts, with values kept between them and a loading screen; named saves in the player's folder, versioned and written whole
- **Combat effects and the look of space**, planned as four PRs:
  - ✅ **PR 4 Particles, trails and beams** — #349 / PR #350: simulated and drawn on the GPU, ready-made effects with a live preview in the editor, started from scripts
  - ✅ **PR 5 Night sky and space** (owner request) — #351 / PR #352: stars, the Milky Way, painted nebulas and a moon that lights the scene and shows by day; skies made up from a seed; space has stars all the way round, planets keep their ground; ready-made skies; scene settings from scripts
  - ✅ **PR 6 Suns** (owner request) — #353 / PR #354: stars of any colour and size as entities, several in one scene, close together or kilometres apart; the brightest at the camera casts the shadows. No black holes (owner decision)
  - ✅ **PR 7 Game feel** — #356 / PR #357: slow motion, freeze frames and camera shake from scripts; materials with a glowing outline and a grid of glowing lines
  - ✅ **PR 8 Nebulas and lightning** (owner request) — #360 / PR #361: 3D textures in the RHI; clouds with depth that ships fly through, lit from inside by suns, lamps and lightning; storms strike ships at random and scripts decide what it does; scripts ask how much a cloud hides
- ✅ **PR 9 Script helpers** — #362 / PR #363: turning and aiming, torque and spin; spheres and boxes swept through space; the project's named collision layers, in the editor and in script queries; world-to-screen positions
- ✅ **PR 10 UI in the world** — #364 / PR #365: canvases that stand in the scene as panels, flat or curved, and take the mouse; arcs for round gauges; markers that follow entities, with a pointer at the screen's edge; chromatic aberration and distortion for canvases on the screen and in the world (owner request 2027-01-01)
- ✅ **PR 11 Compute shaders in a game's project** — #366 / PR #367 (owner decision 2026-12-28: GPU boids must not be built into the engine, since most games don't need them): a `.hlsl` file and a `.m2compute` file naming its buffers, values and steps; a component runs it every frame and draws its buffer as instances of a mesh; scripts set values and read small results back; cooked when the game is packed. The shader compiler ships with the editor. Boids are a sample project
- ✅ **PR 12 Large battles** — #370 / PR #371: a `FlightAgent` that flies entities through open 3D space (to a place, chasing, fleeing, circling, in formation) around each other and colliders; scripts write into the buffers of a compute shader, so a game swaps elements of its swarm for full entities near the player
- ✅ **Release 1.0** — #372 / PR #373: closes M17 (owner decision 2026-12-28; what 1.x keeps working: techstack.md §21). Bugs the owner's game finds are then fixed here and released (AGENTS.md §2.8)
- Later, not needed for 1.0: timed sequences (cutscenes, scripted events), localisation, streaming large levels, a script debugger

**Released as `v1.0.0`** once PR #373 is merged and tagged (with the owner's go-ahead).

## M18 — More graphics ⬜
**Goal:** graphics the owner asked for that the first game doesn't need (owner decision 2026-12-27: after work on the game has begun).
**Depends on:** M17, and the owner's game being under way

- **Volumetric lights**: done for the most part in M14 (#337 / PR #338: beams of the sun and the lamps in fog, cut by shadows). Left: beams from chosen lights without fogging the whole scene, and fog confined to a volume (a smoky room, a nebula)
- **Subsurface scattering**: light that enters skin, wax, marble or leaves and comes out nearby, so they look soft instead of like painted plastic; a material setting, blurred on screen for skin, and light through thin parts (ears, leaves)
- **Volumetric clouds** in a planet's sky: lit by the sun, moving, flown through, with shadows on the ground; on the ray marching made for M17's nebulas

---

## Changelog
- 2026-10-26 — Initial milestones (moved out of techstack.md §17).
- 2026-10-27 — M1 rescoped as "Core runtime" (old M1 Core & Memory + old M2 Logging & Crash, plus config, clock, events, Tracy, release packaging); old M3 Platform becomes M2 (with game loop and input design); later milestones renumbered (old M4 → M3 … old M13 → M12). RHI (M5) gains the frame arena, upload ring buffer and frame packet; handles move there.
- 2026-11-02 — M2 renamed "Platform & scene foundation" and turned into a feature table; adds 128-bit IDs (techstack §24) and the scene/ECS on EnTT (§25, submodule pending approval), plus a "done when".
- 2026-11-05 — M2 done (0.3.0); M3 (Math) expanded into a feature table with a "done when": types and helpers, SIMD baseline and batches, random numbers, colours, quaternions, transforms, easing and splines, projections, camera, bounds and culling, rays, vertex packing, transform hierarchy; DirectXMath submodule and the SIMD baseline pending owner decisions.
- 2026-11-05 — M3 done (0.4.0): every row implemented as a stack of PRs (#108–#132).
- 2026-11-06 — M4 is now "Shaders and assets", a feature table: DXC pinned, `ShaderCompiler`, asset core, shader assets and permutations, cooker, build step, bindless contract, hot reload. M5 gains bindless, GPU-driven drawing, readback and pipeline caching; M7's GPU scene is the main path; M9 gains GPU picking.
- 2026-11-06 — M4 done (0.5.0): every row implemented as a stack of PRs (#134–#152).
- 2026-11-07 — M5 is now a feature table in six PRs, adding deferred destruction, a small render graph, headless rendering, a capability check, multiple swapchains, pipeline rebuilds on shader reload and debug tools. M7 gains meshoptimizer and meshlets as an optional path.
- 2026-11-07 — M5 PR 3 gains command lists per job thread, and PR 4's render graph records passes in parallel (owner decision).
- 2026-11-07 — Owner request: capture buttons and a debug-tool settings window in Renderer (M6) and Editor (M9), saved to the TOML config; PIX and Nsight in-app capture to look into with D3D12 (M5 PR 5).
- 2026-11-07 — M5 PR 5 done: D3D12 with the Agility SDK (owner decision), DRED and `VK_EXT_device_fault`.
- 2026-11-07 — M5 done (0.6.0): hot swap between Vulkan and D3D12.
- 2026-11-07 — Owner request: Meow2Renderer's ImGui shell, scene picker and stats (M6 PR 4) ahead of scene files.
- 2026-11-07 — M6 rewritten as a feature table: M7 merged in, stopping at PBR (owner decision); scene files, PBR, the ImGui shell and golden images planned as PRs 2–5; new M13 Advanced rendering takes animation, compression, material extensions and meshlets.
- 2026-11-09 — Owner decisions: scene files move from M6 to M7; M7 is the Editor (was M9), M8 Physics (modular, backend open), M9 Scripting (new), M12 Advanced rendering and M13 Platforms swapped; meshoptimizer approved and meshlets pulled into M6 PR 5; issue-based tracking from M7; M6 PR 4 gains the stopgap cameras.
- 2026-11-10 — M6 PR 4 gains the rendering debug tools and logical window sizes (#190, owner requests).
- 2026-11-12 — M6 PR 5 split in two: meshoptimizer and meshlets (#192), then golden images, the sample scenes and 0.7.0.
- 2026-11-13 — M6 done (0.7.0): golden images for the 25 suggested scenes (#194).
- 2026-11-14 — Owner decision: the debug-tool feedback (#196 / PR #197) is M6's last PR, and `v0.7.0` is tagged on its merge.
- 2026-11-14 — Owner decisions: deferred shading (#198 / PR #199) is M6's last PR instead, with translucent Renderer windows; `v0.7.0` is tagged on its merge.
- 2026-11-14 — Owner decision: cascaded shadow maps (#202 / PR #203) join M6 as its last PR; `v0.7.0` is tagged on its merge.
- 2026-11-14 — M7 planned as six PRs with the owner's decisions (JSON, HTTP, TOML scenes, field descriptors, Qt debug tools, two viewports, gizmos, framebuffer picking, an Unreal-style GPU instance buffer); M12 gains inferred mobility and more shadow work.
- 2026-11-14 — Owner decision: Audio is M10, after Scripting; Game UI, Export, Advanced rendering and Platforms renumbered M11–M14.
- 2026-11-14 — M7 PR 1 done (#210 / PR #211); from M7 on, progress is tracked in issues (AGENTS.md §4).
- 2026-11-14 — M7 PR 2 split in two: the GPU scene's views and instance buffer (#212 / PR #213), then the editor's viewports.
- 2026-11-15 — M7 PR 2 done: the editor's viewports, cameras and Qt input (#214 / PR #215).
- 2026-11-15 — M7 PR 3 split in two: scene files and the component registry in the engine (#218 / PR #219), then the editor's project folder, asset browser and file commands.
- 2026-11-15 — M7 PR 3 done (#222 / PR #223); prefabs and cooking textures at import moved out of it.
- 2026-11-15 — M7 PR 4 split in two: the hierarchy, inspector and edit commands (#224 / PR #225), then picking, the selection outline and gizmos.
- 2026-11-21 — M7 PR 4's second half split again: GPU picking and the selection outline (#226 / PR #227), then gizmos.
- 2026-11-21 — M7 PR 4 done: gizmos with snapping (#228 / PR #229); the editor's dock tabs go on top (owner request).
- 2026-11-22 — M7 PR 5 split in two (owner decision): the debug views, grid and stats (#230), then the render graph and frame capture; no live pass view in the editor.
- 2026-11-26 — M7 PR 5 done: the editor's debug tools and stats (#230 / PR #231), then its frame capture and render graph (#232 / PR #233).
- 2026-11-26 — M7 done (0.8.0): the MCP server, headless mode and screenshots (#234 / PR #235).
- 2026-11-26 — M8 PR 1: the physics interface and Jolt (#236 / PR #238). Owner decisions: Jolt first, Box3D possible later; 2D is its own milestone, the new M9 (Box2D, sprites, 2D projects); Scripting, Audio, Game UI, Export, Advanced rendering and Platforms renumbered M10–M15. M14 gains automatic exposure (owner request).
- 2026-11-27 — M8 PR 2: physics components, Play/Stop and collider lines in the editor (#244 / PR #245), with the owner's decisions on Stop and colliders.
- 2026-11-28 — Owner request: materials and textures (#246 / PR #247) pulled forward into M14: material files and instances, slot overrides, texture settings, Unreal-style asset windows.
- 2026-11-29 — M8 done (0.9.0): the character controller, joints and height fields (#248 / PR #249).
- 2026-11-29 — M9 PR 1: 2D physics on Box2D (#252 / PR #253), owner-approved.
- 2026-11-29 — M9 PR 2: sprites (#254 / PR #255); tilemaps split into their own PR; sprites drawn from their own buffer, not the instance buffer.
- 2026-11-29 — M9 PR 3: 2D scenes and 2D physics components (#256 / PR #257); Live2D-style animation added to M9 as our own, later (owner decision).
- 2026-11-29 — Roadmap: 2D performance in M9 (culling, static buffers, GPU animation, atlas packing, overdraw, texture formats, level streaming); virtual texturing in M14, only if a game needs it (owner request).
- 2026-11-30 — M9 PR 4: tilemaps, polygon and chain colliders (#258 / PR #259); painting tiles is the next PR.
- 2026-12-01 — M9 PR 5 (owner request): the 2D view toggle, sprite picking and parallax depth (#260 / PR #261), before painting tiles.
- 2026-12-01 — Owner request: drag number fields in the Inspector to change them (#262 / PR #264), an editor improvement alongside M9.
- 2026-12-01 — M9 PR 6: painting tiles (#263 / PR #265).
- 2026-12-03 — Sprite framing (F) and the XY grid in 2D scenes (#268 / PR #269).
- 2026-12-04 — 2D joints and a 2D character controller (#270 / PR #271).
- 2026-12-04 — 2D performance, measured first: per-camera sprite culling and tilemaps in chunks built only on change (#272 / PR #273); the rest of the list stays for later.
- 2026-12-05 — M9 done (0.10.0): parallax layers (#274 / PR #275); Live2D-style animation moved to M14 (owner decision).
- 2026-12-05 — M10 planned (owner decisions): Lua and .NET side by side, picked per script by extension, one shared API; PR 1 Scripting core and Lua (#276 / PR #277).
- 2026-12-06 — M10 PR 2 done: physics, properties and `require` from scripts (#278 / PR #279).
- 2026-12-06 — M10 done (0.11.0): C# scripts on .NET (#280 / PR #281).
- 2026-12-06 — M11 done (0.12.0): sound on miniaudio, sound assets, sources, scripts and the editor (#282 / PR #283).
- 2026-12-06 — Owner request: M11 continues with PR 2 (#284 / PR #285: bus fades, ducking and effects, sound groups and variation, 2D sound, the Audio dock), which closes it instead; `v0.12.0` is tagged on its merge.
- 2026-12-12 — M12 planned as three PRs (owner decisions: SDF text through stb_truetype, UI entities and components, anchors and layout groups, all common widgets); PR 1 canvas, layout, images and text (#286).
- 2026-12-12 — M12 PR 2 gains Unity-style canvas editing (owner request): the UI view, the Rect tool and anchor presets, with the widgets (#288 / PR #289).
- 2026-12-13 — M12 done (0.13.0): input fields, scroll views, drop-downs, a regex engine and rich text (#290 / PR #291; regex and rich text owner requests).
- 2026-12-13 — M13 planned as four PRs (owner decisions: one package file, zstd, one script language per project, .NET beside the game, WiX later); PR 1 the package format and the project language (#292 / PR #293).
- 2026-12-14 — M13 PR 2: Meow2Player runs a package, the shared Game subsystem and C# compiled when packing (#294 / PR #295).
- 2026-12-15 — M13 PR 3: the editor exports a game folder that runs with nothing installed (#296 / PR #297).
- 2026-12-18 — M13 done (0.14.0): Windows installers for exported games, built with WiX (#298 / PR #299).
- 2026-12-18 — M14: lights and shadows planned as four PRs (owner decisions: tiled deferred and Forward+, automatic exposure, soft penumbras, ray-traced shadows, DDGI; FSR and DLSS later); PR 1 done (#300 / PR #301).
- 2026-12-19 — M14 PR 2: point and spot shadow maps in one atlas, and penumbras that widen with distance (#302 / PR #303).
- 2026-12-19 — M14 PR 3: ray-traced shadows with AMD's denoiser, and motion vectors (#304 / PR #305).
- 2026-12-20 — M14: 2D lighting and bloom ahead of DDGI (owner request, #306 / PR #307); radiance cascades for 2D planned after it.
- 2026-12-20 — M14: 2D bounced light done (#308 / PR #309); DDGI next.
- 2026-12-20 — M14 PR 4: bounced light for 3D scenes, our own DDGI (#310 / PR #311).
- 2026-12-24 — M14: 3D animation planned as two PRs (owner request); PR 1 skinned models (#312 / PR #313).
- 2026-12-25 — Owner request: M15 is Game AI (navigation meshes, behaviour trees with an editor that lights up the branches taken); Platforms is M16. M14: the animation state machine graph comes after PR 2 of 3D animation.
- 2026-12-25 — M14: animation blending, events and the Animation window (#314 / PR #315).
- 2026-12-25 — M14: occlusion culling, and crowds of animated characters measured (#316 / PR #317).
- 2026-12-25 — M14: levels of detail for meshes and animation, ahead of FSR and DLSS (owner request, #318 / PR #319).
- 2026-12-25 — M14: the performance overlay, ahead of FSR and DLSS (owner request, #320 / PR #321).
- 2026-12-25 — M14: upscaling with FSR and our own temporal anti-aliasing (#323 / PR #324); DLSS later.
- 2026-12-25 — M15 started with behaviour trees (owner decision): PR 1 the trees and how they run (#325 / PR #326), their editor next, then navigation meshes.
- 2026-12-25 — M15 PR 2: the behaviour tree window (#327 / PR #328); navigation meshes next (owner decision).
- 2026-12-25 — M15 PR 3: navigation meshes, path finding and agents on Recast (#329 / PR #330).
- 2026-12-26 — M14: material extras planned as two PRs; PR 1 coatings (#331 / PR #332).
- 2026-12-26 — M17 Gameplay foundations added from the owner's game design; it starts once the graphics in M14 are done (owner decision).
- 2026-12-26 — M14: ambient occlusion and screen-space reflections (#333 / PR #334), ahead of glass (owner request).
- 2026-12-26 — M14: glass and liquids (#335 / PR #336), the second PR of material extras.
- 2026-12-26 — M14: fog and light shafts (#337 / PR #338).
- 2026-12-26 — M14: colour grading and camera effects (#339 / PR #340).
- 2026-12-26 — M14 and M15 done (0.16.0, #341 / PR #342); M17 Gameplay foundations is next.
- 2026-12-26 — M17 started: prefabs, with an editor of their own (owner request) and spawning from scripts (#343 / PR #344).
- 2026-12-27 — M17 PR 2: input for scripts (#345 / PR #346).
- 2026-12-27 — M18 More graphics added (owner request): the rest of volumetric lights, subsurface scattering and volumetric clouds, after work on the game has begun.
- 2026-12-27 — M17 gains nebulas to fly through and lightning, after combat effects (owner request); sky clouds stay in M18.
- 2026-12-27 — M17 PR 3: changing scenes and saved games (#347 / PR #348).
- 2026-12-28 — M17 PR 4: particles, trails and beams (#349 / PR #350); combat effects split in two.
- 2026-12-28 — M17 PR 5: a procedural night sky and space (owner request, #351 / PR #352); game feel becomes PR 6.
- 2026-12-28 — M17 PR 6: suns of any colour and size, and several at once (owner request, #353 / PR #354); black holes dropped (owner decision); game feel becomes PR 7.
- 2026-12-28 — M17 PR 7: game feel (#356 / PR #357); combat effects are done, nebulas and lightning are next.
- 2026-12-28 — Release 1.0 closes M17, with everything planned in it (owner decision, #358): 3D textures, volumetric nebulas with lightning that strikes at random, UI in the world, large battles. GPU swarms become compute shaders in a game's project instead of an engine feature (owner decision).
- 2026-12-31 — M17 PR 8: nebulas to fly through, with lightning, and 3D textures (owner request, #360 / PR #361).
- 2027-01-01 — M17 PR 9: script helpers (#362 / PR #363); UI in the world is next.
- 2027-01-01 — M17 PR 10: UI in the world (#364 / PR #365); compute shaders in a game's project are next.
- 2027-01-01 — M17 PR 11: compute shaders in a game's project (#366 / PR #367); large battles are next.
- 2027-01-01 — M17 PR 12: large battles (#370 / PR #371); everything planned for M17 is done, release 1.0 is next.
- 2027-01-01 — M17 done (1.0.0, #372 / PR #373).
