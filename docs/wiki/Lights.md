# Lights, shadows and automatic exposure

Point and spot lights on entities, as many as a scene needs (up to 1024 in view), with shadows that soften with distance, and an exposure that follows how bright the picture is. Sprites in 2D scenes are lit by the same component in their own way: see [2D lighting](Lights2D.md), where bloom is too. Light that bounces off surfaces has its own page: [Bounced light](BouncedLight.md). The sun and the sky aren't lights here: they belong to the scene ([Scene settings](Editor.md#scene-settings)).

## Using lights

In the editor, Edit → Create light → Point light or Spot light. A new one appears 3 m up at the origin; a spot is turned to shine straight down. Move and turn it like any entity (a spot shines along its +Z), and change it in the Inspector:

| `Light` field | Default | What it does |
|---|---|---|
| `type` | `point` | `point` shines every way, `spot` in a cone along +Z |
| `color` | white | Linear colour; alpha isn't used |
| `intensity` | 10 | Brightness one metre away, in the units of the sun's strength (the sun is 3 by default) |
| `range` | 10 | Metres it reaches; nothing beyond is lit |
| `innerAngle`, `outerAngle` | 20, 30 | Spot only: degrees from the axis where full brightness ends, and where the cone ends |
| `enabled` | on | Off, it lights nothing and costs nothing |
| `castShadows` | off (on for a new spot) | Meshes block its light |
| `fogStrength` | 1 | How brightly its beam shows in [fog](Fog.md); 0 not at all |
| `size` | 0.05 | The lamp's radius in metres. The larger, the softer its shadows get away from what casts them; 0 is sharp everywhere |

- **In the viewport** a light has an icon, filled while it's on; click it to select. Selected, a point light shows its range and a spot its cone.
- **Keep the range as small as looks right.** The cost of a light is the pixels it reaches.
- **Over MCP:** `light.create {kind, name, parent}`, then `component.setField` on `Light`.
- **Scripts** change any field with `entity:set("Light", …)` ([Scripting](Scripting.md)): `self.entity:set("Light", "intensity", 4)`, `self.entity:set("Light", "enabled", false)`.
- **glTF files** with `KHR_lights_punctual` bring their point and spot lights along (directional ones are skipped: the scene has one sun). Candela are read as `intensity` one to one; a light without a range gets one that ends where its light has faded to 0.02, next to nothing.
- **Seeing the cost:** the Debug dock's Lights view colours each pixel by how many lights its tile has. The Stats dock counts the lights.

## Shadows

Tick `castShadows` on a light. An object's shadow is sharp where the object touches the ground and gets blurrier the farther it falls, as real ones do; `size` sets how much. The sun has the same: `sunSize` in Scene settings is the width of its disc in degrees (the real sun's is 0.53; a hazy sky looks like 2 to 5).

- **Cost.** A spot needs one shadow map, a point light six, and so does a spot wider than 50° from its axis. A map is drawn again only when the light moves or something that casts a shadow in its reach does, so a lamp over a still room costs its drawing once. After that the cost is the softening, per pixel the light reaches.
- **Static and movable:** mark what never moves as Static and what does as Movable (`LocalTransform.mobility`); static casters come from a cache even while others move through the light.
- **Many lights.** All maps share one atlas of 4096 × 4096 texels per viewport. Lights large on screen get larger maps. When there are too many, maps get smaller, then the lights smallest on screen go without a shadow; the Stats dock and the log say so.
- **Memory:** 128 MB for each viewport that sees a light with shadows, taken the first time one does.
- **Old scenes** look as they did: their lights cast no shadows and their sun's are sharp. New scenes start with the real sun's size.
- **A lamp inside its own model:** what is closer than `size` to the light (2 cm at least) casts no shadow, so make the size as large as the bulb's model.

Not yet: shadows from sprites, and blended surfaces as casters (glass lets light through).

### Ray-traced shadows

Scene settings → `rayTracedShadows` traces shadows with rays instead of looking them up in maps. Edges are soft for the right reason, shadows join what casts them, and there's no map resolution to run out of. It's off by default.

- **What is traced:** the sun, and the four lights with shadows that are largest on screen. Other lights keep their maps, and so do see-through surfaces and everything in forward shading.
- **What it needs:** a GPU with ray queries (NVIDIA RTX, AMD RX 6000, Intel Arc, or newer) and deferred shading. Elsewhere the setting does nothing and the maps are used, so a scene can have it on for every player.
- **Softness** comes from the same `sunSize` and `size` as before. At 0 the edge is sharp.
- **Movement:** the result gathers over several frames, so a very soft shadow can take a moment to settle after something moves.
- **Very thin shadows** blur: the denoiser averages neighbouring pixels, so a row of shadows only a few pixels wide on screen turns into an even grey.
- **Cut-out materials** (leaves, fences) let light through their holes.
- **Memory:** per viewport about 17 bytes per pixel for each traced light (36 MB at 1080p), plus the scene's ray-tracing structures.
- **Over MCP and in files** it's the `Environment` setting's field; Meow2Renderer has it as RAY-TRACED SHADOWS in the Stats window. Scenes saved before it open with it off.

## Automatic exposure

The exposure is what the scene's light is multiplied by before tone mapping, like a camera's. Scene settings → `autoExposure` lets it adapt, as an eye does when it walks from daylight into a cellar:

| `Environment` field | Default | What it does |
|---|---|---|
| `autoExposure` | off | On, each viewport finds its own exposure |
| `exposure` | 1 | Off: the exposure. On: a compensation multiplied on top (2 is one stop brighter) |
| `autoExposureMin`, `autoExposureMax` | 0.1, 8 | The least and the most it may choose. A night scene should stay dark: lower the maximum |
| `autoExposureToLight`, `autoExposureToDark` | 3, 1 | How fast it follows when the picture gets brighter, and darker |

- 2D scenes ignore it: their colours are shown as chosen.
- A debug view holds it where it is, because a view's colours aren't brightness.
- Scenes saved before it exists open with it off, so they look the same.

## How it works

### Finding the lights of a pixel: tiled culling

Going through every light for every pixel costs lights × pixels, though most lights reach few of them. So each view sorts them out first:

1. **CPU, per view** (`buildLightGrid()`): lights outside the view frustum are left out, the rest sorted by distance from the camera (past 1024, the farthest are dropped, with one warning). The depth range is cut into 1024 slices (**depth bins**), each storing the first and last light index that reaches it.
2. **GPU, per 16 × 16 pixel tile** (`csCullLights`): every light's sphere is tested against the tile's four side planes, and the ones that touch it set their bit in the tile's **bit mask**.
3. **A pixel** takes its tile's mask, keeps the bits between the first and last index of its depth's bin, and goes through those.

Because the lights are sorted by depth, the bin narrows the mask well. The two together are far smaller than a list per 3D cell (clustered shading): one bit per light per tile, 1024 small bins.

- **Deferred and forward use the same lists.** The deferred pass reads them once per pixel. The forward path, and blended surfaces, which have no single depth per pixel, read the same ones ("Forward+"). Neither needs a depth prepass: the bins are by depth, not by what is at that depth. Both call one function in `shaders/Lighting.hlsli`, so they match.
- **Deferred lighting stays a full-screen pixel pass.** In compute it could group pixels by how many lights they have, but it would lose the hardware's sRGB and render target compression, and the light loop is the same. It's the same shader with a few more lines, and a scene without lights runs exactly what it ran before.
- **Falloff:** 1/distance², as real light, times a window that reaches zero at the range without a visible edge. A spot also fades between its two angles.
- **Why not a light per draw call**, as older engines do? It ties cost to objects × lights and needs the CPU to pair them; here drawing stays GPU-driven.

### Shadow maps in one atlas

A shadow map is a picture of depths taken from the light: a point is in shadow if the map saw something nearer in its direction. `GpuSceneLightShadows.cpp` keeps two depth textures per view, cut into squares by `ShadowAtlas`: one with static casters only, and the one shading reads.

1. **Who gets how much.** A light's map gets about as many texels as the light's reach has pixels on screen, rounded up to a power of two (128 to 1024; a cube's faces half). `ShadowAtlas` hands out squares and leaves a light its square from frame to frame, because moving it means drawing it again. Squares of power-of-two sizes always fit if their areas do, so a broken-up atlas can be packed afresh when needed.
2. **What to draw.** Each map remembers a fingerprint of its light (place, direction, range, size) and of the static and the movable casters in its reach. The same fingerprints: nothing is drawn. Only a movable caster changed: the static square is copied and the movable casters drawn over it. Otherwise the static square is drawn first.
3. **Drawing.** Two render graph passes, "Light shadows: static" and "Light shadows", go through all the maps that need it: each is culled on the GPU like a camera's view, and drawn into its square.
4. **Looking up.** A spot projects the point through its cone. For a point light the axis with the largest coordinate says which of the six faces to read; every sample picks its own face, so there's no seam at the cube's edges.

- **Why an atlas and not a texture per light?** One texture has one state and one heap index, and sizes can change every frame without making textures.
- **Why a cube of six flat maps and not two paraboloids?** Flat maps draw straight triangles correctly; a paraboloid bends space between vertices, so large triangles cast wrong shadows.

### Soft edges: PCSS

From a point near a shadow's edge, part of the lamp is visible: that's the **penumbra**. Its width follows from similar triangles: lamp size × (distance to the receiver − distance to the blocker) / distance to the blocker. `SoftShadows.hlsli` does this in two steps, *percentage-closer soft shadows*:

1. **Find blockers:** 16 samples around the point in the map. None nearer than the point: it's lit, done. Otherwise their average distance gives the penumbra's width.
2. **Filter:** 8 to 32 samples spread over that width, each comparing depths between four texels; the share that's lit is the result.

- **The samples are spread on the receiving surface**, not across the light's direction, so each is compared with the surface's own depth there. Without that, a wide blur makes flat floors shadow themselves, and hiding it with a large bias lets shadows come loose from what casts them.
- **Each pixel turns its samples by a different angle,** so too few of them show as fine grain and not as bands. Temporal anti-aliasing, later, averages it away.
- **The sun's rays are parallel,** so its penumbra is the blocker's distance times the disc's angle, at most 24 texels wide. With `sunSize` 0 the old filter runs, pixel for pixel.
- **What it can't do:** it guesses from one depth per texel what the whole lamp sees, so overlapping blockers at different heights blur a little wrong. Ray tracing asks the scene itself.

### Ray-traced shadows: one ray, then a denoiser

`GpuSceneRayShadows.cpp` and `shaders/RayShadows.hlsl`. A map guesses from a picture of depths; a ray asks whether a triangle is in the way.

1. **The structures.** A GPU finds what a ray hits through a tree of boxes, an *acceleration structure*. There are two levels: one per mesh, built once when the mesh is first needed, and one for the scene that places the meshes, built again only in frames where an instance, mesh or material changed. Its records are written in compute out of the GPU instance buffer, so the CPU doesn't go through the instances ([Rhi](Rhi.md#ray-queries)).
2. **One ray per pixel and light** (`csTrace`), towards a random point of the sun's disc or of the lamp's sphere. Near a shadow's edge some rays arrive and some don't, in the proportion of the lamp that can be seen. That's the penumbra, as noise. Each answer is one bit.
3. **Earlier frames** (`csClassify`). The G-buffer's *motion vectors* say where each pixel's surface was last frame. If it was visible there, that frame's result is blended in, so a still picture gathers many rays per pixel. If the result differs too much from what the rays around it now say, the old one is dropped; that's what keeps moving shadows from leaving trails. Tiles that are wholly lit or wholly dark are marked, and skipped by the blurs.
   "Motion" is that of the nearest surface in a 2 × 2 block, read from the textures: AMD's header asks neighbouring threads instead, but counts them differently from shader model 6.6.
4. **Three blurs** (`csFilter0` to `2`), each reaching twice as far as the one before, wider where the result varies more, and never across a depth or normal edge.
5. **Lighting** reads the result instead of the map. `LightData.shadow.z` says which result is a light's, if it has one.

- **Steps 3 and 4 are AMD's** FidelityFX shadow denoiser, two headers copied into `external/ffx-shadows-dnsr/` (MIT). NVIDIA's NRD is stronger, but it's a library with its own resources and a licence of its own; AMD's is HLSL that fits into our passes and runs on every vendor's GPU.
- **Ray queries and not ray-tracing pipelines.** A query is a loop inside an ordinary compute shader. Pipelines with shader tables pay off when a hit runs material code, as reflections do; a shadow only needs to know "hit or not".
- **A light keeps its place** among the four while it's one of them, because its gathered frames belong to it.
- **Pixels a light can't brighten count as lit,** since the blurs mix neighbours and a dark one would darken the edge of the light.
- **The maps are still drawn,** because forward and see-through surfaces read them. Static casters are cached, so that costs little in a still scene.

### Measuring brightness: a histogram

A compute pass (`AutoExposure.hlsl`) counts the scene's pixels in 256 bins by the logarithm of their luminance, after the scene and before the grid, sprites and gizmos. The CPU reads it back a few frames later (it never waits for the GPU) and takes the average of the pixels between the 50 % and 95 % brightest. The exposure that would put that at middle grey (0.18) is the target, and the current exposure moves towards it exponentially, in stops, so it's as fast at 30 as at 240 frames per second.

- **Why not a plain average?** One lamp or a black corner would pull it. A histogram lets the extremes be left out.
- **Why logarithmic?** Eyes judge ratios: 1 to 2 looks like the same step as 10 to 20.
- **Why adapt on the CPU?** The exposure is multiplied in while shading (it keeps the RGBA16F target in range), and the sky needs the number too. One value on the CPU serves both, and a few frames' delay can't be seen next to adaptation that takes a second.

### Main types

| Type | What it is |
|---|---|
| `Scene::Light` | The component |
| `Renderer::gatherLights()` | Lights of a scene, as `LightDesc` |
| `Renderer::buildLightGrid()` | Culling, sorting and depth bins for one view |
| `GpuScene::setLights()`, `lightsInView()`, `lightsDropped()` | Draws with them |
| `Renderer::ShadowAtlas` | Which square of the atlas each light's maps are in |
| `GpuScene::setLightShadows()`, `lightShadowStats()` | Shadows on or off; how many lights, maps and redraws |
| `GpuScene::setRayShadows()`, `rayShadowsSupported()`, `rayShadowLights()` | Ray-traced shadows on or off; whether this GPU can; how many lights are traced |
| `Renderer::AutoExposure` | Histogram pass, readback and adaptation for one viewport |

## Tests

| Test | What it checks |
|---|---|
| `Renderer.LightGrid.*` | a spot's bounding sphere holds its cone; every light that reaches a depth is in its bin; the nearest 1024 are kept; gathering skips what's off |
| `RhiGpu*.GpuSceneTest.LightTilesMatchBruteForce` | random lights: no tile misses one that reaches it |
| `RhiGpu*.GpuSceneTest.LocalLightsForwardMatchesDeferred`, `.LocalLightFalloffAndCone` | both paths draw the same; brightness falls with distance, ends at the range and at the cone's edge |
| `Renderer.ShadowAtlas.*` | squares never overlap; unchanged lights keep theirs; too many lights: smaller maps first, then the least important go without |
| `RhiGpu*.GpuSceneTest.SpotLightCastsAShadow`, `.PointLightShadowsEveryDirection` | dark behind a box and lit beside it, forward and deferred; all six faces |
| `RhiGpu*.GpuSceneTest.LocalShadowsAreCached` | maps drawn again only for a changed light or a caster in reach |
| `RhiGpu*.GpuSceneTest.PenumbraWidensWithDistance` | softer farther from the caster, for a lamp and the sun; sharp without a size |
| `RhiGpu*.RayQueryTest.*` | structures are built and rays hit what they should, opaque and cut out |
| `RhiGpu*.RayShadowTest.*` | the sun's and lamps' shadows, a moving caster with no trail, cut-out and blended surfaces, a soft edge for a large sun, the same picture as the maps where rays can't be used, nothing rebuilt in a still scene |
| `RhiGpu*.GpuSceneTest.MotionVectorsFollowTheInstance` | motion vectors match the projection |
| `Renderer.AutoExposure.*`, `EditorGpu.EditorRendererTest.AutomaticExposureAdapts` | the average without extremes, limits, the same speed at any frame rate; dim and bright scenes end up alike, 2D scenes untouched |
| `Assets.GltfImporterTest.ImportsLights`, `Assets.SceneFileTest.LightsAndAutomaticExposure`, `.OldLightsCastNoShadowsAndTheSunStaysSharp`, `.OlderScenesKeepShadowMaps` | files, old ones too |
| `Editor.LightIcons.*`, `Editor.EntityIconsTest.LightCommands` | icons, `light.create` with undo |
| `Scripting.LuaScriptTest.ChangesLights`, `Scripting.CSharpScriptTest.ChangesLights` | scripts |

## References

- Michal Drobot, [Improved Culling for Tiled and Clustered Rendering](https://advances.realtimerendering.com/s2017/index.html) (SIGGRAPH 2017): masks per tile with depth bins.
- Brian Karis, [Real Shading in Unreal Engine 4](https://blog.selfshadow.com/publications/s2013-shading-course/) (SIGGRAPH 2013): the falloff window.
- Randima Fernando, [Percentage-Closer Soft Shadows](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf) (NVIDIA, 2005).
- AMD, [FidelityFX Denoiser](https://gpuopen.com/fidelityfx-denoiser/).
- Microsoft, [DirectX Raytracing: inline raytracing](https://microsoft.github.io/DirectX-Specs/d3d/Raytracing.html#inline-raytracing); Khronos, [Ray tracing in Vulkan](https://www.khronos.org/blog/ray-tracing-in-vulkan).
- Krzysztof Narkowicz, [Automatic Exposure](https://knarkowicz.wordpress.com/2016/01/09/automatic-exposure/): histograms and adaptation.
