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
| `moon` | How brightly a full moon lights the scene, in the sun's units; 0 no moon |
| `moonElevation`, `moonAzimuth` | Where it stands, as the sun's |
| `moonPhase` | 0 and 1 new, 0.25 and 0.75 half, 0.5 full |
| `moonSize`, `moonColor` | Degrees across, and its light's colour |
| `moonByDay` | How brightly its pale face shows in a day sky: 1 as a real one, 0 only at night. It gives no light by day |

**Night comes by lowering the sun** (`sunElevation`): stars, moon and Milky Way fade in from the horizon to 10° below it. New scenes have them ready. Scenes saved before this have them off and look as they did.

The nebulas are a painted backdrop, infinitely far away. Clouds that a ship flies through are planned separately (milestones, M17).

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
- **Stars** (`shaders/NightSky.hlsli`) are worked out per pixel. The sphere is a cube's six sides split into cells; a hash of the cell's number says whether it has a star, where, how bright and which colour. Three layers, from few bright to many faint ones. A star stays away from its cell's edge, so a pixel only looks at its own cell.
- **Steady while the camera turns:** a star is far smaller than a pixel, and would blink on and off between pixels. It's drawn at least a pixel wide with the same total light, so it dims instead of blinking.
- **The Milky Way and nebulas** are layers of noise, too slow for every pixel in every frame. `csNightMap` paints them into a 1024 × 1024 map of the whole sphere when their settings change, never otherwise. Turning the sky only turns the lookup. A seed looks at another place in the same endless noise. The map (11 MB) exists only once a scene shows a band or nebula.
- **The moon** is a ball lit from the direction its phase says, with darker seas from noise. Its face is shown brighter than its light alone would make it, but far below the truth, or it would be a white spot. **By day** it's about as bright as grey ground in the same sunlight, which against the sky's own brightness is what makes a real one look pale. The sky is added over it, so its dark part is sky-blue, not black.
- **One light from outside:** `Scene::keyLight()` picks the sun or the moon. The sun's light fades out by 2° below the horizon and the moon's fades in after that, so there's one set of [shadows](Rendering.md#shadows-from-the-sun), fog beams and ray-traced shadows, which follow whichever shines. In space the sun always shines and the moon is only seen.
- **Ambient light and reflections** get the band, the nebulas and moonlit air, but no single stars: a blurred reflection of tiny bright points sparkles.
- **Random colours** (`Scene::randomSky`) are one hue, a neighbour of it and one from across the colour wheel, because three hues picked freely rarely go together. Star colours stay pale.
- **Space has no air**, so sunlight reaches things untinted (`transmittanceLut` is 0), and what faces away from the sun is nearly black. Raise `nebula` for softer shadows.

## Limits

- One moon and one sun; no pictures as skies; no eclipses.
- 2D scenes keep their background colour.
- Changing nebula colours every frame repaints the map every frame.

## Tests

- `RhiGpu*.GpuSceneTest.StarsOnAPlanetAndInSpace`: stars at night above the horizon only, all round in space, and black space without any.
- `RhiGpu*.GpuSceneTest.TheMoonLightsTheScene`: its face by night and by day, its phase, and the light it casts.
- `Scene.ComponentRegistryTest.OldScenesKeepTheirSky`, `TheMoonTakesOverFromTheSun`: old files, and never two lights at once.
- `Scene.ComponentRegistryTest.RandomSkiesComeFromTheirSeed`: the same number, the same sky.
- `Editor.SceneEditorTest.SkiesAreUndoable`, `SkiesAreRandomized`, `Scripting.LuaScriptTest.ChangesSceneSettings`.

## References

- [Hillaire 2020, A Scalable and Production Ready Sky and Atmosphere](https://sebh.github.io/publications/egsr2020.pdf)
- [Jarzynski and Olano 2020, Hash Functions for GPU Rendering](https://jcgt.org/published/0009/03/02/) (the stars' random numbers)
- [Inigo Quilez, Domain warping](https://iquilezles.org/articles/warp/) (the nebulas' folds)
