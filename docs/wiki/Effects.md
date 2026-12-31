# Effects: particles, trails and beams

Explosions, sparks, engine exhaust, smoke, the ribbon behind a missile, lasers and electric arcs. Three components make them all, in 3D and 2D scenes:

| Component | What it draws |
|---|---|
| `ParticleEmitter` | Many small camera-facing pictures that start somewhere, move, change colour and size, and die |
| `Trail` | A ribbon where its entity has been |
| `Beam` | A line of light to a target, or straight ahead |

## Making one

- **In the editor:** Edit → Create effect → Particles, Explosion, Fire, Smoke, Sparks, Engine exhaust, Trail, Laser beam or Lightning arc. Each is ordinary entities with these components, to change in the Inspector. An explosion and a fire are several entities under one, so move, copy or delete the top one.
- **Preview:** effects run in the editor viewport while you edit. One that doesn't loop (an explosion) shows again and again while it's selected. A trail shows when its entity moves.
- **Icons:** a burst for emitters, a wave for trails, a ring with a line for beams; click one to select its entity. A selected emitter shows where its particles start and how they spread.
- **Over MCP:** `effect.create {kind, name, parent}`, then `component.setField`.

Emitters and beams point along their entity's **+Z** (its forward), or **+Y** in a 2D scene. For a ship's exhaust, put the entity at the engine, turned backwards.

## Explosions from scripts

Save the explosion as a [prefab](Prefabs.md) and spawn a copy where something blows up:

```lua
scene.spawn(self.explosion, { position = self.entity:position() })
```

`destroyWhenDone` on its top emitter (the ready-made explosion has it on) removes the copy, with everything under it, once **all** of it is over: the sparks landed and the smoke gone. It does nothing while editing.

These work on the entity and everything under it, so one call starts a whole explosion:

| Function | What it does |
|---|---|
| `entity:playEffect()` | Starts it from the beginning |
| `entity:stopEffect()` | Makes no more particles; those there live out their time. Beams go at once |
| `entity:isPlayingEffect()` | Whether anything of it is still made or seen |
| `entity:emitParticles(count)` | Makes this many particles now, playing or not: a puff per shot |

C# has the same as `PlayEffect`, `StopEffect`, `IsPlayingEffect` and `EmitParticles`. Everything else is a field: `entity:set("ParticleEmitter", "rate", 200)`.

Explosions and beams light no clouds by themselves; a point light on them does ([Nebulas](Nebulas.md)).

To shake the camera and slow time with the explosion, see [Game feel](GameFeel.md).

A **laser** only draws. The script finds what it hits and sets how far it reaches:

```lua
local hit = physics.raycast(from, direction, 100)
self.entity:set("Beam", "length", hit and hit.distance or 100)
```

## ParticleEmitter

- **How many:** `rate` per second, `ratePerMetre` moved (so a fast missile's smoke has no gaps) and `burst` at the start of each cycle of `duration`. `maxParticles` is the most alive at once; past it the oldest go first.
- **Where:** `shape` is `point`, `sphere`, `box` or `cone`, with `radius`, `boxSize` and `coneAngle`.
- **How they move:** `speedMin` to `speedMax`, `gravity` (below 0 they rise), `drag`, `turbulence` with `turbulenceSize`, and `inheritVelocity` for how much of the entity's movement they keep.
- **How they look:** size and colour from start to end, `brightness` (above 1 they glow in the [bloom](Lights2D.md)), `fadeIn`, `spin`, `stretch` (streaks along their movement), a `texture`, which may be a sheet of `columns` × `rows` frames played once over a life.
- **`worldSpace`:** on, particles stay behind when the entity moves on (smoke); off, they move with it (exhaust).
- **`blend`:** `additive` adds light (fire, sparks); `alpha` covers what's behind (smoke).
- **`cloudiness`:** breaks the soft dot of an emitter without a texture into wisps, for fire and smoke that need no picture files.
- **`softness`:** particles fade over this many metres where they go into something, instead of a hard edge.

`Trail` has `duration`, `minDistance`, widths and colours from the entity to its far end. `Beam` has `target` or `length`, and `jitter` with `jitterRate` for an electric arc. Every field is explained in `Meow2/Effects/EffectComponents.h`.

## How it works

```
components ──► EffectScene (CPU) ──► EffectFrame ──► EffectPass (GPU)
               how many are born,                    csParticles: makes and moves them, once a frame
               where trails and beams run            vsParticles, vsRibbon, psMain: drawn once per view
```

- **`Effects::EffectScene`** decides how many particles each emitter makes this frame and keeps the trails' points. It knows nothing of any single particle, so it costs the same for 10 particles as for 10 000.
- **The particles** live only on the GPU, 32 bytes each, in a ring per emitter. They're numbered in the order they were made, and the number gives a particle both its place in the ring and its random values. The longest life says which numbers may still be alive, so the CPU knows what to draw without asking the GPU.
- **`Renderer::EffectPass`** moves every emitter's particles in one compute pass a frame, whatever the number of views, then draws each emitter, trail and beam in one call, furthest first. Corners are built in the vertex shader, from no vertex buffer.
- **Depth** is read in the pixel shader rather than tested against, because soft edges need to know how far behind the scene is.
- A frame that takes long spreads the particles it makes over the time that passed and along the way the entity moved, so they don't come in clumps.

Effects are drawn after the scene and its sprites, before upscaling, bloom and the tone map, and not in the debug views.

## Limits

- Particles don't collide, cast shadows or take the scene's light: smoke in the dark needs a darker colour.
- Fog doesn't cover them, and glass drawn in front doesn't bend them.
- Emitters are sorted against each other, but the particles inside one aren't. It doesn't show with `additive`; with `alpha`, keep the opacity low.
- Drawn in the editor and in games, not in Meow2Renderer.

## Tests

| Test | Checks |
|---|---|
| `Effects.EffectSceneTest.*` | how many are born, bursts, stopping and restarting, trails, beams, the preview, bad numbers |
| `RhiGpu.EffectPassTest.*`, `RhiGpuD3D12.EffectPassTest.*` | on both backends: particles move and die, soft edges, wisps, ribbons, growing buffers |
| `Game.GameSessionTest.EffectsRemoveThemselves` | `destroyWhenDone`, and pausing |
| `Scripting.*EffectTest.ScriptsPlayEffects` | the script functions in Lua and C# |
| `Editor.EffectCommandsTest.*`, `Editor.EffectIcons.*` | `effect.create` with undo, the icons |
