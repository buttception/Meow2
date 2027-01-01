# Game UI

The built-in UI that games draw over the scene: health bars, scores, menus. It's made of entities with UI components, like the rest of a scene, so it's saved in the `.m2scene`, edited in the Inspector, driven by scripts and built by agents over MCP. M12's first part (#286) made canvases, layout, images and text; the second (#288) adds the widgets (buttons, toggles, sliders, progress bars), input and focus, and Unity-style editing of the canvas in the editor viewport. Text fields, scroll views and drop-downs (PR 3) come next.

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

A button that counts its clicks: **Edit → Create UI → Button**, add a `Script` to it, and in the script:

```lua
function Counter:onClick()
    self.clicks = (self.clicks or 0) + 1
    self.entity:setName("clicked " .. self.clicks)
end
```

Press **Play**, click the button in the game view (or tab to it with the arrows and press Enter).

## Components

| Component | What it is |
|---|---|
| `UiCanvas` | The root of a UI: the screen. **Scale with screen** (default): laid out for a reference resolution (1920 × 1080) and scaled to fit, following the width, the height or a blend (`match`, 0..1). **Constant pixel size**: one unit is `scale` pixels. Canvases draw in `sortOrder`, higher on top. |
| `UiRect` | An element's rectangle inside its parent: anchors, pivot, offset, size, sibling `order`, `visible`. |
| `UiImage` | A texture (or, with none, a solid colour), tinted; a region of the texture; *Simple* (stretched, optionally keeping its proportions) or *Sliced* (9-slice: borders keep their size). |
| `UiText` | Text in a font (none: the engine's default font, Barlow Semi Condensed): size in canvas units, colour, alignment across and up/down, wrapping, line spacing, overflow (clip or not), outline, drop shadow. `\n` breaks a line. |
| `UiLayoutGroup` | Places its children in a row, a column or a grid: padding, spacing, child alignment, whether children fill the cross direction; grids have a cell size and a column count (0: as many as fit). |
| `UiLayoutElement` | How a child of a group is sized: preferred width and height, and a share of the spare space (flexible width and height); or `ignoreLayout`, to be placed by its own `UiRect`. |
| `UiButton` | Clicked by a press and release on it (or Enter / the gamepad's A while it has the focus): its scripts' `onClick()`. `interactable` off, it ignores the pointer and focus. |
| `UiToggle` | On or off (`isOn`); a click flips it and calls `onValueChanged(1 or 0)`. Its `checkmark` element is shown while it's on. |
| `UiSlider` | A value in `minValue..maxValue` (optionally `wholeNumbers`) set by dragging along it or by left/right (up/down) while focused; `onValueChanged(value)`. Its `fill` is stretched from the minimum end to the value and its `handle` anchored at the value, along `direction`. |
| `UiProgressBar` | Shows a value 0..1 with its `fill` (health, loading); not interactive. |
| `UiArc` | A ring, part of one or a pie in its rectangle: `startAngle` (degrees clockwise from the top), `sweep` (negative: anticlockwise), `thickness` (0: a pie) and `fill`, the share of it that's drawn. As the `fill` of a progress bar or slider it follows the value: a round gauge. |
| `UiBrackets` | The four corners of its rectangle: how long and how thick. |
| `UiFollow` | Keeps an element of a screen's canvas on an entity: see [Markers that follow entities](#markers-that-follow-entities). |
| `UiWorldCanvas` | Beside a `UiCanvas`: the canvas stands in the world as a panel. See [UI in the world](#ui-in-the-world). |
| `UiEffects` | Beside a `UiCanvas`, on the screen or in the world: colour fringes, a bulge, waves, glitches. See [Effects](#effects-chromatic-aberration-and-distortion). |
| `UiColorTint` | Multiplies an image's colour (its `target`'s, or the widget's own) by the widget's state: normal, highlighted (pointer over it), pressed, selected (focused), disabled. A click (pointer, Enter, gamepad, `ui.press`) shows `pressed` for `fadeDuration` seconds (0.1), so even a quick click is seen. Give the image a white colour and let the tint's colours be the look, as Unity does: a tint on a dark image barely changes it. |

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
3. **Drawing** (`Renderer::UiPass`, GPU): the quads go into a per-frame upload buffer (112 bytes each: box, UVs, colours, clip, outline, and the rich-text style: bold dilation and italic shear) and are drawn in one instanced draw, six vertices per quad, alpha-blended, no depth, straight onto the swapchain **after the tone map**, so UI colours are exactly what was asked for and the scene's exposure doesn't touch them. The pixel shader discards pixels outside a quad's clip rectangle: clipping costs no extra draws or scissor changes. Pipelines are made per target format, buffers per frame slot, and both are rebuilt after a Vulkan ↔ D3D12 switch.

`GameUi::elementAt(elements, x, y)` returns the topmost element under a point; input is built on it (below).

### Widgets and input

Widgets are components on elements, and their parts (a slider's fill and handle, a toggle's checkmark) are ordinary elements they point to, as in Unity's uGUI:

1. **`applyUiWidgets(scene)`**, before layout: each slider's and progress bar's fill gets anchors from its minimum end to the value (across, its anchors stay), each handle both anchors at the value, each checkmark `visible` while its toggle is on. Only fields that differ are written. So a value set by a script, the Inspector or a drag shows in the same frame, in the editor as in the game.
2. **`UiInteraction::update(scene, elements, pointer, navigation, events, deltaSeconds)`**, once a frame on the last layout. Presses and releases come as `UiPointerInput::edges` (from `InputSystem::mouseButtonEdges()`), handled one by one where each happened, so spam clicking in a slow frame loses none: the widget under the pointer is hovered (an element counts as the nearest interactable widget at or above it, so a button's label is the button); a press focuses it (a press on nothing drops the focus); a button clicks and a toggle flips when released over the widget it was pressed on (dragging off cancels); a slider follows the pointer from the press to the release, even off it. Arrow keys and the D-pad move the focus to the nearest widget that way, by the centres of their rectangles, with sideways distance counting double so a widget straight ahead wins; on a focused slider, moves along it step it (a tenth of its range, or 1). Enter and the gamepad's South button submit. It returns `UiEvent`s (click or value changed), which `ScriptScene::dispatchUiEvents` turns into `onClick()` and `onValueChanged(value)`.
3. **Tints**: `buildUiQuads` takes the interaction's states, so a `UiColorTint` colours its target by state as the quads are built. A press and release usually land in the same frame, so the pressed state alone would never be drawn; `activate` starts a *flash* (`UiStates::flashed`, run down by `update`'s frame time) that draws the widget pressed for its tint's `fadeDuration`.

Widget values set from code (`setUiValue`) don't call `onValueChanged`: a script reacting to its own change would loop (Unity's `SetValueWithoutNotify`).

### Input fields, scroll views and drop-downs

- **`UiInputField`** points at a text element and a placeholder (shown while the field is empty). A click or Enter starts editing: typed text (`InputSystem::typedText()`) goes in at the caret, which blinks (0.53 s) and is placed by clicking; dragging, Shift + arrows and Ctrl + A select (drawn behind the text); Ctrl + arrows move by word, Home and End to the line's ends, up and down by line in a multi-line field; Backspace, Delete, Ctrl + C, X and V work on the selection. Enter submits (in a multi-line field it adds a line, and Ctrl + Enter submits), Escape puts the text back as it was. Every change is a `TextChanged` event, a submit a `Submit` event; scripts hear `onTextChanged(text)` and `onSubmit(text)`. A copy is a `Copy` event the app puts on its clipboard, since the engine has none.
  - `contentType`: `standard`, `integer`, `decimal`, `alphanumeric`, `pin` (digits, shown as `*`) or `password` (anything, shown as `*`); `characterLimit` counts characters, not bytes.
  - `characterPattern`: a [regex](Regex.md) each typed character must match (`[A-Fa-f0-9]` for hex); `validPattern`: one the whole text is checked against, setting `valid` (for an email address, say), which scripts and tints can read.
  - The text element's `richText` is turned off, so what a player types is shown as typed.
- **`UiScrollRect`** scrolls its `content` inside its `viewport` (its own element when none); a `UiMask` on the viewport clips the content to its box (clips nest: a mask inside a mask clips to both). The wheel scrolls the rect under the pointer (a slider under it wins), a drag past 8 pixels scrolls by hand and cancels the click it started, and the arrow keys bring a focused widget inside into view. `horizontalBar` and `verticalBar` are sliders: dragging one scrolls, and scrolling moves it.
- **`UiDropdown`** shows its chosen option in its `caption` and, when clicked, fills its hidden `list` with copies of `itemTemplate`, one per option (runtime-only entities, never saved), and shows it. Arrow keys move along the items, Enter or a click picks one (`ValueChanged` with its index, so scripts hear `onValueChanged(index)`), Escape or a click outside closes it. Options may use rich text. The open list is drawn after everything else in its canvas and isn't clipped by masks above the drop-down (uGUI gives it a canvas of its own for the same reason), so labels and scroll views after the drop-down never cover it or take its clicks.
- **`UiNavigation`** sets explicit `up`, `down`, `left` and `right` neighbours; a direction it leaves empty falls back to the nearest widget that way. Sliders also take the mouse wheel.

## UI in the world

**Edit → Create UI → Canvas in the world** makes a canvas that stands in the scene like any other object: a cockpit's panel, a sign, a health bar over a character. Move, turn and scale it with the gizmo, parent it to a ship, and put any element on it: with an element of it selected, or as `parent` in `ui.create`.

| Field of `UiWorldCanvas` | What it does |
|---|---|
| `width`, `height` | Its size in metres. |
| `unitsPerMeter` | Canvas units in a metre (1000: a 1.6 × 0.9 m panel is a page of 1600 × 900). The `UiCanvas`'s own scaling isn't used. |
| `curve` | Degrees it's bent around its upright axis: positive brings its sides towards the reader, like a curved screen; negative away, like a sign around a pillar. Its width along the bend stays the same. |
| `facing` | `fixed`: as its entity is turned. `camera`: always flat to the camera. `cameraUpright`: turned to it, but standing upright. |
| `onTop` | Drawn over the scene, also behind walls. |
| `brightness` | Multiplies its colours. Above 1 it glows, when the scene has bloom. |

- **Reading side:** a panel is read from its −Z side, so one without rotation is read by a camera looking along +Z. From behind it's seen mirrored.
- **The mouse** works on panels in games and in Play, through the game's camera: buttons, sliders, scroll views and the rest. A widget on the screen comes first; images and text there let the pointer through. Of several panels, the nearest one takes it. While the button is held, the panel it was pressed on keeps the pointer. With the mouse locked, panels aren't pointed at. Meshes in front of a panel don't block the pointer.
- **Keys and gamepad** move the focus within one panel, or within the screen's UI.
- **In the editor**, a click on a panel selects it, and a second click the element there. **F** on the panel frames it in the scene; on one of its elements it opens the UI view with the panel's own page, where the Rect tool and the anchor presets work as on the screen.

How it's drawn: each panel is laid out on its page and turned into the same quads as the screen's UI (`GameWorld::buildWorldUi`), and `Renderer::WorldUiPass` places them in the world. That happens in the HDR picture after the upscaler and the camera's blurs, so text stays sharp, and before bloom and grading. The scene's depth is compared in the shader, because it can be smaller than the picture. Bends are facets of at most 4°, every quad cut at the same lines, so nothing gapes. Panels write no depth: glass and particles in front of one are drawn behind it. They light nothing, cast no shadows and aren't in reflections.

## Markers that follow entities

**Edit → Create UI → Target marker** makes brackets that sit on an entity, and an arc that points to it while it's out of view. Set `UiFollow.target`, in the Inspector or from a script:

```lua
marker:set("UiFollow", "target", enemy)
```

| Field of `UiFollow` | What it does |
|---|---|
| `target`, `offset` | The entity, and metres added to its place (a name above a head). |
| `fit`, `padding`, `minSize` | Sized to the target's meshes as seen, with room around them, and never smaller than `minSize`. |
| `maxDistance` | Hidden when it's further from the camera (metres; 0: never). |
| `stayOnScreen`, `edgeMargin` | Out of view it waits this far inside the screen's edge, on the side to turn to, instead of being hidden. |
| `frame`, `pointer` | Elements under it shown only while the target is in view, and only while it isn't; the pointer's `UiArc` is turned towards the target. |

Where a marker goes is worked out each frame and never written to its `UiRect`, so nothing is saved by accident and undo isn't filled. It doesn't follow the camera's shake, so it stays readable. In the editor the game view shows it in place, and the UI view shows it where its `UiRect` is. Without a target it's hidden while the game runs.

## Effects: chromatic aberration and distortion

Add a `UiEffects` component to a canvas, one on the screen or one in the world. Everything on that canvas is distorted together; other canvases aren't touched.

| Field | What it does |
|---|---|
| `colorFringe` | Chromatic aberration as through a lens: how far red and blue come apart at the corners, in canvas units; none in the middle |
| `colorSplit` | The same everywhere, sideways only |
| `lens` | Above 0 the picture bulges like an old screen, below 0 it's pinched; −0.3 to 1. Nothing is pushed out of the page |
| `waveSize`, `waveLength`, `waveSpeed` | Rows sway sideways by that many units, with that far between waves, and that many waves a second |
| `glitch` | How far random strips jump sideways, twelve times a second |

Scripts change the fields like any other component's, for example to let a cockpit flicker when it's hit:

```lua
function Cockpit:onUpdate(dt)
    self.shock = math.max(self.shock - dt * 2, 0) -- set to 1 by the hit
    self.entity:set("UiEffects", "colorSplit", 14 * self.shock)
    self.entity:set("UiEffects", "glitch", 60 * self.shock)
end
```

- Waves and glitches move only while the game runs. In the editor they stand still, and the UI view shows the canvas without effects, so it can be laid out.
- The pointer goes through the bulge or pinch: a button is clicked where it shows. Colours, waves and glitches don't move it.
- Markers that follow entities stay on their target on a bulging canvas.

How it works: nothing is drawn into a texture first, so text stays sharp. Each quad is drawn over the area it can end up in (`effectBounds`), and each pixel looks up the place of the page it shows (`effectSource` in `shaders/UiShapes.hlsli`). When the colours come apart, the canvas is drawn three times, each time changing only red, green or blue of what's there. So a canvas with fringes costs three times its usual drawing; the bulge and waves alone cost next to nothing extra.

## Rich text

A `UiText` with `richText` on (the default) reads TextMeshPro-style tags:

| Tag | Effect |
|---|---|
| `<color=#f00>`, `#ff0000`, `#ff000080`, `<color=red>`, `</color>` | Colour (sRGB, as picked in a colour picker), with alpha in 8-digit form |
| `<alpha=#80>`, `</alpha>` | Opacity only |
| `<b>`, `<i>`, `<u>`, `<s>` and their closing tags | Bold, italic, underline, strikethrough |
| `<size=24>`, `<size=150%>`, `<size=+4>`, `</size>` | Size in canvas units, relative, or added |
| `<br>` | A line break |
| `<noparse>…</noparse>` | Tags inside are drawn as text |

Tags nest; a closing tag ends the latest one of its kind. Anything that isn't a well-formed tag is drawn as written, so a stray `<` never hides text. `GameUi::parseRichText` turns the string into plain text plus style runs, and layout measures each run at its own size (lines grow to their tallest). Bold is drawn by moving the distance field's edge outwards, italic by shearing the glyph's quad, so neither needs a second font; underlines and strikethroughs are solid quads under or through each run on each line.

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

- **Edit → Create UI → Canvas / Image / Text / Rect / Button / Toggle / Slider / Progress bar / Input field / Scroll view / Drop-down / Arc / Brackets / Target marker / Canvas in the world** runs `ui.create`; widgets come with their parts (a button with a label; a toggle with a box, checkmark and label; a slider with a background, fill and handle; a progress bar with a background and fill; an input field with a text and a placeholder; a scroll view with a mask, a content column and a scrollbar; a drop-down with a caption, an arrow and a hidden list holding its item template), already wired and tinted. One undo step removes what it made (a canvas made along with it too).
- **In Play**, the game viewport's UI takes the mouse, the wheel, typed text, the editing keys and the clipboard while it has focus, and the widgets' events reach the scripts before their `onUpdate`. Paused, clicks are dropped.

### Editing the canvas (UI view)

Unity's way of laying out a UI, in the editor viewport:

- **The UI view**: the toolbar's **UI** button (`viewport.setUiView`), or **F** on a selected UI element (`viewport.focus`), shows the game UI flat in the editor viewport instead of the scene: the screen as a page at the game view's size (1920 × 1080 without one), framed with a margin. The wheel zooms around the cursor; the middle or right button, or Alt + left, pans. A click selects the element under it (Ctrl adds to the selection); F on something that isn't UI goes back to the scene.
- **The Rect tool** (`RectTool`), on the selected element: drag inside to move, an edge or corner to resize (Shift keeps the proportions at a corner, Alt resizes around the centre), the circle to move the pivot (the rectangle stays), the four triangles to move the anchors (they snap to the parent's edges and middle; anchors at one point move together, apart each moves alone). Ctrl snaps: moves to 10 units, anchors to 0.05, the pivot to 0.5. An element placed by a layout group has no handles. A drag previews through `ui.setRect {preview: true}` and records one undo step on release.
- **Anchor presets**: the Inspector's `UiRect` card has Unity's anchor grid: left / center / right / stretch across, top / middle / bottom / stretch down. A click keeps the element where it is; with **Shift** it also sets the pivot, with **Alt** it also moves the element to the anchors (filling the parent along a stretched axis). It runs `ui.anchorPreset`.
- The maths lives in the engine (`Meow2/GameUi/UiRectEdit.h`): `fitRect` solves the UiRect fields that put an element at a rectangle with its anchors and pivot, `applyAnchorPreset` changes anchors keeping the rectangle.
- Fonts show in the Assets dock with their own icon, and the Inspector's font field lists the project's fonts.
- MCP commands:

| Command | What it does |
|---|---|
| `ui.create {kind, name?, parent?, text?}` | Makes a `canvas`, `image`, `text`, `rect` (an empty rectangle, for layout groups), `button`, `toggle`, `slider`, `progressBar`, `inputField`, `scrollView`, `dropdown`, `arc`, `brackets`, `targetMarker` or `worldCanvas` under `parent` or the scene's first canvas, making a canvas when there's none. Returns `{id, canvas}`. |
| `ui.setRect {id, rect, preview?, from?}` | Sets some of an element's `UiRect` fields (`anchorMinX` … `height`, `order`) in one undo step; `preview` changes them without recording, and `from` gives the values undo goes back to (a drag). |
| `ui.anchorPreset {id, x, y, pivot?, position?}` | Unity's anchor grid: `x` left, center, right or stretch; `y` top, middle, bottom or stretch. Keeps the element where it is unless `position`; `pivot` moves the pivot too. |
| `ui.press {id}` | While playing: presses a button or toggle as a click would; its scripts hear it next frame. |
| `viewport.setUiView {enabled}` | The editor viewport's UI view on or off; `viewport.info` says `uiView` and the page's size and zoom. |
| `ui.layout {width?, height?, canvas?}` | The UI laid out for a screen (1920 × 1080 by default), or with `canvas` a canvas in the world on its own page: each visible element's id, name, canvas, `x`, `y`, `width`, `height` in pixels (y down), the canvas's scale and its depth, in drawing order. |
| `regex.test {pattern, text, flags?, replacement?}` | Tries a [regex](Regex.md) before putting it in a field: `matchesWhole`, `found`, the first match's `groups` (null for a group that didn't take part), `all` matches, and `replaced` when a replacement is given. |
| `font.info {font}` | A font by ID or project path: family, `sdfSize`, `spread`, atlas size, glyph and kerning-pair counts, line height. |

Fields are changed with `component.setField` (`UiRect`, `UiImage`, `UiText`, …), as for any component.

## Scripts

| Function | What it does |
|---|---|
| `entity:text()` / `Entity.Text()` | Its `UiText`'s text. |
| `entity:setText(text)` / `Entity.SetText(text)` | Changes it; a newline breaks the line. On an input field these are its text (setting it calls no `onTextChanged`). |
| `entity:options()` / `Entity.Options()` | A drop-down's options, as a list. |
| `entity:setOptions(list)` / `Entity.SetOptions(list)` | Replaces them (the chosen index is clamped). |
| `onTextChanged(text)` / `OnTextChanged(string text)` | Called on an input field's scripts as its text changes. |
| `onSubmit(text)` / `OnSubmit(string text)` | Called when it's submitted. |
| `onClick()` / `OnClick()` | Called on a button's scripts when it's clicked. |
| `onValueChanged(value)` / `OnValueChanged(double value)` | Called on a toggle's (1 or 0), a slider's or a drop-down's (the chosen index, from 0) scripts when its value changes. |
| `entity:uiValue()` / `Entity.UiValue()` | A slider's value, a toggle's 1 or 0, a progress bar's 0..1. |
| `entity:setUiValue(v)` / `Entity.SetUiValue(v)` | Sets it, clamped to its range (a toggle is on when non-zero), without calling `onValueChanged`. |
| `entity:setInteractable(on)` / `Entity.SetInteractable(on)` | Turns a button, toggle, slider, input field or drop-down on or off. |

On an entity without the component they need these are errors that stop that script instance. Scripts also get the [regex](Regex.md) module (`regex.test`, `match`, `findAll`, `replace`, `split`) to check and reshape what players type. Every other field (colour, size, visibility) goes through `entity:set("UiText", "color", {…})` and friends.

## Limits (for now)

- No drag-and-drop; no undo inside an input field; no input method editor (IME) composition window for typing Chinese, Japanese or Korean: composed text arrives when it's committed.
- Scroll views stop at their ends, without elastic overscroll or inertia.
- Elements can't be rotated or scaled; a canvas in the world can.
- Markers that follow entities only go on canvases over the screen.
- On a panel, two plain coloured boxes that exactly touch can show a faint line between them, because their edges are smoothed one by one. Let one overlap the other.
- Meow2Renderer doesn't show canvases in the world or place markers; the editor and games do.
- The game viewport draws nothing without a main camera, so the UI needs one too.
- Text is left to right, one font per text (rich text changes colour, style and size, not the font).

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
| `GameUi.UiRectEdit.FitRectPlacesExactly`, `AnchorPresets`, `UnitsAndParents` | Fitting a rectangle, anchor presets, boxes ↔ units, parents |
| `Editor.UiCommands.SetRect`, `AnchorPreset`, `CreateWidgets` | `ui.setRect` (previews, `from`), `ui.anchorPreset`, widgets made by `ui.create` |
| `Editor.RectToolPage.FrameAndZoom`, `Editor.RectToolTest.HitTests`, `MoveAndResize`, `PivotAndAnchors` | The UI view's page and every Rect tool handle |
| `Editor.InspectorDockTest.AnchorPresetsAndUiView` | The anchor grid in the Inspector, the UI button and focus entering and leaving the UI view |
| `GameUi.UiInteraction.ButtonClick`, `ToggleAndSlider`, `Navigation`, `GameUi.UiWidgets.FillsAndTints`, `ClickFlashesPressed`, `SpamClicksAllCount` | Clicks, drags, focus and navigation, fills and tints, the pressed flash, several clicks per frame |
| `Scripting.LuaUi.WidgetEvents`, `Scripting.CSharpUi.WidgetEvents` | `onClick`, `onValueChanged` and the value functions in both languages |
| `Editor.PlayModeTest.UiPressReachesScripts` | `ui.press` and a click in Play reach the scripts; paused clicks dropped |
| `Core.Regex.*`, `Core.Utf8.*` | The regex engine (see [Regex](Regex.md)) and UTF-8 helpers |
| `GameUi.UiRichText.*` | Tag parsing, malformed tags as text, runs measured and drawn: colours, bold, italic, underlines, sizes |
| `GameUi.UiInputField.TypeEditSubmit`, `ContentTypeAndPatterns`, `CaretSelectionClipboard` | Typing, editing keys, submit and cancel; content types, limits and patterns; the caret, selection and clipboard |
| `GameUi.UiScrollRect.WheelAndClip`, `DragBarAndFocus` | The wheel, clamping and mask clipping; dragging, scrollbars both ways, focus scrolled into view |
| `GameUi.UiDropdown.OpenPickClose`, `ListDrawsOnTop` | Opening, the items, keys and clicks, closing; the open list over later siblings and outside masks |
| `GameUi.UiInteraction.WheelAndNavLinks` | The wheel on sliders, explicit navigation links |
| `Scripting.LuaUi.RegexApi`, `Scripting.CSharpUi.RegexApi` | The regex module and the input-field and drop-down functions and callbacks in both languages |
| `Editor.UiCommands.CreateInputScrollDropdown` | The new `ui.create` kinds and `regex.test` |
| `Editor.PlayModeTest.InputFieldReachesScripts` | Typing and submitting in Play reach the script; copying fills the clipboard |
| `GameUi.UiWorld.*` | A panel's page, its bend, and the ray back from the world to the page |
| `GameUi.UiArc.RadiiAndFill`, `GameUi.UiBrackets.EightSolidQuads` | The quads of arcs and brackets |
| `GameUi.UiFollowTest.*` | Markers in view, fitted, at the edge, too far away and without a target |
| `RhiGpu.WorldUiPassTest.*` (gpu) | Panels drawn in place, hidden by the scene or on top of it, bent without gaps, arcs |
| `GameUi.UiEffects.*` | The bulge, the area a distorted quad needs, limits, and that only its own canvas is distorted |
| `RhiGpu.UiPassTest.EffectsPerCanvas`, `RhiGpu.WorldUiPassTest.ColorsComeApartAndBulge` (gpu) | Red, green and blue beside each other, the bulge and waves, on the screen and on panels |
| `Game.WorldUi.BulgingButtonsAreClickedWhereTheyShow` | The pointer through a bulge, on the screen and on a panel |
| `Editor.PanelPicks.PanelsSortedAmongMeshes` | Clicking panels among meshes in the editor |
| `Game.WorldUi.*` | Clicks and drags on flat and bent panels through the game's camera |
| `Editor.UiCommands.CreateWorldCanvasArcAndMarker` | The new `ui.create` kinds, a panel's page and undo |

## Further reading

- Chris Green, *Improved Alpha-Tested Magnification for Vector Textures and Special Effects* (Valve, SIGGRAPH 2007): distance-field text.
- [stb_truetype](https://github.com/nothings/stb/blob/master/stb_truetype.h): the rasteriser, including `stbtt_GetGlyphSDF`.
- Unity's [RectTransform](https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/class-RectTransform.html) and [Canvas Scaler](https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/script-CanvasScaler.html), which these components follow, and its [Selectable navigation](https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/script-SelectableNavigation.html).
