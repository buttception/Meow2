# Fog and light shafts

Haze in the air of a 3D scene: it hides what's far away, lies low over the ground if asked to, takes the colour of the sun, the sky and the lamps, and shows their light as **beams** where shadows cut it. Off by default, so existing scenes look as they did.

- [Using it](#using-it)
- [How it works](#how-it-works)
- [Cost](#cost), [Limits](#limits), [Tests](#tests), [Reading](#reading)

## Using it

**Scene settings → Environment** (saved with the scene; over MCP: `scene.setSetting`):

| Setting | Default | What it does |
|---|---|---|
| `fog` | off | turns it on |
| `fogDensity` | 0.02 | how thick it is, per metre: 0.02 hides about two thirds of what's 50 m away |
| `fogColor` | white | how much of the light that hits it goes on; tints it, black makes it smoke that only hides |
| `fogGlow` | black | light of its own, for a nebula or toxic gas |
| `fogHeight` | 0 m | the height up to which it's that thick |
| `fogFalloff` | 0 | how fast it thins out above that, per metre; 0 fills the whole scene evenly, 0.2 leaves a third 5 m higher |
| `fogAnisotropy` | 0.5 | how much brighter it is when looking towards a light: 0 the same from everywhere, 0.9 a tight glow |
| `fogSky` | 1 | how much of it covers the empty sky; 0 keeps a clear sky (or stars) over a misty ground |
| `lightShafts` | on | lamps light the fog and shadows show in it. Off, it's lit evenly by the sun and the sky, and costs next to nothing |
| `fogDistance` | 64 m | how far away lamps and shadows show in it. Smaller is finer: use 20 for a room |

Every [Light](Lights.md) has a **`fogStrength`** (1): how brightly its own beam shows. 0 leaves the lamp out of the fog, 5 makes a searchlight.

Recipes:

- **Dusty hangar:** `fogDensity` 0.03, `fogDistance` 30, spot lights that cast shadows.
- **Morning mist:** `fogDensity` 0.1, `fogHeight` 0, `fogFalloff` 0.5, a low sun.
- **Nebula:** `fogGlow` a dark violet, `fogColor` a light one, `fogDensity` 0.01, `fogSky` 0.7.

It works in the editor, in exported games and in Meow2Renderer (**FOG** in its lighting settings), on Vulkan and D3D12, in deferred and forward shading. 2D scenes and the debug views have none.

In C++:

```cpp
#include <Meow2/Graphics/Renderer/GpuScene.h>

scene.setFog(Renderer::fogSettings(environment)); // or a FogSettings{…}
```

`GpuSceneDesc::fogShader` names `shaders/Fog.hlsl`; without it there's no fog.

## How it works

Fog does two things to the light from a surface on its way to the eye. It **takes some away**: of every metre's light, a share `e^(-density)` is left. And it **adds some**: light from the sun or a lamp hits the droplets and is scattered, partly towards the eye. How much depends on the direction: droplets send most light onwards, so fog glows around a lamp one looks into. The **phase function** describes that (Henyey and Greenstein's, with `fogAnisotropy`).

Shadows make it hard: whether light reaches a point in the air is different at every point along the line of sight. So the space in front of the camera is cut into cells, **froxels** (frustum voxels): about 192 × 108 across the picture and 64 slices deep, thin near the camera and thick far away.

| Pass | What it does |
|---|---|
| **Light the fog** (`csScatter`) | For each cell: how dense the fog is there, and the light it sends to the eye, from the sun (through its shadow maps), the lamps of that [tile](Lights.md) (through theirs) and the sky or [bounced light](BouncedLight.md) |
| **Sum up the fog** (`csIntegrate`) | Walks each column from the camera outwards and stores, per cell, the light so far and the share of what's behind that comes through. Any depth is then one lookup |
| **Fog** (`psFog`) | Over the picture, after the opaque surfaces and the sky: looks up each pixel's depth and blends |

- **Beyond the grid** (`fogDistance`) and without `lightShafts`, a formula takes over: the thickness of height fog along a line can be integrated exactly. It has no shadows, but goes on forever, and meets the grid without a seam where nothing is shadowed.
- **Averaging over frames.** A cell is big, and one sample in its middle would make the shafts step. Each frame samples another depth within the cell and is averaged with the last frames (about 20 count), looked up where the cell was in the last camera's view. It needs no noise in the picture.
- **Walls.** A cell can reach through a wall into the sun outside, which would show as stripes on the inside. So a cell near a surface samples no farther than what's seen there (the depth buffer says).
- **Blended surfaces and glass** are drawn after the fog pass, so they look the fog up themselves (`fogInFrontOf()` in `Fog.hlsli`). Glass fogs only its own light: the picture behind it is fogged already.
- **Screen reflections** use the picture from before the fog; otherwise a floor would reflect fog that isn't there.
- **No 3D textures:** the slices lie side by side in a flat texture, 8 by 8. The RHI had no 3D textures when this was written (it has now, for [nebulas](Nebulas.md)); mixing two slices by hand costs one extra lookup.

| Type | What it's for |
|---|---|
| `FogSettings`, `fogSettings()` | What to draw; from a scene's Environment, with nonsense brought into range |
| `FogConstants` (`Meow2Shared.hlsli`) | The view's fog for shaders; `FrameConstants::cameraPosition.w` says where it is |
| `shaders/Fog.hlsli` | Looking fog up: the grid, the formula |

The lamps' `fogStrength` sits in an array of its own after the depth bins in the light buffer, so the 80 bytes of `LightData` that every lit pixel reads didn't grow.

## Cost

The grid doesn't grow with the resolution: in the LightShafts test scene at 3840 × 2160 on an RTX 4080, about 1 ms a frame with light shafts (0.7 ms of it lighting the cells) and about 0.4 ms without. The grid's three textures take about 32 MB at 16:9 and are released when fog is off.

## Limits

- One fog per scene: no local clouds, wind or noise yet.
- Thin shadows (a grille's bars far away) are lost in the grid; bring `fogDistance` down for finer shafts.
- A light that jumps leaves a trace in the fog for a third of a second.
- [Ray-traced shadows](Lights.md#ray-traced-shadows) exist only on surfaces: the fog uses the shadow maps, so a lamp needs `castShadows` for shafts.
- Sprites in 3D scenes aren't fogged, and [bounced light](BouncedLight.md) and reflections of the sky don't know about it.

## Tests

`FogTest` and `FogSettingsTest` in `GpuSceneTests.cpp`, on both backends: far things fade, height fog lies low, a lamp's beam and its strength, a roof's shadow in the air, a closed room that stays dark, the grid against the formula (perspective and orthographic), blended surfaces and glass, the sky's share, a moving camera, and that off changes nothing. `SceneFileTest.OlderScenesHaveNoFog` covers older files.

## Reading

- Bart Wronski, *Volumetric fog: unified compute shader based solution to atmospheric scattering* (SIGGRAPH 2014)
- Sébastien Hillaire, *Physically based and unified volumetric rendering in Frostbite* (SIGGRAPH 2015)
- Inigo Quilez, [*Better fog*](https://iquilezles.org/articles/fog/) (the height fog formula)
