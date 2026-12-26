# Levels of detail

Spends less work on what's small or out of sight. Two things share the name and the switch:

- **Meshes** far away are drawn from fewer triangles.
- **Animated characters** far away are posed less often, and those nobody sees hardly at all.

Both are on by default in the editor, in games and (meshes only) in Meow2Renderer. Neither needs any setup. Since #318.

## Use

- **Editor:** the Debug window's **Levels** box (`debug.setCulling {levels}` over MCP; saved as `editor.debug.levelsOfDetail`). It switches meshes in the editor viewport, and the animation of all characters. Wireframe shows the simpler meshes best.
- **Stats:** how many objects in view were drawn as a simpler version, and how many animated characters there are, how many are posed less often and how many nobody sees (`stats.frame`: `instancesSimpler`, `characters`, `charactersReduced`, `charactersUnseen`).
- **Meow2Renderer:** `renderer.levelsOfDetail` (Settings, LEVELS OF DETAIL).
- **A character whose joints matter beyond its looks** (a script aims from its hand, a sound follows its feet): turn on **`alwaysPosed`** on its Animator. It's then posed every frame, wherever it is.
- **Code:** `GpuScene::setLevelError(pixels, view)`, `buildLevels(mesh)`; `GameWorld::setViewers(...)`, `AnimationSystem::setRate(entity, rate)`.

## Meshes

**Making them.** At import `buildLevels()` makes up to three simpler versions of each mesh with meshoptimizer's simplifier, aiming at 35 %, 12 % and 4 % of the triangles. It collapses the edges that change the least. "The least" counts more than the shape: normals, texture coordinates, vertex colours, which joints move a vertex, and where morph targets move it, so an elbow keeps the triangles it bends with.

- **They share the mesh's vertices.** A level is only another list of indices (and meshlets), so it costs little memory. A bent character's copy, which has its own vertices, gets its levels for free.
- **Open edges stay as they are,** so parts of a model that meet at one (a head and a body with different materials) still do, whatever level each has.
- **Each level knows its error:** how far its surface strays from the full one, in the mesh's own units.
- A mesh of fewer than 128 triangles gets none, nor does one with more than 6 morph targets (faces). A level that saves less than a quarter isn't kept.

**Choosing one.** `csCull` picks a level per object, on the GPU, right after the frustum test: the simplest whose error covers less than **one pixel** at the object's nearest point. So the rule is about what can be seen rather than about distances somebody has to tune, and it follows the resolution, the zoom and the object's size by itself. Both phases of [occlusion culling](Occlusion.md) use the same camera here, so they always pick the same level.

- On the meshlet path the level's own range of meshlets goes into the task list.
- On the indirect path the draw's instance number carries the level in its top two bits, and the vertex shader starts at that level's indices. (`SV_VertexID` can't carry the offset: D3D12 leaves the first vertex out of it, Vulkan doesn't.)

**Shadows** allow a texel of the *shadow map* instead of a pixel of the screen. The sun's maps are drawn with parallel rays, where size doesn't depend on distance. So a caster's level stays the same however the camera moves, and the cached maps stay valid.

**The full mesh is always used** for see-through surfaces, for ray tracing and for bounced light.

## Animation

A character costs twice: its pose (sampling the animation, moving its joints), and then bending its mesh to the pose (a matrix per joint sent to the GPU, and every vertex moved there). `Game::AnimationAudience` decides each frame, from the viewports on screen, how often each Animator is posed:

| On screen | Posed |
|---|---|
| 220 pixels or more | every frame |
| under 220 / 110 / 55 pixels | every 2nd / 4th / 8th frame, but at least every 0.15 s |
| not at all, and its shadow neither | every 32nd frame, only to know where its animation took it |

- **Time never stops.** Fades, events and callbacks run every frame for everyone, seen or not. Only the pose waits. A script that listens for a footstep hears it behind the camera too.
- **Taking turns:** every character gets a number as it comes, and that says which frame is its own. So a crowd's work is spread over the frames.
- **No stutter:** between two poses `MeshPoser` moves the mesh's joint matrices from one to the other. So it's shown up to one interval late, at a size where nobody can tell. The matrices are kept relative to the character, so it still walks smoothly when a script moves it.
- **The mesh is bent only when it shows.** In between, a character's limbs swing by about its own size per second. As long as that's under a pixel, the mesh keeps its shape (for up to 8 frames) and is only moved along with the character, which costs a matrix. At 60 frames a second that starts below about 30 pixels, and with more frames a second sooner. This saves more than the fewer poses do: without it, gliding from pose to pose had to bend every mesh every frame.
- **Whoever comes into view is right at once.** The decision comes after the cameras' transforms are up to date. Someone who was unseen and is now in view is posed on the spot (`AnimationSystem::catchUp()`), in that very frame.
- **Shadows count as being seen.** A character behind the camera is followed along the sun's rays for 100 m, and away from every nearby lamp with shadows. The test may say yes too often, never no wrongly.
- **Characters carrying something** (a mesh, a light or a sprite parented to a joint) are posed every frame while in view: what they carry follows the joint, and the moving mesh would drift from it.
- **Ones without a bending mesh** (a door that opens) are posed every frame, as before. So is everyone in a program that never tells who's looking.

## Measured

An RTX 4080, optimised build, no frame limit, two 1280 × 720 viewports, milliseconds per frame (median). The crowd is `Scenes/Performance/LevelsOfDetail.m2scene` in the test project: 400 DamagedHelmets and 500 walking characters in rows, 150 m deep.

| | Mesh shaders: off → on | Indirect path: off → on |
|---|---|---|
| The crowd, standing (editing) | 5.4 → **2.5** | 7.3 → **2.6** |
| The crowd, walking (playing) | 6.0 → **3.5** | 7.9 → **3.2** |
| 2000 DamagedHelmets | 2.3 → **1.8** | 8.5 → **3.6** |

What animation alone saves, on the indirect path with the simpler meshes on in both: 5.1 → 3.5 ms with the crowd in view, 5.2 → 2.8 ms with most of it behind the camera. These ran at 200 to 400 frames a second. At 60, a shape is held for fewer frames, so the saving in view is smaller.

## Limits

- Changing level isn't faded. At an error under a pixel the change is hard to see; at a much larger `setLevelError()` it would pop.
- Joints as entities are where the last pose left them. A script that reads a far character's hand sees it up to 8 frames old, or 32 when unseen, unless `alwaysPosed` is on.
- Mirrors and probes don't count as viewers.

## Why this way

| Alternative | Why not |
|---|---|
| Levels made by hand (`MSFT_lod`) | Work for every model; could be added on top, as a level is only a list of indices |
| Switching at distances | Someone must tune them per model, and they're wrong at another resolution or zoom |
| Levels per cluster (Nanite) | One huge mesh could be fine near and coarse far; much more machinery, for worlds we don't have yet |
| Pictures of far objects (impostors) | Cheapest of all very far away, but they must be baked and don't bend or take new light |
| Fewer joints far away | Saves part of what holding the shape saves whole |
| No smoothing between poses | Simpler, but a walk at 8 poses a second is visible even when small |
| Asking the GPU who was visible | Knows about walls too, but answers frames late, so someone stepping out would be caught in an old pose |

## Tests

- `Renderer.MeshProcessing.BuildsLevels`, `KeepsSimpleMeshes`: fewer triangles and larger errors per level, on the surface, with their own meshlets; open edges kept; nothing for simple meshes.
- `RhiGpu*.GpuSceneTest.PicksLevelsBySize`: the full mesh near, a simpler one far, the same picture, on both draw paths; `StaticShadowsStayCached`.
- `RhiGpu*.GpuSceneTest.AnimatesForWhoeverLooks`: near, far, behind the camera, casting a shadow into view, carrying something, and coming into view in one step.
- `Animation.AnimationSystemTest.UnseenKeepTheirPose`, `SmallOnesTakeTurns`.
- `Editor.DebugToolsTest.*`: the switch, saved. The golden images are drawn with full meshes.

## References

- [meshoptimizer: simplification](https://github.com/zeux/meshoptimizer#simplification)
- M. Garland, P. Heckbert, *Surface Simplification Using Quadric Error Metrics* (SIGGRAPH 1997)
- Unreal Engine: *Animation Budget Allocator* and *Update Rate Optimizations*, the same idea for characters
