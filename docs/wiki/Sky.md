# Sky: day, night and space

What surrounds a 3D scene: a planet's sky that turns from day to night, or open space with stars all the way round. It's made from numbers, not pictures, so it's sharp at every resolution and there are no files to load.

## Using it

**Scene settings → Environment** (saved with the scene). The **ready-made skies** at the top, *Day*, *Sunset*, *Night* and *Space*, set the sun, stars, moon and exposure in one undo step and leave fog, bloom and the rest alone. Over MCP: `scene.setSky {preset}`, then `scene.setSetting` for single values.

**Randomize stars**, below them, makes up a sky from a random number: *Everything* picks new places, amounts and colours that go together; *Keep my colours* only moves the stars and nebulas. The kind of sky, the sun and the moon stay. The number is `skySeed`: write one down and that sky comes back, on any machine. Over MCP: `scene.randomizeSky {seed, keepColors}`, which returns the seed it used.

Every colour has a **swatch**: click it to pick one from a dialog.

| Field | Does |
|---|---|
| `sky` | `planet`: air, a horizon and brown ground below it. `space`: none of those; stars above, below and all round, with the sun up too |
| `stars` | How bright the stars are; 0 none, 1 a clear night |
| `starDensity` | How many, 0 to 3 |
| `starTwinkle` | How much they flicker, 0 to 1. Never in space: only air makes stars flicker |
| `starTurn`, `starTurnSpeed` | Degrees the stars are turned, and turn by themselves per second (the real sky: 0.004) |
| `milkyWay` | How bright the Milky Way's band is |
| `nebula`, `nebulaColor`, `nebulaColor2`, `nebulaColor3` | Painted nebulas and their three colours; the third shows in fewer places. The same colour three times gives a one-coloured nebula |
| `starColor`, `starColor2`, `starColor3` | The stars' colours: most are close to the second, some lean to the first or the third |
| `skySeed` | Where the stars, nebulas and Milky Way are, 0 to 16777215 |
| `sunColor`, `sunIntensity` | The sun's light. In space the sun itself has this colour too; on a planet the air colours it |
| `sunSize` | Degrees across the sun, and how soft its shadows are. 0: the real sun's 0.53 with sharp shadows. Try 5 to 20 for a sun that's near |
| `sunGlow` | Space only: the halo around the sun, 0 none |
| `moon` | How brightly a full moon lights the scene, in the sun's units; 0 no moon |
| `moonElevation`, `moonAzimuth` | Where it stands, as the sun's |
| `moonPhase` | 0 and 1 new, 0.25 and 0.75 half, 0.5 full |
| `moonSize`, `moonColor` | Degrees across, and its light's colour |
| `moonByDay` | How brightly its pale face shows in a day sky: 1 as a real one, 0 only at night. It gives no light by day |

**Night comes by lowering the sun** (`sunElevation`): stars, moon and Milky Way fade in from the horizon to 10° below it. New scenes have them ready. Scenes saved before this have them off and look as they did.

The nebulas are a painted backdrop, infinitely far away. For clouds a ship flies through, see [Nebulas](Nebulas.md).

## Suns of every kind

The Environment's sun is infinitely far away, and there's one. For more, or for suns to fly to, use **stars**: entities with a `Star` component, in space or over a planet.

**Edit → Create star**, or `star.create {kind, name, parent}` over MCP:

| Kind | What it is |
|---|---|
| `yellowStar`, `orangeStar` | Suns like ours, and a little cooler |
| `redDwarf`, `whiteDwarf`, `brownDwarf` | Small ones: dim and restless, tiny and white-hot, barely glowing |
| `blueGiant`, `redGiant` | Large ones: hot and bright, cool and swollen |
| `neutronStar` | A dazzling point |
| `binary`, `trinary` | Two or three close together under one entity: turn it and they circle |
| `distantSuns` | Three, kilometres apart, each lighting what's near it |

Everything about them can be changed in the Inspector:

| `Star` field | Does |
|---|---|
| `color` | Of its surface and its light |
| `radius` | Metres. The larger it looks, the softer its shadows |
| `intensity` | How brightly it lights things, in `sunIntensity`'s units; 0: it only shows |
| `falloffDistance` | 0: it lights everything alike, however far, as a sun does. Otherwise it lights with its intensity at this many metres, a quarter at twice as many, and up to four times as much nearer |
| `glow` | Its halo |
| `activity` | 0 a smooth ball, 1 boiling with dark spots |
| `enabled` | Off: neither seen nor shining |

- **For stars alone**, set the Environment's `sunIntensity` to 0; its sun then neither shines nor shows in space.
- **For a system with suns far apart**, give each a `falloffDistance`. Flying from one to the next, the light changes colour and the shadows turn over to the nearer one.
- **Only one sun casts shadows at a time**, the brightest where the camera is. The others light everything, through walls too. When another becomes the brightest, the shadows change over at once.
- **Orbits** are a script that turns the parent:

```lua
function Orbit:onUpdate(dt)
    self.angle = (self.angle or 0) + 4 * dt -- degrees
    local half = math.rad(self.angle) / 2
    self.entity:set("LocalTransform", "rotation", { 0, math.sin(half), 0, math.cos(half) })
end
```

## From scripts

```lua
function DayAndNight:onUpdate(dt)
    local sun = scene.setting("Environment", "sunElevation")
    scene.setSetting("Environment", "sunElevation", sun - 2 * dt)
end
```

`scene.setting(setting, field)` and `scene.setSetting(setting, field, value)` (C#: `Scene.Setting`, `Scene.SetSetting`) reach every scene setting, fog and grading too. `scene.randomizeSky(seed[, keepColors])` (C#: `Scene.RandomizeSky`) gives each star system its own sky from one number, such as its place on the map. In the editor, Stop brings the saved values back.

## How it works

- **The daytime sky** is the physically based atmosphere in [Rendering](Rendering.md#sky-and-image-based-lighting). The night is added on top, seen through the same air, so stars redden and fade towards the horizon. A bright sky drowns them, first where the sun has just set.
- **Stars** (`shaders/NightSky.hlsli`) are worked out per pixel. The sphere is a cube's six sides split into cells; a hash of the cell's number says how many stars it has (none, one or several, as if they had been thrown at the sky), where, how bright and which colour. They may be anywhere in the cell, so a pixel near an edge looks at the cells on the other side too. Cells towards a side's edge cover less sky and get fewer, and some regions are richer than others. Without these three, the cells and the cube show as a grid. Three layers, from few bright to many faint ones; each step down in brightness has several times as many stars, as in the real sky.
- **Steady while the camera turns:** a star is far smaller than a pixel, and would blink on and off between pixels. It's drawn at least a pixel wide with the same total light, so it dims instead of blinking.
- **The Milky Way and nebulas** are layers of noise, too slow for every pixel in every frame. `csNightMap` paints them into a 1024 × 1024 map of the whole sphere when their settings change, never otherwise. Turning the sky only turns the lookup. A seed looks at another place in the same endless noise. The map (11 MB) exists only once a scene shows a band or nebula.
- **The moon** is a ball lit from the direction its phase says, with darker seas from noise. Its face is shown brighter than its light alone would make it, but far below the truth, or it would be a white spot. **By day** it's about as bright as grey ground in the same sunlight, which against the sky's own brightness is what makes a real one look pale. The sky is added over it, so its dark part is sky-blue, not black.
- **One light from outside:** `Scene::keyLight()` picks the sun or the moon. The sun's light fades out by 2° below the horizon and the moon's fades in after that, so there's one set of [shadows](Rendering.md#shadows-from-the-sun), fog beams and ray-traced shadows, which follow whichever shines. In space the sun always shines and the moon is only seen.
- **Ambient light and reflections** get the band, the nebulas and moonlit air, but no single stars: a blurred reflection of tiny bright points sparkles.
- **Several suns** (`Renderer::chooseSuns`), for each camera and frame: the brightest of the Environment's light and the stars, there, becomes the one light with shadows. The others become lamps in the [light grid](Lights.md) that reach every tile and slice, so deferred, forward and blended surfaces, fog and bounced light all know them already. A lamp's light falls off with distance, so its strength is multiplied by the distance squared to arrive as bright as it should.
- **No flicker at the change-over:** another sun takes over only once it's a tenth brighter. Until a star has moved by 0.02° as seen from the camera its light's direction stays put, or the shadow maps kept for things that don't move would be drawn again in every frame of flight.
- **A sun's surface** (`shaders/StarSurface.hlsli`): layers of noise on the ball, darker and redder towards the edge, where one looks through cooler gas. The light it gives spread over its disc would be its true brightness; a small sun would then be 50 000 times as bright as the picture can show and a large one darker than what it lights. So a small one burns white and a large one shows its surface. Stars are squares facing the camera at their own distance, drawn after the scene and tested against its depth, so ships and planets hide them.
- **Random colours** (`Scene::randomSky`) are one hue, a neighbour of it and one from across the colour wheel, because three hues picked freely rarely go together. Star colours stay pale.
- **Space has no air**, so sunlight reaches things untinted (`transmittanceLut` is 0), and what faces away from the sun is nearly black. Raise `nebula` for softer shadows.

## Limits

- One moon; no pictures as skies.
- At most 64 stars. A planet that hides a star doesn't put what's behind it in the dark, unless that star is the one with shadows and the planet is inside the shadow distance.
- Stars aren't in reflections or the ambient light, and the air of a planet doesn't redden them.
- 2D scenes keep their background colour.
- Changing nebula colours every frame repaints the map every frame.

## Tests

- `RhiGpu*.GpuSceneTest.StarsFollowNoGrid`: the stars' places, folded at every spacing, cancel out.
- `RhiGpu*.GpuSceneTest.StarsOnAPlanetAndInSpace`: stars at night above the horizon only, all round in space, and black space without any.
- `RhiGpu*.GpuSceneTest.TheMoonLightsTheScene`: its face by night and by day, its phase, and the light it casts.
- `Scene.ComponentRegistryTest.OldScenesKeepTheirSky`, `TheMoonTakesOverFromTheSun`: old files, and never two lights at once.
- `Scene.ComponentRegistryTest.RandomSkiesComeFromTheirSeed`: the same number, the same sky.
- `Editor.SceneEditorTest.SkiesAreUndoable`, `SkiesAreRandomized`, `Scripting.LuaScriptTest.ChangesSceneSettings`.

- `Renderer.Suns.*`: which sun gets the shadows and when that changes, what the others give, how light falls off.
- `Renderer.LightGrid.ALampEverywhereReachesEveryBin`.
- `RhiGpu*.GpuSceneTest.TheSunInSpaceHasAColourAndASize`, `StarsAreDrawnAndLightTheScene`: on both backends.
- `Scene.ComponentRegistryTest.StarsAreSaved`, `Editor.StarCommandsTest.*`, `Editor.StarIcons.*`.

## References

- [Hillaire 2020, A Scalable and Production Ready Sky and Atmosphere](https://sebh.github.io/publications/egsr2020.pdf)
- [Jarzynski and Olano 2020, Hash Functions for GPU Rendering](https://jcgt.org/published/0009/03/02/) (the stars' random numbers)
- [Inigo Quilez, Domain warping](https://iquilezles.org/articles/warp/) (the nebulas' folds)
