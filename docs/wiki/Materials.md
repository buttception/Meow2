# Materials and textures

Materials you make in the editor, as in Unreal: **material files** (`.m2material`) with the renderer's PBR values and textures, **material instances** that change a few values of a parent, **per-slot material overrides** on entities, and **texture import settings**. The editor opens a window per asset: a material editor with a preview sphere, and a texture viewer.

- Code: `Meow2Engine/include/Meow2/Assets/Material/MaterialFile.h`, `Assets/Texture/TextureSettings.h`, `Graphics/Renderer/MaterialLibrary.h`; editor: `Meow2Editor/src/Editing/AssetCommands.*`, `Editing/MaterialPreview.*`, `Panels/MaterialEditorDock.*`, `Panels/TextureViewerDock.*`.
- Status: ✅ (#246, pulled forward from M14 at the owner's request; coatings in #331, glass in #335). A node graph that generates shaders could come later on top of these files.

## Material files

A material is the metallic-roughness model the renderer draws (techstack.md §11): base colour, metallic, roughness, a normal map, occlusion, emissive light, alpha (opaque, mask, blend) and double-sided. Each texture slot names a texture asset by ID; a colour or number multiplies its texture, as in glTF.

```toml
# Meow2 material.
format = "meow2.material"
version = 1

[values]
baseColor = [1.0, 1.0, 1.0, 1.0]
baseColorTexture = "01a21e3c-0c41-8000-81a2-3d9b6f02c5e4"
metallic = 0.0
roughness = 0.5
metallicRoughnessTexture = ""
normalTexture = ""
normalScale = 1.0
occlusionTexture = ""
occlusionStrength = 1.0
emissive = [0.0, 0.0, 0.0, 1.0]
emissiveTexture = ""
alpha = "opaque"
alphaCutoff = 0.5
doubleSided = false
clearCoat = 0.0                 # and the other coatings, below
```

- **Colours are linear light**; emissive may go above 1 (light brighter than white). Metallic, roughness, occlusion strength and alpha cutoff lie in 0..1.
- **A new material's defaults** are Unreal's: white, not metallic, half rough (`newMaterial()`). glTF's defaults (metallic 1, rough 1) stay with imported models.
- **The writer is deterministic** (`writeMaterial()`): a header, then the values in a fixed order with floats in their shortest form, so the same material always gives the same text and git diffs stay small. The reader (`parseMaterial()`) refuses another format, a newer version, unknown keys and wrong types, naming the file and the key; it never asserts.
- A material is an asset like any other: its `.meta` sidecar holds its ID ([Assets](Assets.md)).

## Coatings and reflections

Values for car paint, varnish, cloth and unusual reflections, from glTF's `KHR_materials_*` extensions. **The defaults draw as if they weren't there**, and cost nothing.

| Value | Default | What it does |
|---|---|---|
| `clearCoat`, `clearCoatTexture` (R) | 0 | A thin clear layer on top, with a highlight of its own over whatever is under it: car paint, varnished wood, wet stone. |
| `clearCoatRoughness`, `clearCoatRoughnessTexture` (G) | 0 | How blurred the coat's reflections are; the surface under it keeps its own roughness. |
| `clearCoatNormalTexture`, `clearCoatNormalScale` | none, 1 | The coat's own bumps. Without one the coat is smooth: it fills in the bumps of `normalTexture`, as lacquer does. |
| `sheenColor`, `sheenColorTexture` (RGB) | black | Light scattered by fibres standing up from the surface: the soft bright edges of velvet and felt. |
| `sheenRoughness`, `sheenRoughnessTexture` (A) | 0 | How far from the edges it spreads (treated as at least 0.1). |
| `specular`, `specularTexture` (A) | 1 | How strongly a non-metal reflects, 0..1. 0 removes its reflections altogether. |
| `specularColor`, `specularColorTexture` (RGB) | white | Tints a non-metal's reflections seen face on. |
| `ior` | 1.5 | Index of refraction, 1 or more: how much the surface bends light, which decides how much it reflects. Water 1.33 (2 %), most things 1.5 (4 %), diamond 2.4 (17 %). |

- Metals ignore `specular`, `specularColor` and `ior`: their reflection is their base colour.
- The strength textures read alpha, so one image can hold the colour and the strength (as glTF files do).
- A stronger glow needs no value of its own: `emissive` already goes above 1. A model's `KHR_materials_emissive_strength` is multiplied into it.
- Files saved before these values existed read as before; the file version is still 1. An *older* build refuses a file that has them, naming the first one.

How they're shaded is in [Rendering → Coatings](Rendering.md#coatings-clear-coat-sheen-and-reflection-strength).

## Glass and liquids

Values for what light passes through (glTF's `KHR_materials_transmission` and `KHR_materials_volume`). Models bring them in, and they're edited like every other value.

| Value | Default | Meaning |
|---|---|---|
| `transmission`, `transmissionTexture` (R) | 0 | How much light passes through instead of scattering back: 1 for glass and water. Above 0 the surface shows what's behind it. |
| `thickness`, `thicknessTexture` (G) | 0 | How much of it there is behind the surface, in the mesh's units (scaled with the entity). It bends what's seen through it; 0 is a thin sheet, like a window pane, which bends nothing. |
| `attenuationColor`, `attenuationDistance` | white, 0 | What's left of white light after that distance inside, in metres: thick parts get darker and more coloured. A distance of 0 keeps it clear. |

- **`roughness` frosts it**, `ior` says how much it bends (water 1.33, glass 1.5, diamond 2.4), and `baseColor` tints everything seen through it. Use a `metallic` of 0: metal lets nothing through.
- **Leave `alpha` opaque.** Blending makes a surface *absent* in part, reflections included, like smoke or gauze; glass is all there and still shows its highlights.
- Window glass: `transmission = 1`, `roughness = 0`. A bottle: add `thickness` and a green `attenuationColor`. Bathroom glass: `roughness = 0.4`.

How it's drawn, and what it can't show, is in [Rendering → Glass and liquids](Rendering.md#glass-and-liquids).

## Glow: outline and grid

Light the shader works out by itself, without textures or UVs. It's added to `emissive`, and like it gets a halo with [bloom](Lights2D.md) on, from colours brighter than white (the "×" box beside the colour).

| Value | Default | Meaning |
|---|---|---|
| `edgeColor` | black (none) | Light where the surface turns away from the camera: the outline of a force field or a highlighted ship. |
| `edgeWidth` | 0.3 | 0 to 1: how far it reaches in from the outline. |
| `gridColor` | black (none) | Glowing lines all over the object: a neon arena, a hologram. |
| `gridSize` | 1 | Metres from line to line. |
| `gridWidth` | 0.03 | How wide the lines are, in metres. |

- **A shield:** `alpha = "blend"`, a `baseColor` with an alpha of 0, and an `edgeColor`: only the outline is there. **A hologram:** the same with a grid. The surface is as solid as it glows, so see-through materials glow as brightly as solid ones, and the lines and outline of the far side show through.
- **The outline suits round shapes.** On a box, a whole side is at the same angle to the camera, so it lights up as a whole or not at all.
- **The lines** are cut across the object's own axes, one through its middle on each. They turn and move with it, and are as far apart however it's scaled. On an animated character they stay in place while the limbs move through them.
- **Far lines blend** into an even glow instead of flickering.
- **Bounced light** ([BouncedLight](BouncedLight.md)) sees the grid as an even glow of the same strength. The outline lights nothing around it, because it's in another place for everyone who looks.

To highlight something while the game runs, give it a material with an outline: `entity:set("MeshRenderer", "materials", …)`.

## Material instances

An instance names a **parent** and lists only the values it changes:

```toml
# Meow2 material instance: the values it changes from its parent.
format = "meow2.material"
version = 1
parent = "01a21e3c-0bd2-8000-81a2-3d9b6f02c5e4"

[values]
roughness = 0.8
baseColorTexture = "01a21e3c-0c77-8000-81a2-3d9b6f02c5e4"
```

`resolveMaterial(id, load)` gives the values it draws with: the defaults, then each file from the root of its parent chain down, each applying what it overrides. So editing the parent changes every instance that doesn't override that value, and an instance of an instance works too. A chain that loops, or is deeper than 16, is refused.

## Texture import settings

A texture asset (a `.png` or `.jpg` with its `.meta`) is cooked by its `[texture]` table, kept in the same `.meta` as its ID:

```toml
id = "01a21e3c-0c41-8000-81a2-3d9b6f02c5e4"

[texture]
compress = false
kind = 'color'
mipmaps = true
```

| Setting | Values | Effect |
|---|---|---|
| `kind` | `color` (sRGB), `data` (linear), `normalMap` | Colour for base colour and emissive; data for roughness, metallic, occlusion; normal maps keep X and Y (BC5 when compressed). |
| `compress` | `true`, `false` (default) | BC7 (BC5 for normal maps): a quarter of the memory; slow to cook in Debug. |
| `mipmaps` | `true` (default), `false` | The whole mip chain, or only the full size (UI, pixel art). |

`loadTexture(assets, id)` reads, decodes and cooks a texture with its settings; `writeTextureSettings()` rewrites the table and keeps the ID and every other key.

## Overrides on entities: material slots

A model's meshes are made with its materials; each part of a mesh remembers which of the model's materials it came from, its **slot** (`GpuSubmesh::slot`, the glTF material index). Parts that name no material share one more slot, after the model's own ("Default material"; slot 0 in a file without materials). `MeshRenderer::materials` overrides by slot:

```toml
[entity.MeshRenderer]
mesh = "01a1de35-de27-8000-80a6-32fb36de084a"
materials = ["", "01a21e3c-0bd2-8000-81a2-3d9b6f02c5e4"]   # slot 0 keeps its own, slot 1 gets the material
```

- `materials[s]` draws the parts from slot `s` with that material asset; `""` (or a slot past the end) keeps the mesh's own.
- It's a new field type, an **asset list** (`Scene::FieldType::AssetList`, `std::vector<AssetId>`): a TOML array of ID strings in files, a JSON array in commands. MeshRenderer is version 3 now; version 2 files are upgraded (no overrides) and an older build drops the field.

## On the GPU: MaterialLibrary

`Renderer::MaterialLibrary` loads the material assets a scene uses into its GpuScene: one GPU material per material or instance, built from its resolved values, and each texture uploaded once with its own settings, however many materials use it.

- `prepare(scene)` loads what the scene's MeshRenderers name (cheap when nothing is new, so it runs every frame); `gatherInstances()` takes the library's `lookup()` and uses its GPU materials for overridden slots.
- `materialChanged(id)` rebuilds a material **in place** (`GpuScene::setMaterial()`) and every loaded instance whose parent chain includes it; the edit shows at the next frame. `textureChanged(id)` uploads a texture again and rebuilds the materials that use it (the old GPU copy stays until the scene closes, as model hot reload does).
- **Missing textures:** a material that names a texture that can't be found or read is drawn as a glowing pink and black checker, in the scene, in reflections and in the light it bounces. The same goes for a model's own materials ([glTF](Gltf.md)). The shader works the checker out from where a point is on the object (`missingTexture()` in `Vertices.hlsli`): squares of 25 cm, or six along the longest side of something small, cut through it like a solid checkerboard. So they don't depend on the model's UVs, aren't stretched, move with the object, and don't flicker far away (averaged over the pixel). No error texture is loaded, so none can be missing. On a character bent by its skeleton the squares slide a little as it moves. Any texture counts, not only the base colour, and the log says which file. The rest of the material is matte and opaque until the texture is back.
- A material that can't be loaded (missing file, parent loop) is logged once and its parts keep their own material.
- `GpuScene::setMaterial()` counts as a change to cached shadows (an alpha mask can change what casts).
- The editor's world and Meow2Renderer's scene views each own one.

## In the editor

- **Assets dock:** materials and textures are listed with their icons. Double-click opens the asset's window; right-click offers *Create material*, *Create material instance* (on a material) and *Open*. New files go in the clicked folder, or `Assets/`.
- **Asset windows:** one per asset, floating at first; drag one onto any dock area to make it a tab. Opening an asset that's open brings its window forward (`EditorMainWindow::openAssetEditor()`, the `asset.open` command).
- **Material editor:** a preview sphere and a row per value: colour swatches (a colour picker; emissive has a brightness), numbers, texture drop-downs of the project's textures, alpha mode, double-sided, and under a heading the coatings and reflections. An instance's rows have an **Override** box: off, the value comes from the parent (greyed); ticking keeps the current value as the instance's own, unticking takes the parent's again. Every edit is saved at once and can be undone. Numbers can be dragged left or right by their box or name: the preview sphere follows, and the material is saved (and changes in the scene) when you let go.
  - The preview (`renderMaterialPreview()`) is drawn on the CPU: one sun, a soft sky, GGX highlights, the normal map, occlusion, emissive, a clear coat (without its normal map) a sheen and glass, alpha over a checkerboard, a filmic curve. It has no shadows or image-based reflections, so a smooth metal looks darker than in the scene.
- **Texture viewer:** the picture with R, G, B, A buttons (one channel alone shows as grey), a mip drop-down, zoom (Ctrl + wheel, 1/16× to 32×, texels as squares past 1×) and drag to pan; its size, GPU format and memory; and its settings (kind, compression, mipmaps), which cook it again and update every material using it. The picture is the uncompressed mip chain. The viewer keeps the shown mip's pixels (read straight from the preview cook through `AssetCommands::textureMip()`, no PNG) and fetches them again only when the mip or the texture changes; the channel buttons just re-mask them (`showChannels()`), so a toggle takes about 25 ms on a 2048² texture in a Debug editor instead of about 2 s (#250). `texture.image` still gives agents PNGs.
- **Inspector:** MeshRenderer's *materials* shows a row per material slot of the entity's mesh, named after the model's material, each a drop-down of the project's materials.

### Commands

| Command | Kind | Parameters | What it does |
|---|---|---|---|
| `material.create` | action | `path` | A new material file with the defaults; returns its ID. |
| `material.createInstance` | action | `parent`, `path` | A new instance of a material. |
| `material.get` | query | `material` | Its resolved values, which it overrides, its parent, its textures' paths. |
| `material.set` | action | `material`, `param`, `value` | Sets (overrides) one value; undoable. |
| `material.inherit` | action | `material`, `param` | An instance takes a value from its parent again; undoable. |
| `material.preview` | query | `material`, `size` | The preview sphere as a PNG (MCP shows it as an image). |
| `material.list` | query | — | The project's materials with their IDs. |
| `texture.info` | query | `texture` | Size, mips, GPU format, memory, settings. |
| `texture.setSettings` | action | `texture`, `kind`, `compress`, `mipmaps` | Changes import settings (only those given); undoable. |
| `texture.image` | query | `texture`, `mip`, `channels`, `maxSize` | A mip level as a PNG (MCP shows it as an image). |
| `mesh.slots` | query | `mesh` | A mesh's material slots and their names. |
| `asset.open` | action | `path` | Opens the asset's window. |

Materials and textures are named by their asset ID or their path in the project. Material edits are files on disk, so they're saved at once; Edit → Undo writes the file back.

## Why it's done this way

- **Files plus instances, not a node graph** (owner decision 2026-11-28): every material the renderer draws is the same PBR shader with different values and textures, so a file of values covers it, and instances give Unreal's "one master material, many variations" without generating shaders. A node graph needs a shader per material and pipelines per material, against today's single bindless shader; it can be added later, writing these files' values from its outputs.
- **Overrides by slot**, as Unreal's material slots: a model's parts keep their meaning (Sponza's "fabric" slot) whatever the mesh's triangle order.
- **Settings in the texture's `.meta`**, next to its ID: they belong to the texture, not to a material, so every material using it agrees.
- **A CPU preview** instead of a GPU one: the GPU scene is shared by the viewports, so a preview sphere would need a scene and views of its own; a CPU shader of the same model is instant and needs nothing.
- **In-place GPU updates** (`setMaterial()`): instances keep their material index, so editing doesn't touch instance buffers or slots.

## Tests

| Test | What it checks |
|---|---|
| `Assets.MaterialFile.RoundTrip` | Every value survives writing and reading; the text is the same twice. |
| `Assets.MaterialFile.InstanceOverrides` | An instance changes only what it overrides; the parent's edits and the defaults show through, two levels deep. |
| `Assets.MaterialFile.BadFiles` | Broken files, wrong types, out-of-range values, unknown keys, a loop and a missing parent are refused with a message. |
| `Assets.MaterialFile.GlassRoundTrip` | So do glass values. |
| `Assets.MaterialFile.GlowRoundTrip` | So do the outline and grid; an instance overrides the last value alone. |
| `Assets.MaterialFile.CoatingsRoundTrip` | Coatings survive a round trip, out-of-range ones are refused, and an instance overrides the last value alone. |
| `Assets.TextureSettingsTest.MetaRoundTrip` | Settings in a `.meta` keep its ID and other keys; bad values are refused. |
| `Assets.TextureSettingsTest.CookFollowsSettings` | Colour is sRGB RGBA8, data linear, mipmaps off keeps one level, a compressed normal map is BC5. |
| `Scene.ComponentRegistryTest.AssetListField` | An asset list reads, writes, survives a scene file; a bad ID is a warning. |
| `Renderer.SceneModel.MobilityComesFromTheTransform` | MeshRenderer is version 3; `materials` migrates up and down. |
| `RhiGpu.GpuSceneTest.MaterialOverridesApply` (and D3D12) | An override draws its slot with the material, the other slot keeps its own, and a changed file updates the same GPU material. |
| `Editor.TextureViewer.ChannelsMipsAndSettings` | Size, format, mips and memory; channels and mips change the picture; settings are saved, shown and undoable. |
| `Editor.TextureViewer.ChannelsDontRefetch` | Channel buttons and zoom fetch nothing; a different mip or a settings change fetches once; without the direct reader the viewer still works through `texture.image`. |
| `Editor.TextureChannels.MasksChannels` | All channels share the picture, none is nothing, one is opaque grey, some keep their colours and show alpha only when chosen; other formats are converted. |
| `Editor.MaterialEditor.EditsSaveAndUndo` | Edits are saved and undoable, the preview follows, an instance inherits and overrides. |
| `Editor.MaterialEditor.EditsGlass` | Glass is shown, edited and undone in the window, and changes the preview. |
| `RhiGpu.GpuSceneTest.EdgeGlowLightsTheOutline`, `GridGlowDrawsLines` (and D3D12) | Outline and lines are where they should be, deferred and forward, solid and see-through; a larger copy has more lines. |
| `Editor.MaterialEditor.EditsGlow` | The outline and grid are edited and undone in the window, and change the preview. |
| `Editor.MaterialEditor.EditsCoatings` | Coatings are shown, edited and undone in the window; each changes the preview; out-of-range values are refused. |
| `Editor.AssetsDockMaterials.CreateMaterialAndInstance` | Materials get `.meta` IDs and are listed; one window per asset. |
| `Editor.MaterialOverrides.MaterialOverrideCommand` | `MeshRenderer.materials` set and undone through commands, described as an asset list. |
