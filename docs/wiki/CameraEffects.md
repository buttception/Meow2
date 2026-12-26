# Colour grading and camera effects

What a camera and a film lab do to a picture: **colour grading** gives a scene its mood, and **depth of field**, **motion blur**, **vignette**, **film grain** and **colour fringing** make it look filmed. All of it is per scene and off by default, so existing scenes look as they did.

- [Using it](#using-it)
- [How it works](#how-it-works)
- [Cost](#cost), [Limits](#limits), [Tests](#tests), [Reading](#reading)

## Using it

**Scene settings → Environment** (saved with the scene; over MCP: `scene.setSetting`):

| Setting | Default | What it does |
|---|---|---|
| `contrast` | 1 | dark and bright farther apart (above 1) or closer together; middle grey stays |
| `saturation` | 1 | 0 is black and white, 2 is gaudy |
| `temperature` | 0 | -1 cold and blue, 1 warm and orange |
| `tint` | 0 | -1 green, 1 magenta |
| `shadowTint`, `midtoneTint`, `highlightTint` | white | multiply the dark, middle and bright parts |
| `vignette` | 0 | darker corners; 1 makes them black |
| `filmGrain` | 0 | moving grain, less of it in white |
| `colorFringing` | 0 | red and blue drift apart towards the corners |
| `depthOfField` | off | only one distance is sharp |
| `focusDistance` | 10 m | that distance from the camera |
| `focusRange` | 2 m | the depth of the zone around it that's fully sharp |
| `focusBlur` | 1 | how blurred the far distance is: a radius in percent of the picture's height, up to 5 |
| `motionBlur` | off | what moves fast smears, the camera's turning included |
| `motionBlurAmount` | 0.5 | how long the smears are; 1 is a film camera |

Recipes:

- **Blockbuster:** `contrast` 1.15, `shadowTint` (0.8, 0.95, 1.1), `highlightTint` (1.1, 1, 0.9), `vignette` 0.3.
- **Old film:** `saturation` 0, `contrast` 1.3, `filmGrain` 0.6, `vignette` 0.6.
- **Miniature:** `depthOfField` with `focusRange` 0 and `focusBlur` 4, from above.
- **Speed:** `motionBlur` with `motionBlurAmount` 1, `colorFringing` 0.3.

The **Game** window, exported games and Meow2Renderer (**LOOK** in its lighting settings) show everything. The editor's own **Scene** view shows only the grading: the rest belongs to the game's camera, and would blur what's being worked on. 2D scenes get the grading, vignette, grain and fringing. Gizmos, outlines and the game UI keep their own colours, and the debug views show the picture without any of it.

In C++:

```cpp
#include <Meow2/Graphics/Renderer/CameraEffects.h>

const Renderer::CameraEffectsSettings settings = Renderer::cameraEffectsSettings(environment);
picture = effects.addCamera(graph, slot, picture, settings, view); // before bloom
picture = effects.addLook(graph, slot, picture, settings, bloom);  // after it
```

## How it works

Everything works on the scene's linear HDR colours, in compute (`shaders/CameraEffects.hlsl`), before the tone map squeezes them into what a screen shows. A lamp is still a hundred times brighter than the wall there, so its blur stays a bright disc instead of a grey smudge.

```
scene → upscaling → depth of field → motion blur → bloom → look → outlines, gizmos → tone map → UI
```

The order is light's own: the lens and the shutter come first, blurred lamps glow like sharp ones, and the film's colours come last. When a setting is neutral, its passes and textures don't exist.

### Depth of field

A lens brings one distance into focus. A point at any other lands on the film as a disc, its **circle of confusion**. For a thin lens its size is `blur × (distance − focus) / distance`: it grows quickly in front of the focus and levels off behind it.

| Pass | What it does |
|---|---|
| **Depth of field half** | The picture at half size, with each pixel's disc. Blurred pixels count more than sharp ones |
| **Depth of field blur** | 64 samples on a sunflower's spiral for each of two layers: behind the focus, within the pixel's own disc, and in front of it, as far as the largest disc reaches. Every sample whose own disc reaches this pixel adds to it |
| **Depth of field fill** | A small blur that closes the gaps between the samples |
| **Depth of field** | The sharp picture, the blur behind it where a pixel is out of focus, and the front layer over both |

The two layers are what makes it believable. Something blurred in *front* spreads over sharp things around it, but something blurred *behind* must stop at a sharp edge, or every object would have a halo.

### Motion blur

A film camera's shutter is open for 1/48 s, and what moves meanwhile leaves a smear. The [G-buffer](Rendering.md) stores how far each pixel moved since the last frame; for the sky and in forward shading only the camera's movement is known.

A pixel beside a moving object isn't moving itself, yet the smear covers it. So the picture is cut into tiles, each finds its fastest movement, and spreads it to the tiles it can reach. Each pixel then takes 16 samples along that path, and counts those that really passed over it, by their speed and depth.

The length follows the **time**, not the frame: at 240 frames a second an object moves less per frame, and the smear is drawn just as long as at 30.

### The look

One pass, in this order: fringing (red and blue read from slightly different places), the glow, the vignette, white balance, contrast, the three tints, saturation, grain. The glow is added here rather than in the tone map, so it's graded too.

- **Contrast** works on ratios around middle grey (0.18), as film does, so nothing drops below black.
- **White balance** keeps white as bright as it was.
- **Grain** is added to what the eye sees (the square root of light), so it shows evenly in dark and middle tones. A grain is one pixel at 1080p and two at 4K.

| Type | What it's for |
|---|---|
| `CameraEffectsSettings`, `cameraEffectsSettings()` | What to do; from a scene's Environment, with nonsense brought into range |
| `CameraEffects` | One view's passes and textures |
| `GameRenderer::setCameraEffects()` | Whether a viewport shows more than the grading |
| `CameraBlurConstants`, `LookConstants` (`Meow2Shared.hlsli`) | What the shaders read |

## Cost

At 3840 × 2160 on an RTX 4080, per frame:

| Effect | GPU time |
|---|---|
| Depth of field | under 2.1 ms, 1.2 of it for the blur |
| Motion blur | under 1.8 ms in a still picture, 1.3 of it for the tiles; more while things move |
| The look (grading, vignette, grain, fringing) | 0.9 ms, however many of them are on |

It follows the number of pixels, so 1920 × 1080 costs about a quarter. Their textures take up to about 215 MB at 4K with everything on, and are released when the effects are off.

## Limits

- The settings are the scene's: there are no zones that change the look as the camera moves through them. Scripts can't change them yet.
- With a wide blur (`focusBlur` 4 and more) at 4K, tiny bright lights show a faint texture.
- One focus distance, set by hand; it doesn't follow an object.
- Glass and blended surfaces are blurred by the depth they wrote, or by what's behind them if they wrote none.
- Something that moves in front of something else moving differently shares one path per tile, so crossing smears aren't exact.
- No colour lookup tables (LUTs) from other programs yet.

## Tests

`CameraEffectsTest` on both backends, with made-up pictures, depths and motion: each grading control, the vignette, grain and fringing, sharp zones and both blur layers, that a sharp lamp doesn't bleed, thin lines blur into one band, slightly blurred things stay opaque, smears along the path only and as long at any frame rate, the sky's smear. `Renderer.CameraEffects.*` covers the settings, `EditorRendererTest.CameraEffectsBelongToTheGameView` the two viewports, and `SceneFileTest.OlderScenesHaveNoCameraEffects` older files.

## Reading

- Dennis Gustafsson, [*Bokeh depth of field in a single pass*](https://blog.voxagon.se/2018/05/04/bokeh-depth-of-field-in-single-pass.html) (the spiral)
- Jorge Jimenez, *Next generation post processing in Call of Duty: Advanced Warfare* (SIGGRAPH 2014)
- Morgan McGuire and others, *A reconstruction filter for plausible motion blur* (I3D 2012) (the tiles)
