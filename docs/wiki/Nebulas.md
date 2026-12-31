# Nebulas: clouds to fly through, with lightning

A `Nebula` is a cloud with depth. It can be seen from outside, flown into and looked out of. Suns, lamps, engines and explosions light it from within, and it can hold a thunderstorm that strikes ships. The painted nebulas of a [space sky](Sky.md) are only a backdrop; these are places in the scene. They work in 3D scenes.

## Making one

- **In the editor:** Edit → Create nebula → Nebula, Lightning storm, Glowing red nebula, Dark dust cloud or Cloud bank. Each is one entity with a `Nebula` component, to change in the Inspector. Its cloud icon selects it, and a selected one shows its outline.
- **Over MCP:** `nebula.create {kind, name, parent}` with `nebula`, `storm`, `ember`, `dust` or `bank`, then `component.setField`.
- **What lightning may hit:** add a `LightningTarget` to the ship. Without one, nothing is struck by chance.

| Field | What it does |
|---|---|
| `shape`, `size` | An ellipsoid or a box, from end to end in metres. The entity turns and scales it. Boxes fit side by side |
| `visibility` | How far one sees through the thickest parts: smaller is thicker |
| `coverage`, `softness` | How much of the outline is filled, and how far in it thins out |
| `puffSize`, `detail`, `seed` | The size of the billows, how torn their edges are, and another cloud with the same settings |
| `drift` | How fast the billows move through it |
| `color`, `colorDeep` | The colour of light passing through thin and thick parts |
| `glow`, `glowStrength` | Its own light |
| `sunlight`, `anisotropy` | How brightly suns light it, and whether it's brighter when looking towards them |
| `lightning` | A storm inside: `flashesPerMinute`, `strikesPerMinute`, `strikeStrength`, `lightningLength`, `lightningColor`, `lightningBrightness` |

## Lightning and scripts

Streaks flash at random places inside and light the cloud and the ships around them. A strike is a streak that ends in a target. `strikesPerMinute` is how often a target in the thickest part is hit on average; where the cloud is thin it's hit less, and outside never. So staying in is a gamble, not a timer.

The engine draws the strike and tells the ship's scripts. What it does is up to the game:

```lua
function Ship:onLightning(point, strength, nebula)
    self.health = self.health - 25 * strength
    camera.shake(0.8)
    input.rumble(1, 1, 0.4)
end
```

| Function | What it gives |
|---|---|
| `onLightning(point, strength, nebula)` | Called on the scripts of what was hit, before `onUpdate`. `nebula` is the entity the lightning came from |
| `nebula.density(point)` | How thick the cloud is there, 0 (none) to 1 |
| `nebula.visibility(from, to)` | How much of the view between two points is left, 1 (clear) to 0 (hidden) |
| `nebula.strike(entity)` | Strikes it on the next frame, whatever the chances, also without a `LightningTarget`. False if it isn't inside a nebula |

C# has `OnLightning`, `Nebula.Density`, `Nebula.Visibility` and `Nebula.Strike`. A missile that loses its target in a cloud is one line:

```lua
if nebula.visibility(self.entity:position(), target:position()) < 0.2 then self.target = nil end
```

These run on the CPU from the same noise as the picture, so what a script calls hidden looks hidden.

## How it works

```
Nebula ──► NebulaScene (CPU) ──► volumes, streaks, flashes, strikes
                                  │
             csLight    how much of each sun reaches the inside: a 32³ part of a 3D texture per nebula
             csMarch    walks along the view through the clouds, for a picture of about 540 lines
             csAverage  mixes it with the last frames' pictures
             psNebula   puts it over the scene, along the edges of what's in front
```

- **The cloud** is a formula, not data: an outline, filled with noise from one 3D texture that repeats. That's why it can be of any size, and why the CPU can work out the same density.
- **Ray marching.** Light from behind is lost along the way and light from the cloud is added. The sum has no exact formula for an uneven cloud, so it's added up in steps, at most 64, longer farther away.
- **Why it's fast.** The steps are spread by a different amount in each pixel and frame, and the average over frames hides that. The picture has at most about 540 lines whatever the window's size. How far sunlight reaches is looked up rather than walked for every step, and an eighth of it is renewed each frame.
- **What's in front.** The coarse picture takes the nearest and the farthest depth of its pixels in a checkerboard, and the last pass picks the coarse pixels whose depth fits. So a ship's edge stays sharp.
- **Glass, blended surfaces and effects** are drawn after the cloud, so they look up how much of it lies before them (`NebulaSeen.hlsli`) and dim themselves.

A view draws the 8 nearest nebulas, lit by up to 4 suns and the 16 strongest lamps.

## Speed

On an RTX 4080 at 3840 × 2160 (Vulkan, RelWithDebInfo), read off the [performance overlay](PerformanceOverlay.md) in the test scene with four nebulas; single readings, not averages:

| Camera | Walking through the clouds | Lighting them |
|---|---|---|
| Inside the storm | 0.5 ms | 0.4 ms |
| At its edge, the cloud filling the view | 0.9 ms | under 0.2 ms |

Averaging and drawing over the scene come on top, each less than the smallest pass the overlay lists. So a nebula is about 1 to 1.5 ms of a frame, inside or out, and nothing when none is in view.

## Limits

- Ships cast no shadows inside a cloud, and a cloud casts none on what's outside.
- Clouds aren't in reflections, and bounced light doesn't see them.
- Thunder is the game's: play a sound from `onLightning`.
- Drawn in the editor and in games, not in Meow2Renderer.

## Tests

| Test | Checks |
|---|---|
| `Effects.NebulaField.*` | nothing outside, turns and sizes, hiding, bad numbers |
| `Effects.NebulaSceneTest.*` | streaks, flashes, how often targets are hit, strikes on demand |
| `RhiGpu.NebulaTest.*`, `RhiGpuD3D12.NebulaTest.*` | covers what's behind only, cloud all round from inside, the picture agrees with the CPU, flashes light it, see-through surfaces, a new device |
| `RhiGpu.RhiDrawTest.*3D*` | copying, writing and sampling 3D textures |
| `Scripting.*NebulaTest.*` | `onLightning` and the queries in Lua and C# |
| `Editor.NebulaCommandsTest.*` | `nebula.create` with undo, saving, the icon |
