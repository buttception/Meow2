# Occlusion culling

Skips what's hidden behind other things, on the GPU, on Vulkan and D3D12 alike. A room full of furniture behind a closed door costs almost nothing, and the frame the door opens nothing is missing. It's on by default in the editor, in games and in Meow2Renderer. Since #316.

## Use

- **Editor:** the Debug window's **Occlusion** box turns it off and on for the editor viewport (`debug.setCulling {occlusion}` over MCP; saved as `editor.debug.occlusionCulling`). The image doesn't change, only the time it takes.
- **See what it skips:** tick **Freeze**, then fly behind a wall. Culling stays as it was seen from where you froze it, so the hidden objects are missing from there.
- **Stats:** the Stats window shows how many objects are in view, how many of them were hidden and how many meshlets of the rest were (`stats.frame`: `instancesInView`, `instancesHidden`, `meshletsHidden`; all viewports together, a few frames late).
- **Meow2Renderer:** `renderer.occlusionCulling` (Settings, OCCLUSION CULLING), and the same numbers under Stats.
- **Code:** `GpuScene::setOcclusionCulling(OcclusionCulling::Off | On | Frozen, view)` and `occlusionStats(view)`. A scene created without `GpuSceneDesc::occlusionShader` never does it.

2D scenes don't use it: nothing in them is solid.

## How it works

**The question.** Whether an object is hidden depends on the depth of everything in front of it, which is only known after drawing. Drawing everything to find out would defeat the purpose.

**Two phases** solve that. From one frame to the next hardly anything changes, so last frame's depth is a very good guess:

1. `csCull` tests every instance in the frustum against the depth **pyramid** of the last frame, seen through the last frame's camera. What isn't hidden there is drawn. What is gets a 1 in the *hidden* buffer (one `uint` per instance slot).
2. The pyramid is built again from that depth.
3. `csCull` runs once more, only for the instances with a 1, against the new pyramid and the current camera. What isn't hidden after all is drawn on top.

So a wrong guess costs a little time and never a missing object: whatever phase 1 skipped is looked at again with this frame's own depth.

| Pass (names in the render graph) | What it does |
|---|---|
| Clear draw count, Clear meshlet counts | both phases' lists start empty |
| Cull instances, Task arguments | phase 1's lists |
| G-buffer (or Opaque) | draws them |
| Depth pyramid | a dispatch per level |
| Cull instances (second), Task arguments (second) | phase 2's lists |
| G-buffer: uncovered (or Opaque: uncovered) | draws them on top, clearing nothing |

**The pyramid** is a chain of ever smaller depth images (a *hierarchical Z-buffer*, HZB). Level 0 has the largest power of two that fits the depth's size each way, and each level halves the one before. A texel holds the **farthest** depth of everything it covers, so whatever is farther than that is hidden everywhere in it. Depth is reversed (1 near, 0 far), so farthest is the minimum. It's one raw buffer rather than a texture with mips: writing every level then needs no extra descriptors and no optional GPU feature.

**The test** (`shaders/Occlusion.hlsli`) puts the object's box through the pyramid's camera and takes the rectangle around it on screen, and its nearest corner. It picks the level where that rectangle is at most one texel wide, so at most 2 × 2 texels lie under it. If the nearest corner is behind all of them, the object is hidden. Whenever the answer isn't clear (the box reaches the camera, lies outside that camera's picture, or fills most of the screen) it counts as visible.

**Meshlets** get the same test, in the task shader, by a cube around their sphere. In phase 1 the hidden ones of a `TaskItem` go into phase 2's list as one more item with a bit per meshlet (`TaskItem::mask`). Meshlets of animated meshes aren't tested one by one, because their spheres describe the rest pose; the whole mesh still is.

**Overlays** (picking, the selection outline, the wireframe) may show hidden things: you can click through a wall's transparent parts, and the outline of a selected object shows through what's in front of it. So before the first overlay of a frame the lists are filled again with everything in the frustum. Those passes are marked as debug passes and only exist in frames with an overlay.

**Frozen:** the pyramid and its camera stay as they were, and there's no second phase, so what was hidden stays missing.

## What it saves

Frame times with occlusion culling off and on, in the editor without its frame limit (RelWithDebInfo, RTX 4080, two viewports of 1280 × 720, both facing the scene):

| Scene | Mesh shaders: off | on | Without them: off | on |
|---|---|---|---|---|
| 2000 DamagedHelmets behind a wall | 7.5 ms | 1.1 ms | 12.1 ms | 1.1 ms |
| The same without the wall: they hide each other | 6.6 ms | 2.4 ms | 12.0 ms | 10.0 ms |
| 200 characters behind a wall with a doorway | 2.7 ms | 2.5 ms | 2.9 ms | 2.7 ms |

It pays off where there's a lot of geometry to hide. The characters are simple and their frame is mostly CPU work, so little changes there. In small scenes (Chess, Sponza) on and off were the same within the measurement's noise, so the tests themselves cost next to nothing on this GPU.

## Limits

- Shadow maps draw what the light sees, hidden from the camera or not; they aren't tested.
- See-through surfaces are drawn one by one from the CPU and aren't tested either.
- An object is hidden only if one texel's worth of depth hides it at the level tested, so the test is careful rather than exact: an object peeking out by its box alone is drawn.

## Why this way

| Alternative | Why not |
|---|---|
| Hardware occlusion queries | One draw per object to ask, and the answer comes frames later: either wait or guess, with things popping in |
| Last frame's depth only (one phase) | Objects pop in a frame late whenever the camera turns a corner |
| Drawing chosen large objects first as occluders | Someone, or something, must choose them; two phases find them by themselves |
| Precomputed visibility (baked cells) | Bakes, only static scenes, and doors must be special |
| A CPU rasteriser | Costs CPU time and knows nothing about meshlets |

## Tests

`RhiGpu*.GpuSceneTest`, on each backend:

- `SkipsHiddenInstances`: cubes behind a wall are counted hidden, and the image is the same as without culling; stepping past the wall or removing it shows them in that very frame; frozen, they stay missing. Forward and deferred, indirect and meshlets.
- `SkipsHiddenMeshlets`: every meshlet of a half-hidden mesh is either drawn once or counted hidden.
- `OverlaysSeeHiddenInstances`: an overlay without depth testing shows a hidden cube.

The golden images are drawn with it on.

## Further reading

- Haar, Aaltonen, [GPU-Driven Rendering Pipelines](https://advances.realtimerendering.com/s2015/aaltonenhaar_siggraph2015_combined_final_footer_220dpi.pdf) (SIGGRAPH 2015): two-phase occlusion culling
- Karis, Stubbe, Wihlidal, [A Deep Dive into Nanite Virtualized Geometry](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf) (SIGGRAPH 2021): the same idea per cluster
