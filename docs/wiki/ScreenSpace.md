# Ambient occlusion and screen reflections

Two effects worked out from the picture itself, for 3D scenes: **ambient occlusion** darkens corners, creases and the ground where things stand on it, and **screen reflections** let polished surfaces mirror what's around them, not only the sky. Both are off by default, so existing scenes look as they did.

- [Using it](#using-it)
- [How ambient occlusion works](#how-ambient-occlusion-works)
- [How reflections work](#how-reflections-work)
- [Cost](#cost), [Limits](#limits), [Tests](#tests)

## Using it

**Scene settings → Environment** (saved with the scene; over MCP: `scene.setSetting`):

| Setting | Default | What it does |
|---|---|---|
| `ambientOcclusion` | off | corners, creases and contacts get less of the light from all around |
| `occlusionRadius` | 1 m | how far away something may be to darken a surface |
| `occlusionStrength` | 1 | 1 is realistic, more is darker, 0 none |
| `screenReflections` | off | polished surfaces reflect what's in the picture |
| `reflectionRoughness` | 0.5 | the roughness from which surfaces don't; they fade out from 60 % of it. Lower is cheaper |

They work in the editor, in exported games and in Meow2Renderer (**AMBIENT OCCLUSION** and **SCREEN REFLECTIONS** in its lighting settings), on Vulkan and D3D12, with [deferred shading](Rendering.md#deferred-shading) only: forward shading and 2D scenes ignore them.

Lamps and the sun aren't dimmed by ambient occlusion: they have [shadows](Lights.md#shadows). So a scene lit mostly by the sun changes less than one lit by the sky, and [bounced light](BouncedLight.md) and occlusion go well together: probes are metres apart and miss the small creases that occlusion finds.

To look at the results alone, capture a frame (F9) and open the passes **Smooth occlusion** and **Reflections**. The debug views draw forward, so they show neither.

In C++:

```cpp
#include <Meow2/Graphics/Renderer/GpuScene.h>

scene.setScreenSpace(Renderer::screenSpaceSettings(environment)); // or a ScreenSpaceSettings{…}
```

`GpuSceneDesc::screenSpaceShader` names `shaders/ScreenSpace.hlsl`; without it there are no effects.

## How ambient occlusion works

Light from the sky reaches a point from the whole half-sphere above it. In a corner, part of that is blocked. How much is what ambient occlusion measures, and the depth of the picture is enough to estimate it.

We use **ground-truth ambient occlusion** (GTAO, Jimenez et al. 2016), written from the paper. Around each pixel, the half-sphere is cut into slices through the direction to the eye. In each slice we walk along the depth buffer to both sides and remember the highest **horizon**: the angle below which something is in the way. What lies between the two horizons is open, and the integral of the cosine over it has an exact formula. So the result is what a ray tracer would find, as far as the depth buffer knows the scene.

| Pass | Size | What it does |
|---|---|---|
| **Ambient occlusion** | half | 2 slices, 4 samples to each side per pixel. The slices turn from pixel to pixel in a 4 × 4 pattern |
| **Smooth occlusion** | full | averages the 4 × 4 half-size pixels around each pixel, which hold every turn once, so the pattern cancels out; only those on the pixel's own surface count, so nothing leaks over edges |

- Something farther than the radius doesn't count, and its weight fades out before that, so nothing pops.
- Close up, a metre would cover the whole screen; the radius is then cut to a fifth of the picture's height, which keeps the samples close together.
- With [temporal anti-aliasing or FSR](Upscaling.md) on, the pattern also turns every frame and is averaged over time. Without them it stands still, since it would flicker.

**In the lighting** (`lightSurface()` in `Lighting.hlsli`) it dims only the light from all around. Three details make that look right:

- White corners aren't as dark as grey ones, because light bounces between their walls. A fit from the same paper gives that light back, in the surface's colour.
- A mirror looks in one direction, so it loses less than a rough surface (Lagarde and de Rousiers 2014).
- What reflections found on screen isn't dimmed: it's what is really there.

## How reflections work

A mirror ray is followed over the depth buffer until it goes behind something. What it hits is read from **the last frame's lit picture**, because this frame's isn't lit yet.

| Pass | What it does |
|---|---|
| **Nearest depth** | a pyramid of the depth, each level half as large, holding the depth nearest to the camera |
| **Reflections** | one ray per polished pixel; writes the light it found, how sure it is, and how far to blur it, then smaller levels of all that |
| **Blur reflections** | blurs what the rays found, as far as each surface's roughness spreads it |
| **Keep picture** | after the sky, before blended surfaces: copies the lit picture for the next frame, without its exposure, with ever blurrier smaller levels |

- **Skipping empty space.** While the ray is in front of the nearest depth of a 32 × 32 block, it can't hit anything in it, so it crosses the block in one step. Near a surface it goes down to single pixels. Most rays need a few dozen steps for the whole screen.
- **Where the hit was before.** The camera or the object may have moved since the last frame. The G-buffer's motion vectors say from where, so reflections don't trail behind.
- **Rough surfaces** blur what they reflect, more with distance, so what touches the floor is sharp there and its far end is soft. The ray stays a single one, and the **finished reflection** is blurred, so outlines soften together with what's inside them. Each pixel gathers 32 samples from a disc as wide as its own blur; a sample counts only within its own width too (but at least a quarter of the disc, or too few samples would be left and show as streaks), so a far, blurry reflection hardly smears over a near, sharp one. Samples on another surface, or where the surface has turned, don't count. On bumpy and curved surfaces few would be left, so there the ray reads a blurrier level of the kept picture instead. The usual alternative is several random rays and a denoiser: closer to the truth, but noisy, slower, and it needs a history of its own. Ours has no noise and works without temporal anti-aliasing.
- **How thick is it?** The depth buffer knows only fronts. A ray that passes more than 30 cm behind one is taken to go on behind the object rather than to hit it.
- **When nothing is found**, or it isn't certain (the edge of the picture, the back of something, a surface near the roughness limit), the reflection blends into what it was without the setting: the sky, or the [bounced light](BouncedLight.md).
- **Clear coats** ([coatings](Rendering.md#coatings-clear-coat-sheen-and-reflection-strength)) are what mirrors on car paint, not the paint. The G-buffer's unused alpha channels hold the coat's normal and roughness, so the ray is the coat's, and the Coated pass reads the result. The layer under it keeps the sky.

## Key types

| Type | Role |
|---|---|
| `ScreenSpaceSettings`, `screenSpaceSettings()` | What to work out; from a scene's Environment, with nonsense brought into range |
| `GpuScene::setScreenSpace()`, `screenReflectionsSupported()` | Turns them on; whether the GPU can (its shaders must read storage textures) |
| `ScreenSpaceConstants` (`Meow2Shared.hlsli`) | What the passes read |
| `DeferredInputs::occlusion`, `reflections` | Where lighting finds the results; 0 when off |

The textures are made when a setting is first on, at the scene's render size, and given back when it's off.

## Cost

GPU time on an RTX 4080 at 3840 × 2160 (Vulkan, RelWithDebInfo), as the [performance overlay](PerformanceOverlay.md) shows it, so single readings, not averages:

| Pass | A few boxes on polished floors | A night level, wet ground |
|---|---|---|
| Ambient occlusion | 0.8 ms | 0.6 ms |
| Smooth occlusion | 0.5 ms | not among the largest shown |
| Reflections | 1.1 ms | 2.0 ms |
| Keep picture | 0.5 ms | not among the largest shown |

Those were measured before the blur of the finished reflection was added. With the shiny floor filling most of the picture, a costly case, one reading while the GPU was nearly free gave 2.3 ms for Reflections (now with its smaller levels) and 2.9 ms for **Blur reflections**, beside 0.9 ms for ambient occlusion. Mirrors and matte surfaces skip the blur.

The whole frame of the first went from 9.8 to 11.5 ms. In Sponza, where much is close to the camera, ambient occlusion took 1.7 ms and smoothing 1.0 ms, and with both effects the frame went from 14.8 to about 18 ms. At 1080p there are a quarter of the pixels, so expect roughly a quarter of the time. Reflections cost only where surfaces are polished enough; a lower `reflectionRoughness` leaves more out. [Upscaling](Upscaling.md) makes both cheaper, since they work at the render size.

## Limits

- Only what's in the picture is known. Reflections of things off screen, or hidden behind others, come from the sky and the bounced light instead, and fade in and out at the edges as the camera turns. Tracing real rays would fix that; it's a possible later step.
- Blended (see-through) surfaces neither show up in reflections nor have any.
- The first frame, and the first after a resize, has no reflections.
- On curved and bumpy rough surfaces, what's reflected is blurred inside but keeps a crisp outline, because one ray either hits or misses, and there are no neighbours on the same plane to blur with.
- Where a ray passes just behind an object, what's there isn't in the picture, so a hairline of sky can show beside a reflected edge.
- Thin things look 30 cm thick to a ray, so a pole can leave a wide reflection.
- Reflections in reflections come one frame later each, which nobody sees.

## Tests

| Test | What it checks |
|---|---|
| `RhiGpu*.GpuSceneTest.OcclusionDarkensCorners` | the ground beside a box is darker, open ground isn't, strength works, no pattern is left |
| `RhiGpu*.GpuSceneTest.ReflectionsShowTheScene` | a polished floor mirrors a glowing box from the second frame on, a rough one doesn't; again after a resize |
| `RhiGpu*.GpuSceneTest.RoughReflectionsHaveSoftOutlines` | on a slightly rough floor, a reflection's outline is soft far from the floor and sharp where the box stands, and the wall behind doesn't show inside it |
| `RhiGpu*.GpuSceneTest.CoatsReflectTheScene` | a clear coat over rough black mirrors it too |
| `RhiGpu*.GpuSceneTest.ScreenSpaceOffChangesNothing` | off: the same picture to the bit, and no passes; forward ignores the settings |
| `RhiGpu*.GpuSceneTest.ScreenSpaceSettingsAreSane` | values out of range, 2D scenes |
| `Assets.SceneFileTest.OlderScenesHaveNoScreenSpaceEffects` | scenes saved before look as they did |

## Further reading

- Jimenez, Wu, Pesce, Jarabo: [Practical Realtime Strategies for Accurate Indirect Occlusion](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf) (2016)
- Yasin Uludag: *Hi-Z Screen-Space Cone-Traced Reflections*, GPU Pro 5 (2014)
- Lagarde, de Rousiers: [Moving Frostbite to Physically Based Rendering](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf) (2014)
