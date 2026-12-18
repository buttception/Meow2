# Lights and automatic exposure

Point and spot lights on entities, as many as a scene needs (up to 1024 in view), and an exposure that follows how bright the picture is. The sun and the sky aren't lights here: they belong to the scene ([Scene settings](Editor.md#scene-settings)).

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

- **In the viewport** a light has an icon, filled while it's on; click it to select. Selected, a point light shows its range and a spot its cone.
- **Keep the range as small as looks right.** The cost of a light is the pixels it reaches.
- **Over MCP:** `light.create {kind, name, parent}`, then `component.setField` on `Light`.
- **Scripts** change any field with `entity:set("Light", …)` ([Scripting](Scripting.md)): `self.entity:set("Light", "intensity", 4)`, `self.entity:set("Light", "enabled", false)`.
- **glTF files** with `KHR_lights_punctual` bring their point and spot lights along (directional ones are skipped: the scene has one sun). Candela are read as `intensity` one to one; a light without a range gets one that ends where its light has faded to 0.02, next to nothing.
- **Seeing the cost:** the Debug dock's Lights view colours each pixel by how many lights its tile has. The Stats dock counts the lights.

These lights don't cast shadows yet; that's the next step ([milestones](../../milestones.md), M14).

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

### Measuring brightness: a histogram

A compute pass (`AutoExposure.hlsl`) counts the scene's pixels in 256 bins by the logarithm of their luminance, after the scene and before the grid, sprites and gizmos. The CPU reads it back a few frames later (it never waits for the GPU) and takes the average of the pixels between the 50 % and 95 % brightest. The exposure that would put that at middle grey (0.18) is the target, and the current exposure moves towards it exponentially, in stops, so it's as fast at 30 as at 240 frames per second.

- **Why not a plain average?** One lamp or a black corner would pull it. A histogram lets the extremes be left out.
- **Why logarithmic?** Eyes judge ratios: 1 to 2 looks like the same step as 10 to 20.
- **Why adapt on the CPU?** The exposure is multiplied in while shading (it keeps the RGBA16F target in range), and sprites and the sky need the number too. One value on the CPU serves all of them, and a few frames' delay can't be seen next to adaptation that takes a second.

### Main types

| Type | What it is |
|---|---|
| `Scene::Light` | The component |
| `Renderer::gatherLights()` | Lights of a scene, as `LightDesc` |
| `Renderer::buildLightGrid()` | Culling, sorting and depth bins for one view |
| `GpuScene::setLights()`, `lightsInView()`, `lightsDropped()` | Draws with them |
| `Renderer::AutoExposure` | Histogram pass, readback and adaptation for one viewport |

## Tests

| Test | What it checks |
|---|---|
| `Renderer.LightGrid.*` | a spot's bounding sphere holds its cone; every light that reaches a depth is in its bin; the nearest 1024 are kept; gathering skips what's off |
| `RhiGpu*.GpuSceneTest.LightTilesMatchBruteForce` | random lights: no tile misses one that reaches it |
| `RhiGpu*.GpuSceneTest.LocalLightsForwardMatchesDeferred`, `.LocalLightFalloffAndCone` | both paths draw the same; brightness falls with distance, ends at the range and at the cone's edge |
| `Renderer.AutoExposure.*`, `EditorGpu.EditorRendererTest.AutomaticExposureAdapts` | the average without extremes, limits, the same speed at any frame rate; dim and bright scenes end up alike, 2D scenes untouched |
| `Assets.GltfImporterTest.ImportsLights`, `Scene.SceneFileTest.LightsAndAutomaticExposure` | files |
| `Editor.LightIcons.*`, `Editor.EntityIconsTest.LightCommands` | icons, `light.create` with undo |
| `Scripting.LuaScriptTest.ChangesLights`, `Scripting.CSharpScriptTest.ChangesLights` | scripts |

## References

- Michal Drobot, [Improved Culling for Tiled and Clustered Rendering](https://advances.realtimerendering.com/s2017/index.html) (SIGGRAPH 2017): masks per tile with depth bins.
- Brian Karis, [Real Shading in Unreal Engine 4](https://blog.selfshadow.com/publications/s2013-shading-course/) (SIGGRAPH 2013): the falloff window.
- Krzysztof Narkowicz, [Automatic Exposure](https://knarkowicz.wordpress.com/2016/01/09/automatic-exposure/): histograms and adaptation.
