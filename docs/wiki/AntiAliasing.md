# Anti-aliasing

Smooths jagged edges. There are three ways, and each view has its own setting. Off by default. Since #376.

| Setting | What it does | Good for | Leaves out |
|---|---|---|---|
| `fxaa` | Finds edges in the finished picture and softens them | Any GPU, 2D scenes, the lowest cost | Can't bring back parts of a thin line that one sample per pixel missed |
| `msaa2`, `msaa4`, `msaa8` | Tests each pixel's coverage at 2, 4 or 8 points | Thin lines and hard edges, also in fast motion: nothing trails | Ambient occlusion, screen reflections, ray-traced shadows; lines drawn *inside* a shader, such as a grid texture |
| [Upscaling](Upscaling.md) `taa` or `fsr`, quality `native` | Puts several frames together | Everything at once, shader lines and highlights too | A little sharpness; faint trails are possible |

While upscaling is on, it smooths the edges and this setting doesn't count.

## Use

- **Editor:** the Game window's **Anti-aliasing** drop-down. The editor's own view has its setting in Settings → Viewports. Over MCP: `viewport.setAntiAliasing {mode, viewport}`, with `viewport` `game` (the default) or `editor`. `viewport.info` shows both.
- **Games:** `player.antiAliasing` (`off`, `fxaa`, `msaa2`, `msaa4`, `msaa8`) in `Meow2Player.toml`, or with `--set`.
- **Code:** `GameRenderer::setAntiAliasing(viewport, AntiAliasing)`; for a renderer of your own, `GpuScene::setSamples()` and `Renderer::Fxaa`.

## How it works

**Why edges are jagged.** A pixel is tested at one point, its centre. A triangle covers that point or it doesn't, so an edge becomes stairs, and a line thinner than a pixel falls between the points and breaks into dashes.

**MSAA** tests several points per pixel and keeps a colour and a depth for each. The pixel shader still runs once per triangle and pixel, so lighting costs about the same. Only the memory and the edges cost more.

- The view is drawn **forward**. Deferred shading would need its whole G-buffer once per sample, and the lighting pass would have to light each of them.
- **The resolve is weighted** (`shaders/Resolve.hlsl`). Plain averaging happens before the tone map, so one neon sample of brightness 20 would outweigh three dark ones and the edge would stay jagged. Each sample is squeezed below 1, averaged and stretched back.
- **Depth is resolved too**, to the farthest sample, for what reads it afterwards.
- **Fog and nebulas are applied per sample**, because the samples of an edge pixel can be far apart in depth. With one depth per pixel, every edge would get a bright or dark outline.
- Glass needs the picture behind it, so the colours are resolved once before it and again at the end.
- Pipelines for a sample count are made the first time it's used (`PipelineLibrary::enableSamples`). If the GPU can't do it (`RhiAdapterInfo::maxSamples`), the view is drawn without MSAA and the log says so once.

**FXAA** (`shaders/Fxaa.hlsl`) is our own compute pass over the finished scene, before bloom. It compares each pixel's brightness with its neighbours, decides whether the edge runs across or down, follows it both ways to its ends, and mixes in the neighbour by how far along the step the pixel is. Areas without an edge aren't touched.

**Thin see-through lines with TAA and FSR** (#374). Blended surfaces had no motion vectors, so while the camera flew, the filter looked for a grid line where the background had been, and the line faded out. They write their motion now, after the lighting.

## Limits

- Debug views that replace the shading are drawn with one sample.
- MSAA is for 3D scenes. 2D scenes can use `fxaa`.
- With MSAA, objects that move by themselves have no motion vectors.

## Tests

- `RhiGpu*.RhiStatesTest.MultisampledEdgeIsAveraged`: a slanted edge drawn with 4 samples and resolved has the in-between values.
- `RhiGpu*.AntiAliasingGpuTest.*`: thin glowing lines stay whole with MSAA; inside surfaces the picture is the same as without, also with fog and glass; FXAA changes edges only; upscaling wins; grid lines survive a flying camera with TAA.
- `RhiGpu*.NebulaTest.DrawsIntoSeveralSamples`: nebulas, and a device made anew.
- `Editor.ViewportCommandsTest.SetsAntiAliasing`: the command, the settings and the drop-down.
