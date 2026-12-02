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

The sprite lies in the entity's local XY plane, facing −Z, towards a camera looking along +Z (the engine's forward). The entity's transform moves, turns and scales it, and its parents carry it along.

### 9-slice

A `sliced` sprite is cut into a 3 × 3 grid by its four borders. The corners keep their size, the edges stretch along their length, and the middle stretches both ways to fill `width` × `height`. So one small panel texture makes buttons, windows and speech bubbles of any size without stretching its rounded corners. A border of 0 drops its row or column; borders wider than the sprite shrink evenly to fit.

### SpriteAnimation

Plays a sprite sheet on the entity's SpriteRenderer. The region (or the whole texture) is a grid of `columns` × `rows` equal frames, numbered left to right, top to bottom. It shows frames `firstFrame` to `firstFrame + frameCount − 1` at `framesPerSecond`, then starts again (`loop`) or stays on the last. With `playing` off, it shows `firstFrame`.

The frame is chosen when drawing, from the app's clock, so the SpriteRenderer is never changed and a saved scene never records an animation's moment. In the editor, animations play all the time (in and out of Play), so they can be previewed.

## How it works

1. **Gathering** (`gatherSprites()`, each frame): every entity with a `SpriteRenderer`, a `WorldTransform` and a texture becomes one quad, or up to nine when sliced (`buildSpriteQuads()`). A quad is a world-space corner and two edges, its texture coordinates, tint, bindless texture index and sort keys. Textures come through the app's `MaterialLibrary` (`requireTexture()`), so each is cooked and uploaded once with its own import settings, and uploaded again when its file or settings change. `GpuScene::textureHeapIndex()` gives the bindless index on the current device.
2. **Sorting** (`sortSprites()`, per camera): by sorting layer, then order, then farthest first along the camera's forward direction, then entity. Transparent things must be drawn back to front to blend correctly, and each viewport has its own camera.
3. **Drawing** (`SpritePass`): the quads go into an upload buffer of this frame slot, one per pass added in the frame (so each of the editor's viewports draws with its own camera; `beginFrame()` makes them free again each frame), which grows to the next power of two and is reused after that. One draw call of six vertices per sprite builds each rectangle in the vertex shader from that buffer. The pixel shader samples each sprite's texture through the bindless heap (`NonUniformResourceIndex`), multiplies by the tint and blends it over the scene.
   - **Depth:** tested (`GREATER_EQUAL`, reversed Z) against the scene's depth, but not written, so 3D in front hides a sprite while sprites among themselves are ordered by the sort.
   - **Colour:** sprites are drawn into the HDR scene before the tone map multiplies by the exposure, so the pass divides by it again (`brightness = 1 / exposure`). The tone curve (Khronos PBR Neutral) leaves colours below about 0.76 unchanged, so a sprite shows at its texture's colour.
   - **Samplers:** its own, linear and nearest, clamped at the texture's edges. After a backend switch they're made again on the new device.
4. **In the apps**: the editor's `EditorWorld::update()` gathers, and `EditorRenderer` draws them in each viewport after the scene. In the editor viewport they're drawn after the ground grid, so the grid doesn't show through them. Meow2Renderer draws a scene file's sprites the same way (`SceneView::gatherSprites()`).

## Why it's done this way

- **Quads built on the CPU, drawn in one call.** A 2D game has thousands of sprites that change often (animation, movement). Building 80 bytes per sprite on the CPU and drawing them all in one call is simple and fast: 100 000 sprites are 8 MB of upload a frame, far below what a GPU takes. It handles 9-slice and atlases with the same data.
- **Not through the GPU scene's instance buffer**, as the M9 plan first said. That buffer is built for meshes with stable slots, culling, shadows and meshlets; sprites have none of these and change differently (an animation frame is a UV change, not a transform). Putting them through it would make every sprite a mesh instance and tie their order to the mesh passes. A persistent sprite buffer that uploads only what changed can come later if profiling asks for it.
- **Sorted, not depth-written.** Alpha-blended sprites have soft and see-through edges; with depth writes, a sprite drawn first would cut holes in sprites behind it. Sorting back to front by layer, order and distance is what Unity, Godot and every 2D engine do; the scene's depth still hides sprites behind 3D objects.
- **The frame chosen at draw time.** Writing the animation frame into the component each frame would mark the scene changed, add an undo step per frame, and save the frame into files.
- **Textures through the material library**, so a texture used by a material and a sprite is uploaded once, and import settings and hot reload work the same for both.
- **Unlit.** 2D sprites are usually painted with their lighting. Lit sprites (normal maps, 2D lights) can be added as another pipeline later.

## Not yet

- **Tilemaps** are on their own page: [Tilemaps](Tilemaps.md). This pass draws them, one quad per tile.
- **Atlas bleeding**: a linear-filtered sprite from a mipmapped atlas picks up a little of its neighbours when drawn small (smaller mip levels blend across region edges). Leave a few pixels of padding between regions, or turn mipmaps off for the atlas (the `Animation2D` test scene shows it).
- **2D scenes** are on their own page: [2D scenes](Scenes2D.md).
- **Picking:** clicking a sprite selects it (#260, [Editor → Selecting in the viewport](Editor.md#selecting-in-the-viewport)); the selection is outlined around its whole rectangle (#266). Its bounds for framing the camera on it (F) are still to come.

## Tests

| Test | What it checks |
|---|---|
| `Renderer.Sprites.RegionsAndAnimationFrames` | Regions default to the whole texture and are clipped to it; animation frames by time, across rows, looping, stopping on the last, stopped, and after a very long run. |
| `Renderer.Sprites.SimpleQuads` | Size from pixels per unit, pivot, texture coordinates, flip, the entity's transform; nothing for a sprite with no size. |
| `Renderer.Sprites.NineSlice` | Nine cells with the corners at their size and the middle stretched; dropped rows; borders shrunk to fit. |
| `Renderer.Sprites.GatheredFromAScene` | Only sprites with a texture the lookup finds and a world transform; the animation's frame from the clock. |
| `Renderer.Sprites.SortOrder` | Layer, then order, then back to front, then entity. |
| `Renderer.Sprites.ComponentsRoundTrip` | Both components through a scene file, enums by name. |
| `RhiGpu.SpritePassTest.SamplesItsTexture` (and `RhiGpuD3D12`) | Nearest sampling shows texels sharply, linear blends them, edges clamp; tint and brightness. |
| `RhiGpu.SpritePassTest.BlendsInOrder` (and `RhiGpuD3D12`) | Sprites blend over what's there by opacity, in the order given. |
| `RhiGpu.SpritePassTest.TestsTheScenesDepth` (and `RhiGpuD3D12`) | A sprite behind the scene's depth is hidden; sprites don't write depth, so order decides between them. |
| `Editor.SceneEditorTest.SpriteComponentsThroughCommands` | Listed with their fields and enum values, added, edited and undone through the commands the Inspector and MCP use. |
