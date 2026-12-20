# Sprites

Flat, textured rectangles for 2D games and for 2D elements in 3D scenes (M9): the `SpriteRenderer` and `SpriteAnimation` components, drawn by the engine's `SpritePass` in Meow2Editor's viewports and Meow2Renderer. Sprites are unlit and alpha-blended, sorted by layer, order and distance, and tested against the 3D scene's depth.

## Using it

In the editor: select an entity, **Add component → SpriteRenderer**, and pick a texture in the Inspector. It appears at once in both viewports. Agents do the same over MCP:

```text
entity_create        {"name": "Hero"}
component_add        {"id": "<hero>", "component": "SpriteRenderer"}
component_setField   {"id": "<hero>", "component": "SpriteRenderer", "field": "texture", "value": "<texture asset id>"}
component_setField   {"id": "<hero>", "component": "SpriteRenderer", "field": "filter", "value": "nearest"}
component_add        {"id": "<hero>", "component": "SpriteAnimation"}
component_setField   {"id": "<hero>", "component": "SpriteAnimation", "field": "columns", "value": 8}
```

The texture's own import settings apply (texture viewer): for pixel art, turn compression and mipmaps off and set the sprite's `filter` to `nearest`.

### SpriteRenderer

| Field | Meaning |
|---|---|
| `texture` | The texture asset. Nothing is drawn without one. |
| `color` | Linear tint, multiplied with the texture; `a` is the opacity. |
| `regionX`, `regionY`, `regionWidth`, `regionHeight` | The part of the texture to draw, in pixels from its top-left corner (an atlas). A width or height of 0 takes the rest of the texture. |
| `pixelsPerUnit` | Texture pixels per world unit (metre): a 128-pixel-wide region at 64 pixels per unit is 2 units wide. |
| `pivotX`, `pivotY` | Where the entity's origin is on the sprite: (0.5, 0.5) its centre, (0.5, 0) its feet. |
| `flipX`, `flipY` | Mirror it (a character turning round). |
| `sortingLayer`, `order` | Drawing order: by layer (background low, foreground high), then order within the layer. |
| `filter` | `linear` (smooth) or `nearest` (crisp pixel art). |
| `drawMode` | `simple` (the region stretched over the sprite) or `sliced` (9-slice, below). |
| `width`, `height` | Sliced: the sprite's size in world units. |
| `borderLeft`, `borderRight`, `borderTop`, `borderBottom` | Sliced: the border widths in region pixels. |
| `lit`, `normalMap` | In a 2D scene: drawn by its lights, with relief from a normal map ([2D lighting](Lights2D.md)). |
| `emission`, `emissionMap` | How brightly it glows whatever the light, and which parts ([2D lighting](Lights2D.md#glow-and-bloom)). |

The sprite lies in the entity's local XY plane, facing −Z, towards a camera looking along +Z (the engine's forward). The entity's transform moves, turns and scales it, and its parents carry it along.

### 9-slice

A `sliced` sprite is cut into a 3 × 3 grid by its four borders. The corners keep their size, the edges stretch along their length, and the middle stretches both ways to fill `width` × `height`. So one small panel texture makes buttons, windows and speech bubbles of any size without stretching its rounded corners. A border of 0 drops its row or column; borders wider than the sprite shrink evenly to fit.

### SpriteAnimation

Plays a sprite sheet on the entity's SpriteRenderer. The region (or the whole texture) is a grid of `columns` × `rows` equal frames, numbered left to right, top to bottom. It shows frames `firstFrame` to `firstFrame + frameCount − 1` at `framesPerSecond`, then starts again (`loop`) or stays on the last. With `playing` off, it shows `firstFrame`.

The frame is chosen when drawing, from the app's clock, so the SpriteRenderer is never changed and a saved scene never records an animation's moment. In the editor, animations play all the time (in and out of Play), so they can be previewed.

## How it works

1. **Gathering** (`SpriteGatherer::gather()`, each frame, into a `SpriteList`):
   - **Sprites:** every entity with a `SpriteRenderer`, a `WorldTransform` and a texture becomes one quad, or up to nine when sliced (`buildSpriteQuads()`). A quad is a world-space corner and two edges, its texture coordinates, tint, bindless texture index and sort keys. They're built again every frame: they move and animate, and building one is cheap.
   - **Tilemaps** are built in chunks of 32 × 32 cells (`SpriteChunk`, each with its box) and kept. The gatherer remembers what each map was built from (the component, its world matrix and its tileset's GPU texture) and builds it again only when one of them changes: a painted cell, a move, a reloaded texture or a backend switch. Otherwise the list shares the last build (`std::shared_ptr<const SpriteTilemap>`), so copying the list to the renderer copies no tiles. A changed map is a new object, never changed in place, so a renderer still holding the old one is safe.
   - **Textures** come through the app's `MaterialLibrary` (`requireTexture()`), so each is cooked and uploaded once with its own import settings, and uploaded again when its file or settings change. `GpuScene::textureHeapIndex()` gives the bindless index on the current device.
   - **Parallax layers:** what sits under a `Parallax2D` (on the entity itself or any parent, the nearest winning) goes into that entity's `SpriteLayer`, with the box around it, instead of the plain lists. A scene without one pays a single check; with one, each sprite walks up its parents once. See [2D scenes → Depth and parallax](Scenes2D.md#depth-and-parallax).
   - `gatherSprites()` is the simple form: every quad of a scene in one list, built every time (tests, and anything that needs them all).
2. **Culling** (`cullSprites()`, per camera): only what the camera's frustum holds goes on. A tilemap chunk completely outside is skipped as a whole, one completely inside is taken whole, and one across an edge is tested tile by tile; separate sprites are tested one by one. Given the camera's position, each parallax layer is moved by `parallaxOffset()`, and each copy of a repeating one (around the copy nearest the camera, up to 64 each way along one axis or 32 along both) is tested as a whole by its box first; the copies in view are culled with the frustum's planes moved the other way (`d + n · s`), so no quad is moved before it's known to be visible. Without a position (the editor viewport), layers are drawn as placed. The editor culls with the same frustum as the meshes, so the debug tools' frozen culling freezes sprites too.
3. **Sorting** (`sortSprites()`, per camera, after culling): by sorting layer, then order, then farthest first along the camera's forward direction, then entity. Transparent things must be drawn back to front to blend correctly, and each viewport has its own camera.
4. **Drawing** (`SpritePass`): the quads go into an upload buffer of this frame slot, one per pass added in the frame (so each of the editor's viewports draws with its own camera; `beginFrame()` makes them free again each frame), which grows to the next power of two and is reused after that. One draw call of six vertices per sprite builds each rectangle in the vertex shader from that buffer. The pixel shader samples each sprite's texture through the bindless heap (`NonUniformResourceIndex`), multiplies by the tint and blends it over the scene.
   - **Depth:** tested (`GREATER_EQUAL`, reversed Z) against the scene's depth, but not written, so 3D in front hides a sprite while sprites among themselves are ordered by the sort.
   - **Colour:** sprites are drawn into the HDR scene as they are, or in 2D scenes lit by 2D lights, so the exposure, which multiplies light in the shaders that compute it, doesn't touch them (`brightness` is 1). The tone curve (Khronos PBR Neutral) leaves colours below about 0.76 unchanged, so a sprite shows at its texture's colour.
   - **Samplers:** its own, linear and nearest, clamped at the texture's edges. After a backend switch they're made again on the new device.
5. **In the apps**: the editor's `GameWorld::update()` gathers, and `GameRenderer` culls, sorts and draws them in each viewport after the scene, once per viewport for drawing, picking and the selection outline together. In the editor viewport they're drawn after the ground grid, so the grid doesn't show through them. The scene's bounds and F framing take a tilemap's box and the selection takes its entity, never walking its tiles. Meow2Renderer draws a scene file's sprites the same way (`SceneView::gatherSprites()` gathers and culls).

### Cost

Measured on a level of 87 000 tiles (a 1024 × 128 tilemap) and 20 000 separate sprites, 10 % of them animated, in RelWithDebInfo on the owner's PC, seen through a 32 × 18 unit window (554 quads on screen):

| Each frame, each view | Before #272 | After |
|---|---|---|
| Gathering | 1.6 ms (every quad built) | 0.7 ms (the sprites; the map reused) |
| Culling | — | 0.34 ms |
| Sorting | 5.7 ms (107 000 quads) | 0.013 ms (554) |
| Upload | 8.6 MB | 44 KB |

So the cost follows what's on screen plus the number of separate sprites, not the size of the level.

## Why it's done this way

- **Quads built on the CPU, drawn in one call.** A 2D game has thousands of sprites that change often (animation, movement). Building 112 bytes per sprite on the CPU and drawing them all in one call is simple and fast: 100 000 sprites are 11 MB of upload a frame, far below what a GPU takes. It handles 9-slice and atlases with the same data.
- **Not through the GPU scene's instance buffer**, as the M9 plan first said. That buffer is built for meshes with stable slots, culling, shadows and meshlets; sprites have none of these and change differently (an animation frame is a UV change, not a transform). Putting them through it would make every sprite a mesh instance and tie their order to the mesh passes.
- **Culling on the CPU, before sorting.** Sorting is what grew with a level: every quad, every view, every frame. Culling first makes it, and the upload, as big as the screen. Testing a quad's box against six planes is far cheaper than sorting it, and on the CPU the sorted list stays the one list drawing and picking share.
- **Chunks of 32 × 32 for tilemaps.** One test skips up to 1024 tiles; smaller chunks mean more boxes to test, bigger ones more tiles tested one by one along the screen's edges. Chunks are found as tiles come rather than from a grid of the map's size, so a mistyped size of a million columns costs nothing.
- **Built again on change, checked by comparing.** The gatherer compares the map with the copy it built from (a memory comparison of the cells, microseconds even for 100 000 cells) instead of relying on every editor command, script or physics system to report changes. Nothing can forget to say a map changed.
- **No persistent GPU buffers, animation on the GPU or spatial grid** (yet), although the M9 plan listed them. Measured after culling, the upload is tens of kilobytes and the separate sprites' gathering and culling under a millisecond for 20 000 sprites, so each would add complexity (draw order across several buffers, animation state in shaders, a grid kept up to date as sprites move) for little. They stay on the list for a game that needs them.
- **Sorted, not depth-written.** Alpha-blended sprites have soft and see-through edges; with depth writes, a sprite drawn first would cut holes in sprites behind it. Sorting back to front by layer, order and distance is what Unity, Godot and every 2D engine do; the scene's depth still hides sprites behind 3D objects.
- **The frame chosen at draw time.** Writing the animation frame into the component each frame would mark the scene changed, add an undo step per frame, and save the frame into files.
- **Textures through the material library**, so a texture used by a material and a sprite is uploaded once, and import settings and hot reload work the same for both.
- **Unlit unless asked.** 2D sprites are usually painted with their lighting. Lit ones are drawn in the same call, with a flag per sprite, so they keep their place in the order ([2D lighting](Lights2D.md#how-it-works)).

## Not yet

- **Tilemaps** are on their own page: [Tilemaps](Tilemaps.md). This pass draws them, one quad per tile.
- **Atlas bleeding**: a linear-filtered sprite from a mipmapped atlas picks up a little of its neighbours when drawn small (smaller mip levels blend across region edges). Leave a few pixels of padding between regions, or turn mipmaps off for the atlas (the `Animation2D` test scene shows it).
- **2D scenes** are on their own page: [2D scenes](Scenes2D.md).
- **Picking:** clicking a sprite selects it (#260, [Editor → Selecting in the viewport](Editor.md#selecting-in-the-viewport)); the selection is outlined around its whole rectangle (#266), and F frames it (#268).

## Tests

| Test | What it checks |
|---|---|
| `Renderer.Sprites.RegionsAndAnimationFrames` | Regions default to the whole texture and are clipped to it; animation frames by time, across rows, looping, stopping on the last, stopped, and after a very long run. |
| `Renderer.Sprites.SimpleQuads` | Size from pixels per unit, pivot, texture coordinates, flip, the entity's transform; nothing for a sprite with no size. |
| `Renderer.Sprites.NineSlice` | Nine cells with the corners at their size and the middle stretched; dropped rows; borders shrunk to fit. |
| `Renderer.Sprites.GatheredFromAScene` | Only sprites with a texture the lookup finds and a world transform; the animation's frame from the clock. |
| `Renderer.Sprites.SortOrder` | Layer, then order, then back to front, then entity. |
| `Renderer.Sprites.QuadBoundsAndCulling` | A turned quad's box holds its corners; quads inside or across a frustum's edges are kept in order, those outside dropped. |
| `Renderer.Sprites.TilemapsInChunks` | A 70 × 40 map in five chunks (an empty one left out) holding exactly its quads; culling the list gives the same quads as culling each one, and skips most of the map. |
| `Renderer.Sprites.TilemapsBuiltOnlyWhenChanged` | A map is shared, not built again, while nothing changes; a cell, a move or another texture builds it again; maps without a texture, empty or removed are left out. |
| `Renderer.Sprites.ParallaxOffset` | The offset for factors 0, 0.5, 1 and 2, and none at the camera the layer was laid out for. |
| `Renderer.Sprites.ParallaxLayersFromAncestors` | Sprites and tilemaps under a `Parallax2D` (a grandchild too) go into its layer, the nearest one winning; the plain list keeps the rest; an empty layer is dropped; the layer's box. |
| `Renderer.Sprites.ParallaxCulledAtOffset` | A layer that follows the camera stays in view, moved with it; without a camera it's where it was placed; factors 1 and 0.5. |
| `Renderer.Sprites.ParallaxRepeatCoversView` | A repeating layer far from the origin fills the view with exactly the copies in it, across and across-and-up. |
| `Renderer.Sprites.ParallaxComponentRoundTrip` | `Parallax2D` through a scene file. |
| `Editor.SpriteBoundsTest.CoverTheQuadsOfAnEntityAndUnderIt` | Also from a `SpriteList`, a map counted by its box. |
| `Editor.SelectionOutlineTest.SelectedSpritesFollowTheSelection` | Also from a `SpriteList`, a map selected once by its entity. |
| `Renderer.Sprites.ComponentsRoundTrip` | Both components through a scene file, enums by name. |
| `RhiGpu.SpritePassTest.SamplesItsTexture` (and `RhiGpuD3D12`) | Nearest sampling shows texels sharply, linear blends them, edges clamp; tint and brightness. |
| `RhiGpu.SpritePassTest.BlendsInOrder` (and `RhiGpuD3D12`) | Sprites blend over what's there by opacity, in the order given. |
| `RhiGpu.SpritePassTest.TestsTheScenesDepth` (and `RhiGpuD3D12`) | A sprite behind the scene's depth is hidden; sprites don't write depth, so order decides between them. |
| `Editor.SceneEditorTest.SpriteComponentsThroughCommands` | Listed with their fields and enum values, added, edited and undone through the commands the Inspector and MCP use. |
