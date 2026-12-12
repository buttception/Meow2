# Game UI

The built-in UI that games draw over the scene: health bars, scores, menus. It's made of entities with UI components, like the rest of a scene, so it's saved in the `.m2scene`, edited in the Inspector, driven by scripts and built by agents over MCP. This is M12's first part (#286): canvases, layout, images and text. Buttons, toggles, sliders, input focus (PR 2) and text fields, scroll views and drop-downs (PR 3) come next.

## Quick start

In the editor: **Edit → Create UI → Text**. With no canvas in the scene, one is made first, and the text goes under it. Select the text and change it in the Inspector's **UiText** (text, size, colour, alignment, outline, shadow) and **UiRect** (where it sits). The game viewport shows the UI once the scene has a main camera.

From a script:

```lua
function Score:onUpdate()
    self.points = (self.points or 0) + 1
    self.entity:setText("Score: " .. self.points)
end
```

In C#: `Entity.SetText("Score: " + points)`, `Entity.Text()`.

## Components

| Component | What it is |
|---|---|
| `UiCanvas` | The root of a UI: the screen. **Scale with screen** (default): laid out for a reference resolution (1920 × 1080) and scaled to fit, following the width, the height or a blend (`match`, 0..1). **Constant pixel size**: one unit is `scale` pixels. Canvases draw in `sortOrder`, higher on top. |
| `UiRect` | An element's rectangle inside its parent: anchors, pivot, offset, size, sibling `order`, `visible`. |
| `UiImage` | A texture (or, with none, a solid colour), tinted; a region of the texture; *Simple* (stretched, optionally keeping its proportions) or *Sliced* (9-slice: borders keep their size). |
| `UiText` | Text in a font (none: the engine's default font, Barlow Semi Condensed): size in canvas units, colour, alignment across and up/down, wrapping, line spacing, overflow (clip or not), outline, drop shadow. `\n` breaks a line. |
| `UiLayoutGroup` | Places its children in a row, a column or a grid: padding, spacing, child alignment, whether children fill the cross direction; grids have a cell size and a column count (0: as many as fit). |
| `UiLayoutElement` | How a child of a group is sized: preferred width and height, and a share of the spare space (flexible width and height); or `ignoreLayout`, to be placed by its own `UiRect`. |

An element is an entity with a `UiRect` under a canvas (directly or through other elements). Hierarchy order is drawing order: a parent draws under its children, a later sibling over an earlier one.

### Anchors and pivot (`UiRect`)

Units are canvas units, x right and y **up**, as in the rest of the engine; screen pixels (what `ui.layout` reports) are y down.

- **Anchors** (`anchorMin`, `anchorMax`, 0..1 of the parent) pin the rectangle to the parent. When min and max are the same, the anchors are a point and `width`/`height` are the size. When they differ, the rectangle stretches with the parent, and `width`/`height` are added to the stretch (negative: inset).
- **Pivot** (0..1 of the rectangle itself) is the point that sits on the anchors (plus the `x`, `y` offset). Pivot (0, 1) with anchors (0, 1) pins a rectangle by its top-left corner to the parent's top-left corner.

A canvas made by `ui.create` is stretched to its parent (the screen): anchors 0..1, size 0.

### Canvas scaling

`canvasScale()` turns the screen size into pixels per unit. With *Scale with screen*, the width's and the height's ratios are blended in log space (as Unity's CanvasScaler does), so halfway between a screen twice as wide and one half as tall is 1×: a 1920 × 1080 canvas on 960 × 540 is 0.5 for any `match`.

## How it works

```
Scene ──layoutUi(screen size)──► UiElement list ──buildUiQuads(textures, fonts)──► UiQuad list ──UiPass──► swapchain
          (boxes in pixels,                          (solid, image, text quads,         (one instanced draw,
           clips, depth)                              each with its clip)                after the tone map)
```

1. **Layout** (`GameUi::layoutUi`, CPU): every visible canvas, by sort order, is walked depth first. Each element's `UiRect` is placed in its parent (`placeRect`), then its parent's `UiLayoutGroup`, if any, rearranges the children that don't ignore it (`arrangeGroup`). Hidden elements and everything under them are skipped. The result is a list of `UiElement`s in drawing order: entity, canvas, box in screen pixels, clip box, scale, depth.
2. **Quads** (`GameUi::buildUiQuads`, CPU): images become one quad (nine for 9-slice), text becomes one quad per glyph, its shadow's first. Each quad keeps the element's entity (for picking) and its clip rectangle. Textures and fonts are looked up through callbacks the app provides, so `GameUi` knows nothing about the GPU.
3. **Drawing** (`Renderer::UiPass`, GPU): the quads go into a per-frame upload buffer (96 bytes each) and are drawn in one instanced draw, six vertices per quad, alpha-blended, no depth, straight onto the swapchain **after the tone map**, so UI colours are exactly what was asked for and the scene's exposure doesn't touch them. The pixel shader discards pixels outside a quad's clip rectangle: clipping costs no extra draws or scissor changes. Pipelines are made per target format, buffers per frame slot, and both are rebuilt after a Vulkan ↔ D3D12 switch.

`GameUi::elementAt(elements, x, y)` returns the topmost element under a point; input (PR 2) is built on it.

Meow2Renderer draws the UI of an opened `.m2scene`; the editor draws it in the game viewport (and, when not playing, frames the selected elements in orange).

## Text and fonts

Text is drawn from a **signed distance field** (SDF) atlas: each texel stores how far it is from the glyph's outline (128 on the edge, more inside, less outside), not whether it's covered. Sampled with bilinear filtering, the distance stays correct between texels, so one atlas drawn at 48 pixels gives sharp letters at any size, smoothly scaled and rotated, and outlines and shadows come almost free: an outline is the same edge moved outwards. (Valve's paper, linked below, is the classic description.)

- **Fonts are assets.** A `.ttf` or `.otf` file in the project gets a `.meta` with an `AssetId` and a `[font]` table of import settings:
  - `sdfSize`: the pixel height glyphs are drawn at in the atlas, 16..128 (48);
  - `spread`: pixels of distance stored either side of the outline, 2..32 (8); it also caps how wide an outline can be;
  - `characters`: characters cooked besides printable ASCII and Latin-1, as UTF-8 (`"€—“”…"`).
- **Cooking** (`Assets::cookFont`, through stb_truetype): the glyphs are rasterised as distance fields and packed into one atlas (at most 4096 pixels wide), with their metrics and the font's kerning pairs. A character the font lacks isn't cooked, and text shows `?` for it. Fonts are cooked when first used; `encodeM2Font`/`decodeM2Font` write and read the cooked `.m2font` file the exporter (M13) will package.
- **On the GPU** each app's `FontLibrary` uploads atlases as textures in its GPU scene, cooks the engine's default font (Barlow, from `fonts/` next to the exe) on first use, and reloads a font when its settings change.
- **Layout** (`GameUi::layoutText`): characters are measured with their advances and kerning; lines break at `\n` and, when wrapping, at the last space that fits (or inside a word longer than the box). Lines are aligned across the box and the block up and down it. Trailing spaces don't count.
- **Drawing**: coverage = `saturate(distance × pixels per unit + 0.5)`, a one-pixel ramp around the edge at any size (`textDistanceScale`). With an outline, the same ramp moved out by the outline's width picks between the outline colour and the fill.

## Editor and MCP

- **Edit → Create UI → Canvas / Image / Text / Rect** runs `ui.create`; one undo step removes what it made (a canvas made along with it too).
- Fonts show in the Assets dock with their own icon, and the Inspector's font field lists the project's fonts.
- MCP commands:

| Command | What it does |
|---|---|
| `ui.create {kind, name?, parent?, text?}` | Makes a `canvas`, `image`, `text` or `rect` (an empty rectangle, for layout groups) under `parent` or the scene's first canvas, making a canvas when there's none. Returns `{id, canvas}`. |
| `ui.layout {width?, height?}` | The UI laid out for a screen (1920 × 1080 by default): each visible element's id, name, canvas, `x`, `y`, `width`, `height` in pixels (y down), the canvas's scale and its depth, in drawing order. |
| `font.info {font}` | A font by ID or project path: family, `sdfSize`, `spread`, atlas size, glyph and kerning-pair counts, line height. |

Fields are changed with `component.setField` (`UiRect`, `UiImage`, `UiText`, …), as for any component.

## Scripts

| Function | What it does |
|---|---|
| `entity:text()` / `Entity.Text()` | Its `UiText`'s text. |
| `entity:setText(text)` / `Entity.SetText(text)` | Changes it; a newline breaks the line. |

On an entity without a `UiText` both are errors that stop that script instance. Every other field (colour, size, visibility) goes through `entity:set("UiText", "color", {…})` and friends.

## Limits (for now)

- No input yet: buttons, toggles, sliders and focus come in PR 2, text fields, scroll views and drop-downs in PR 3.
- The game viewport draws nothing without a main camera, so the UI needs one too.
- Elements can't be picked or moved with gizmos in the viewport yet: select them in the Hierarchy.
- Text is left to right, one font per text, no rich text.

## Tests

| Test | What it checks |
|---|---|
| `Assets.FontCook.SdfAtlas`, `Assets.FontCook.Kerning`, `Assets.FontFile.RoundTrip` | Cooking Barlow: glyphs, distances inside and outside, kerning, `?` fallback, the `.m2font` file and its errors |
| `GameUi.UiLayout.AnchorsAndPivot`, `CanvasScaling`, `LayoutGroups` | Placement, scaling and the three group kinds |
| `GameUi.UiText.LayoutLines` | Wrapping, alignment, line breaks, kerning, missing characters, clipping and shadows |
| `GameUi.UiDraw.OrderAndSlices` | Drawing order across canvases, 9-slice quads and UVs, `elementAt` |
| `GameUi.UiComponents.RoundTrip` | Every UI component through a `.m2scene` |
| `RhiGpu.UiPassTest.DrawsTextAndImage` (gpu) | Solid, blended, textured, text (inside, outside, outline) and clipped quads on the GPU |
| `Scripting.LuaUi.SetText`, `Scripting.CSharpUi.SetText` | `setText` / `text` from both languages |
| `Editor.UiCommands.CreateAndLayout`, `Editor.FontCommands.Info` | The commands, their errors and undo |

## Further reading

- Chris Green, *Improved Alpha-Tested Magnification for Vector Textures and Special Effects* (Valve, SIGGRAPH 2007): distance-field text.
- [stb_truetype](https://github.com/nothings/stb/blob/master/stb_truetype.h): the rasteriser, including `stbtt_GetGlyphSDF`.
- Unity's [RectTransform](https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/class-RectTransform.html) and [Canvas Scaler](https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/script-CanvasScaler.html), which these components follow.
