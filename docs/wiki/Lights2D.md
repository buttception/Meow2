# 2D lighting

Lamps, torches and shadows for sprites and tilemaps in [2D scenes](Scenes2D.md), normal maps that give flat art relief, and parts that glow. It uses the same `Light` component as 3D ([Lights](Lights.md)), and is off until you ask for it: sprites show as they were painted unless they're `lit`.

## Using it

1. **Tick `lit`** on a `SpriteRenderer` or `Tilemap` that light should fall on. Leave it off for painted skies, effects and anything that should always show as it is.
2. **Darken the scene:** Scene settings → `ambient` is the light that's everywhere. White (the default) changes nothing; a dark blue makes night.
3. **Add lights:** Edit → Create light → Point, Spot or Global light. A new one has shadows on and a brightness of 1, which is the sprite's own colour where the lamp hangs.

| `Light` field | In a 2D scene |
|---|---|
| `type` | `point`: a circle. `spot`: a cone in the plane along the light's **+Y** (its green arrow; new ones point down). `global`: lights everything alike, wherever it is |
| `color`, `intensity` | What the sprite's colour is multiplied with; 1 shows it as painted, above 1 brighter |
| `range` | World units it reaches, fading smoothly to nothing |
| `innerAngle`, `outerAngle` | Spot: degrees from its axis where full brightness ends and where the light ends; up to 180 (a full circle) |
| `castShadows` | Whether `Collider2D`s block it |
| `size` | The lamp's radius: the larger, the softer its shadows get away from what casts them; 0 is sharp |
| `limitLayers`, `firstLayer`, `lastLayer` | Light only these sorting layers (both included), e.g. a lamp in a room that leaves the background dark |

- **Over MCP:** `light.create {kind: "point" | "spot" | "global"}`, `component.setField` on `Light`, `SpriteRenderer` and `Tilemap`, `scene.setSetting` for `ambient` and bloom. **Scripts** change the same fields: `self.entity:set("Light", "intensity", 0.8 + 0.2 * math.random())` is a flickering torch.

### Shadows

Every `Collider2D` casts shadows from lights with `castShadows`: boxes, circles, capsules, polygons, chains and the outline of a tilemap's cells. There's nothing to set up; untick the collider's `blocksLight` for what light should pass (glass, a thin bush). Sensors never block light.

- **A wall shows its face.** What casts a shadow is lit itself, and the shadow starts at its far side. So bricks near a torch can be seen, and the room behind them is dark.
- **A light inside a collider ignores it:** a player can carry a torch within its own capsule.
- **Chains** that aren't loops have no inside; they cast from the line.

### Normal maps

`normalMap` on a lit sprite or tilemap says which way each pixel of the art faces, so a lamp brightens the sides turned to it. It's laid out like the texture (the same regions, frames or tiles), with **green up** as in glTF and Blender; import it as a normal map in the texture viewer. Flipped, mirrored and turned sprites are lit the right way round. A flat map changes nothing.

How far in front of the picture the lamp hangs decides how strong the relief is: move the light along −Z for softer, towards the plane for more; it's at least a quarter of its range away. Global and ambient light have no direction, so they don't show relief.

### Glow and bloom

`emission` above 0 adds a sprite's own colour on top of any light, so eyes, lava and windows show in the dark; `emissionMap` says which parts glow (and in what colour), laid out like the texture. It works on sprites that aren't lit, and in 3D scenes too.

Scene settings → `bloom` lets bright parts shine over what's around them, sprites and 3D scenes alike (the sun too):

| `Environment` field | Default | What it does |
|---|---|---|
| `bloom` | off | On, bright parts glow |
| `bloomIntensity` | 0.6 | How strong the glow is |
| `bloomThreshold` | 1 | How bright a colour must be to glow. 1: only what's brighter than plain white, so an `emission` of 2 glows and a white cloud doesn't. 0: everything, a soft dreamy picture |
| `bloomSpread` | 0.7 | How far it reaches: low is a tight halo, high a wide haze |

The grid, gizmos and the game UI don't glow. With automatic exposure the threshold applies to the exposed picture.

### Cost and limits

- Lights cost the pixels they reach. Up to 256 are drawn per view (the nearest to the middle; the log says when some are left out), and 64 of them with shadows.
- A light's shadow map is worked out on the CPU each frame from the colliders in its reach: keep `range` as small as looks right.
- Existing scenes look the same: sprites aren't `lit`, and bloom is off.

The `Lighting2D` scene in the test project shows all of it: torches, crystals and moonlight in a brick room.

**Finding out why it looks wrong:** the Debug dock's **Lighting only** shows the light without the art, **Normals** the normal maps, **Emission** what glows, **Lights per pixel** where lights overlap (what costs), and **Overdraw** how many sprites lie on top of each other ([Editor](Editor.md)).

## How it works

### Which lights reach a pixel: a grid in the plane

3D culling cuts the screen into tiles ([Lights](Lights.md#finding-the-lights-of-a-pixel-tiled-culling)). In 2D everything lies in one plane, so the grid lies there too: `buildLightGrid2D()` covers the lit sprites in view with at most 64 × 64 square cells, and gives each cell a bit per light whose circle touches it. A pixel finds its cell from its world position and goes through the set bits.

- **On the CPU**, because it's a circle against squares for a few dozen lights: microseconds, with no extra pass or barrier.
- **Not screen tiles:** a world grid is the same whatever the camera's projection, and needs no depth.
- **Sprites stay one draw call in their order.** A deferred 2D renderer draws all sprites' normals and colours to textures first and lights those; blended sprites then mix normals, and each sorting-layer mask needs a pass of its own. Lighting each sprite where it's drawn (Forward+) lets every one of them, see-through ones included, have its own layer and normals.

The falloff is `(1 − (distance / range)²)²` and not 1/distance²: lights are a painter's tool here, and real falloff has a blinding spot in the middle and a dull rest.

### Shadows in one dimension

In 3D a shadow map is a picture of what the light sees. In a plane the light sees a **circle**: for each direction only the distance to the nearest blocker matters. So a light's shadow map is a list of 1024 numbers (`shadowMap2D()`), filled by walking the edges of the colliders in reach. It's the 2D version of a depth buffer, exact along each direction, and building it costs edges × the directions they cover.

1. **What's stored is 1 / distance.** Along a straight wall it changes as a cosine of the angle, without the jumps distance itself has at a glancing view, so values between two directions can be interpolated.
2. **Only edges seen from inside count** for closed shapes: those are the far side, which is how a wall gets to show its face. It's the 2D version of drawing back faces into a shadow map, and it also removes self-shadowing speckles ("acne").
3. **Coarser copies** follow the 1024 numbers: 512, 256, … each the nearest of two. One look at the copy with 32 directions says that nothing is in the way for most pixels.
4. **Soft edges** are percentage-closer soft shadows as in 3D ([Lights](Lights.md#soft-edges-pcss)), in one dimension: find the average blocker near the pixel's direction; the lamp's radius × (1 / blocker − 1 / distance) is the half-width of the penumbra as an angle; average that part of the circle. With 16 looks on a line instead of 32 in a square, it's smooth without noise.

**Alternatives.** *Shadow volumes* (stretching each edge away from the light, as Unity's 2D lights do) need a stencil or mask texture per light and make soft edges from extra geometry per corner. *Distance fields* with ray marching give soft shadows cheaply but need the field rebuilt when anything moves, and round off corners. A circular map is small (8 KB), works with any number of lights in one draw, and its soft edges follow the lamp's size.

Occluders are kept by `LightOccluders2D` until a collider, its transform or its tilemap changes, and a tilemap's outline is the one physics uses, so a wall of 1000 tiles is a handful of edges.

### Bloom

A lens or an eye scatters a little of every bright point over its surroundings. A screen can't be bright enough to cause it, so the picture has to contain it. `Bloom` (`shaders/Bloom.hlsl`) follows Jorge Jimenez's *Next Generation Post Processing in Call of Duty: Advanced Warfare*:

1. **Halve** the HDR picture up to seven times with a 13-sample filter: five overlapping 2 × 2 boxes. A plain 2 × 2 halving makes small bright things blink as they move between blocks.
2. **The first halving** weights each box by 1 / (1 + brightness) (a *Karis average*), so one very bright pixel doesn't flash, and leaves out what's below the threshold, with a soft knee.
3. **Come back up:** each level is blurred with a 3 × 3 tent and mixed with the next larger one by `bloomSpread`. The sum of blurs at all sizes has a bright core and a long tail, as real glare does, and wide blurs cost almost nothing because they happen on tiny pictures.
4. **The tone map adds it** to the picture before its curve.

| Technique | Good | Bad |
|---|---|---|
| Bright pass + one Gaussian blur | Simple | Narrow or slow; flickers; one size of glow looks like fog |
| **Halvings with 13-tap and tent filters (used)** | Wide, stable, cheap | Round glows only |
| Dual Kawase | Fewer samples: good on phones | Slightly blocky, less stable |
| FFT convolution with a lens image | Real star and streak shapes | Expensive; for films and cutscenes |

## Main types

| Type | What it is |
|---|---|
| `Scene::Light`, `Scene::Environment` | The components' fields above |
| `Renderer::SpriteLighting` | Ambient light, lights and occluders of a scene; `GameWorld::spriteLighting()` |
| `Renderer::gatherLights2D()`, `buildLightGrid2D()`, `shadowMap2D()` | The lights of a scene; the grid and shadow maps of a view |
| `Game::LightOccluders2D` | Outlines of colliders, kept until they change |
| `Renderer::SpritePass` | Uploads both and draws (`shaders/Sprites.hlsl`, `shaders/Lights2D.hlsli`) |
| `Renderer::Bloom`, `ToneMapPass` | The glow, and adding it |

## Not yet

- Light that bounces (global illumination in 2D, by radiance cascades): planned next.
- `lit` sprites in 3D scenes: they show as they were painted.
- Lights shaped like a texture (cookies), and sprites that cast shadows by their outline without a collider.

## Tests

| Test | What it checks |
|---|---|
| `Renderer.Lights2D.*` | Each kind of light from a scene; the grid lists every light that reaches a cell and few others; a box's shadow from its far side, whichever way its points run; no gaps at corners; a light within a shape |
| `Game.LightOccluders2DTest.*` | Each collider's outline, scaled and mirrored; tilemaps with holes; built again only on change; nothing for 3D scenes |
| `RhiGpu*.SpritePassTest.Lit*` | Ambient, falloff, layers, spots, soft shadows that widen, normal maps when flipped, emission, on both backends |
| `RhiGpu*.BloomTest.*` | The glow is even and fades, respects the threshold, doesn't wrap round the edge or spread a broken pixel |
| `Assets.SceneFileTest.*` | The new fields round-trip; older scenes look the same |
| `Editor.EntityIconsTest.LightCommands`, `Editor.LightIcons.*` | Creating lights in a 2D scene, and their icons |
