# Bounced light in 3D scenes

Light doesn't stop where it lands. Sun through a window lights the whole room, a red wall reddens the floor beside it, and a glowing sign lights the street. With bounced light off, a surface the sun or a lamp doesn't reach gets the light of the whole open sky, also in a cellar.

2D scenes have their own method behind the same setting: see [2D lighting](Lights2D.md#bounced-light).

## Using it

Scene settings (for agents, the scene's `Environment`):

| Field | Default | What it does |
|---|---|---|
| `bouncedLight` | off | On, light bounces, glowing materials light what's around them, and the sky lights only what it can be seen from |
| `bounceIntensity` | 1 | Multiplies what surfaces pass on and glow with. 1 is realistic; 0 leaves only the sky |
| `bounceQuality` | medium | `low`, `medium` or `high`: more GPU time for steadier light (see [Quality](#quality)) |

- **It needs a GPU with ray tracing.** On others nothing changes: the open sky lights everything, as before.
- **Interiors get darker,** because the sky no longer shines through their walls. Automatic exposure, a window or a lamp brings the picture back.
- **Light follows changes.** When an object moves, comes or goes, or a lamp, the sun, the sky or a material changes, the probes around it take in new light quickly for a while: the bounced part follows within a few frames, and settles over about half a second. Direct light and its shadows change at once.
- **Everything takes part:** static and moving objects, the sun, point and spot lights (the 32 that matter most around the camera), emissive materials with their textures. See-through surfaces receive bounced light but don't pass any on.
- **Give walls some thickness.** Walls of 5 cm keep light out; a single sheet of triangles seen from behind can't be told from the inside of something solid, unless its material is double-sided.

The Debug dock (and Meow2Renderer's debug views) has two views for it: **Bounced light** shows that light alone, and **Light probes** also shows the probes, as balls with the light that reaches them. Red dots are probes inside something solid, which aren't used.

The `GlobalIllumination` scene in the test project is a room with a window and coloured walls.

## How it works

`GpuSceneProbes.cpp`, `shaders/Probes.hlsl` and `shaders/Probes.hlsli`. The method is *dynamic diffuse global illumination* (DDGI, Majercik et al. 2019).

Working out bounced light exactly means following rays from every pixel in every direction, many times over. But diffuse bounced light changes slowly from place to place, so it can be worked out at few points and blended between them. Those points are the **probes**.

### The grids

Probes stand on four grids around the camera, 24 × 12 × 24 each, 0.75, 1.5, 3 and 6 m apart. The finest covers a room in detail, the coarsest 140 m. When the camera moves, a grid moves by whole cells: probes stay where they are in the world, and only those at its edge are new.

### Each frame

The finest grid and one of the other three are updated:

1. **Trace** (`csTrace`): every probe sends 64, 128 or 256 rays (the quality), spread evenly over the sphere and moved a little every update (below). Where a ray hits, the light leaving that surface is worked out: the sun and one lamp picked at random (the brighter, the likelier), each with a shadow ray, the surface's glow, and the light it gets from the probes themselves. That last part is the trick that makes light bounce without end: each update adds one bounce to what the previous one found. A ray that hits nothing brings the sky's light.
2. **Blend** (`csBlendLight`, `csBlendDistance`): each probe has a small square picture of the sphere around it (6 × 6 texels of light, 14 × 14 of distance, with a border for filtering). The rays are mixed into it, 2 % new and 98 % old (1.2 % at High), so noise averages out over time. A new probe takes all of its first update, half of its second, and so on, until it reaches that share.
3. **Update** (`csUpdate`): a probe that sees mostly the backs of triangles is inside something. It's moved out through the nearest side if that's close, or else not used. One that's very close to a surface is moved away a little.

### Steady light that still follows changes

A probe's rays are a sample: a different set every update finds a little more or less of a small lamp, a patch of sunlight or a glowing object. Mixed in with too large a share, that difference shows on walls as slowly crawling blotches. Three things keep the light still:

- **Rays that fill each other's gaps.** Each update's rays are a Fibonacci spiral shifted along itself and turned about its axis by steps of two irrational numbers (the *R2* low-discrepancy sequence). Successive updates fill the gaps left by earlier ones, so the average over many updates is about 30 % less noisy than with a random turn each time, at no cost. Each probe keeps its own fixed rotation too, so neighbours don't send rays the same ways.
- **A small share for new rays**, 2 %: noise shrinks with the square root of the share.
- **More rays**, the quality: noise shrinks with the square root of the rays, and the cost grows with them.

A small share alone would make the light slow: after a lamp switches off it would take a few hundred frames to fade, and longer in a bright closed room, where light goes one bounce further with every update. So the engine tells the probes where something changed. `GpuScene` keeps a list of boxes: the old and new bounds of an instance that moved, came or went, the reach of a lamp that changed (matched by its key), and everywhere when the sun, the sky, a material or something glowing changes (glowing things light far). Each grid takes the boxes at its next update; its probes in or near a box take in new light at up to half for the next 32 updates (16 for an instance), less every update. Away from changes, the light stays as steady as the share makes it.

An earlier version watched each texel for changes larger than noise and then took in new light quickly. It worked on large changes, but with 64 rays the noise of a small glowing object kept setting it off: the room settled 14 % too bright. Telling the probes where things changed costs nothing and adds no bias.

### Quality

| Quality | Rays | New share | Flicker (hardest case) | GPU time (open yard) | Memory per viewport |
|---|---|---|---|---|---|
| Low | 64 | 2 % | 1.5 % | +0.9 ms | 51 MB |
| Medium | 128 | 2 % | 1.1 % | +1.4 ms | 58 MB |
| High | 256 | 1.2 % | 0.7 % | +2.4 ms | 72 MB |

Measured on an RTX 4080 in RelWithDebInfo on Vulkan, with another game open. *Flicker* is how much a pixel's light changes from frame to frame, as a fraction of it, in a closed room lit only by a small glowing box: the hardest case, since few rays find the box. A room lit by sun through a window flickers about a quarter as much. With the old settings (64 random rays, 5 %) it was 3.3 %. After a change, half of the new light is there within 10 frames at every quality.

Probes with no surface near enough to light it are traced only every eighth update: in open scenes that saves about 40 %.

### On screen

Lighting blends the eight probes around each pixel (`probeLight`), in deferred, forward and see-through shading alike. Their light replaces the sky's diffuse light. Reflections keep the sky's picture on smooth surfaces, dimmed by how little of it can be seen, and use the probes' light on rough ones.

### Keeping light inside its room

Blending between points leaks: a probe outside a wall is as near as one inside. Seven things stop that:

- **Distances.** Each probe knows how far it sees in every direction, as a mean and a mean square. A pixel farther away than that is probably behind a wall, and the chance that it isn't follows from the spread (Chebyshev's inequality, as in variance shadow maps).
- **Behind the surface, nothing counts.** A probe behind the plane of the surface being lit has that surface in between.
- **The nearest plane.** The distances are too coarse beside a thin wall: one texel takes in both the wall's edge and what's far behind it. So each probe also keeps the exact plane of the surface nearest to it (up to seven extra rays, to find the nearest point exactly and its normal), and how many rays around it are stopped by it too, which tells a wall from a post. It can't light a point past that plane. Diagonally outside a building's edge, the plane goes through the edge.
- **Inside solids, nothing counts.** Probes in walls are left out, and so are rays that hit a surface from behind.
- **Looked up slightly off the surface,** towards the viewer, so a wall doesn't hide itself.
- **Blended as square roots.** Outdoors is a hundred times brighter than a room, so one percent of a probe outside would show. Between square roots it hardly does.
- **When in doubt, dark.** If nearly every probe around is hidden, what's left over comes from the wrong side of a wall. Blending would scale it up to full strength; here it fades out. The same goes for rays that hit a place no probe knows yet: counted as sky, that light would bounce around a closed room for seconds.

### Why this way

- **Why probes and not rays per pixel?** Per-pixel rays give sharper contact detail, but need a strong denoiser and cost more the larger the picture is. Probes cost the same at any resolution, have no grain, and also light see-through surfaces.
- **Why not baked lightmaps?** They're the cheapest to draw, but need minutes of baking and can't follow a door, a lamp or the time of day.
- **Why our own and not NVIDIA's RTXGI?** It's a library with its own resources and licence for what's a few hundred lines of shader here, and ours shares the lighting code and the ray scene of the [ray-traced shadows](Lights.md#ray-traced-shadows-one-ray-then-a-denoiser).
- **Why the same lighting for hits and pixels?** The sun, sky and lamp functions are shared, so a probe can't disagree with the picture about how bright something is.

### Main types

| Type | What it is |
|---|---|
| `GpuScene::setBouncedLight()`, `bouncedLightSupported()` | On or off with its strength; whether this GPU can |
| `GpuSceneDesc::probeShader` | `shaders/Probes.hlsl` |
| `ProbeConstants`, `ProbeCascade`, `ProbeState` (`Meow2Shared.hlsli`) | A view's grids; one of them; where a probe is and whether it's used |
| `RhiAdapterInfo::storageReads` | Whether shaders can read the textures they write, which blending needs |

## Cost

See [Quality](#quality): **about 0.9 to 2.4 ms a frame**. The number of probes is fixed and the rays are set by the quality, so the picture's size only changes the small part that reads them; a scene with many more triangles makes each ray slower.

Memory: **51 to 72 MB** of GPU memory per viewport (28 MB distances, 14 MB light, 7 to 28 MB the rays of one frame, and the probes' records), made when the setting is first on and given back when it's turned off.

## Limits

- Detail finer than the probes' distance is lost: there's no dark crease under a small object. Ambient occlusion would add it.
- Reflections of nearby things stay missing on smooth surfaces; that needs traced reflections.
- Open ground comes out slightly brighter than without probes (about 5 % in the final picture): a probe's 6 × 6 picture of the light blurs a little of the sunlit ground into what comes from above.
- Single-sided walls, and lamps past the 32 most important.

## Tests

| Test | What it checks |
|---|---|
| `RhiGpu*.BouncedLightTest.ClosedRoomIsDark`, `.ThinWallKeepsLightOut` | no sky and no sun inside closed rooms, with walls of 50, 20 and 5 cm, in corners too, at five places between the probes |
| `RhiGpu*.BouncedLightTest.RedWallTintsTheFloor`, `.GlowingMaterialLightsItsSurroundings`, `.SunThroughAnOpening`, `.LampBounces` | where bounced light comes from |
| `RhiGpu*.BouncedLightTest.OpenGroundMatchesTheSky` | open ground looks as it does without probes |
| `RhiGpu*.BouncedLightTest.SettledLightStaysStill` | flicker below 2.5 % (Low) and 1.8 % (Medium, High) in the hardest case |
| `RhiGpu*.BouncedLightTest.FollowsChangesQuickly` | a glowing box taken out of a room stops lighting it within 20 frames, and lights it again as fast when put back; a removed instance leaves the ray scene |
| `SceneFileTest.OlderScenesGetMediumBounceQuality` | older scene files get the default quality |
| `RhiGpu*.BouncedLightTest.ForwardMatchesDeferred`, `.CameraMovesKeepTheLight`, `.StrengthScalesTheBounce`, `.OffAddsNoPasses` | both shading paths, a moving camera, the strength, nothing left when off |
| `Editor.DebugDockTest.OffersSpriteViewsIn2DScenes` | which debug views each kind of scene offers |

## References

- Zander Majercik et al., [Dynamic Diffuse Global Illumination with Ray-Traced Irradiance Fields](https://jcgt.org/published/0008/02/01/) (JCGT, 2019).
- Zander Majercik et al., [Scaling Probe-Based Real-Time Dynamic Global Illumination for Production](https://jcgt.org/published/0010/02/01/) (JCGT, 2021): moving probes out of walls, several grids.
- William Donnelly and Andrew Lauritzen, [Variance Shadow Maps](https://dl.acm.org/doi/10.1145/1111411.1111440) (2006): the inequality behind the visibility test.
