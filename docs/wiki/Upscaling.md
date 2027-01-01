# Upscaling and temporal anti-aliasing

Draws the scene smaller than the screen and rebuilds it at full size from several frames. Edges get smooth, and the GPU has fewer pixels to light. AMD's **FSR** does it, or the engine's own filter (**TAA**), which runs on every GPU and needs nothing installed. Off by default. Since #323. To smooth edges within one frame instead, see [Anti-aliasing](AntiAliasing.md).

## Use

- **Editor:** the Game window's **Upscaling** drop-down (Off, TAA, FSR) and the one beside it for the size. Also in Settings → Viewports, where FSR's sharpening is too, and as `viewport.setUpscaling {method, quality, sharpness}` over MCP. `viewport.info` says what's really running (`upscaling.running`, e.g. `FSR 3.1.6`).
- **Games:** `player.upscaling` (`off`, `taa`, `fsr`), `player.upscalingQuality` and `player.upscalingSharpness` (0 to 1) in `Meow2Player.toml`, or with `--set`.
- **Code:** `GameRenderer::setUpscaling(viewport, UpscalingSettings)`, `upscalerRunning(viewport)`; `Renderer::Upscaler` for a renderer of your own.

| Quality | Scene's width and height | Pixels drawn |
|---|---|---|
| `native` | 100 % | 100 %: only anti-aliasing |
| `quality` | 67 % | 44 % |
| `balanced` | 59 % | 35 % |
| `performance` | 50 % | 25 % |
| `ultraPerformance` | 33 % | 11 % |

While upscaling is on, its quality decides the scene's size and the render scale doesn't count. The game UI, text and the performance overlay are always drawn at full size.

**Where it applies:** the game view of 3D scenes and games, with deferred shading. 2D scenes, the editor's own viewport and Meow2Renderer don't use it: they show single frames exactly, for editing, comparing and golden images.

## How it works

**The idea.** One frame looks at each pixel in one point, so an edge is either in or out, and gets jagged. Looking at more points per pixel is expensive. But the frames before looked at nearly the same scene. If each frame looks at a *different* point of the pixel, a few frames together have looked at many.

1. **Shift the picture** by a fraction of a pixel, a different one each frame (*jitter*). `jitterOffset()` takes them from the Halton sequence, which covers the pixel evenly however many frames are used. `FrameConstants::jitter` applies it in `GpuScene::setView()`, to everything drawn with that view. Culling and motion vectors use the unshifted camera.
2. **Motion vectors** say where each pixel's surface was in the last frame. The G-buffer has them for meshes. `csMotion` adds the sky's, which moves only when the camera turns.
3. **Put it together:** for each output pixel, fetch the last picture from where the surface was, check it against what this frame shows, and mix this frame in.
4. **Bloom, debug lines, the tone map and the UI** come after, at full size.

Textures are read at a sharper mip level (`upscalingMipBias()`), as the full-size picture would. Otherwise a smaller scene would pick blurrier ones, and no upscaler can bring that detail back.

**Our own filter** (`shaders/TemporalAA.hlsl`, `csResolve`):

- The last picture is read with a **Catmull-Rom** filter. A linear one would blur it a little more every frame.
- **Old colours that no longer fit are pulled in.** Something may have moved away, or a light gone out. The colours of the nine pixels around give a range (mean ± deviation, in brightness and colour difference), and the history is moved into it. Without that, moving things leave trails.
- Very bright points are **squeezed** below 1 before averaging, or one of them would outweigh all the others and its edge would stay jagged.
- The history's alpha counts **how many good samples** it's made of, so a new surface takes this frame's colour at once and settles over about 12 frames.
- Around an edge the **nearest** surface's motion is used, so an object's soft outline moves with it.

**FSR** is a library AMD ships as signed DLLs. `IRhiDevice::createUpscaler()` loads it, and `IRhiCommandList::upscale()` records its work. FSR sets its own heaps and pipelines on the command list, so the engine's are bound again after it. The SDK picks the version for the GPU: 3.1 everywhere, or 4 (a neural network) on AMD's newer ones.

**When FSR can't run** (no DLLs, a GPU or driver it refuses, Linux), the engine's filter takes over at the same size, with one warning in the log. While a window is being resized the filter also stands in, because making FSR takes a moment and every size needs a new one.

**Vulkan and D3D12** both work, each with its own DLLs. Switching backend while running keeps the settings.

## Cost

The Sponza scene on an RTX 4080 (Vulkan, RelWithDebInfo), measured in the editor. The editor's own view is drawn at full size in the same frame, so every row includes that much more than a game would pay.

| At 3840 × 2160 | GPU, whole frame | Lighting | Upscaler |
|---|---|---|---|
| Off | 10.9 ms | 8.5 ms | |
| TAA, native | 11.4 ms | 8.6 ms | 0.4 ms |
| FSR, quality | 9.2 ms | 6.1 ms | 1.1 ms |
| FSR, performance | 7.7 ms | 5.3 ms | 0.8 ms |
| TAA, performance | 7.2 ms | 5.3 ms | 0.4 ms |
| FSR, ultra performance | 6.7 ms | 4.7 ms | 0.7 ms |

What it saves depends on how much of the frame is spent per pixel. In a small window, or a scene limited by the CPU, the upscaler can cost more than it saves. Changing the size or the quality makes a new FSR, which takes about 0.2 s once.

## Files and licence

Configure downloads the pinned files ([Building](Building.md#downloads-at-configure-time)). `meow2_use_fsr(<target>)` puts them in `FSR/` next to an exe:

- `amd_fidelityfx_loader_*.dll` and `amd_fidelityfx_upscaler_*.dll`, for each backend
- `LICENSE.md`, AMD's licence, which has to stay with them

Exported games and the release zip include that folder. A game can be shipped without it, and then `fsr` means TAA. The DLLs must stay as AMD signed them.

## Limits

- **Sprites and particles** have no motion vectors of their own. When they move fast they can leave a faint trail. See-through surfaces have them since #374.
- **A camera that jumps** to another place isn't announced to the filter. Its checks drop the old picture within a few frames.
- **Orthographic cameras** use the engine's filter, because FSR expects a perspective one.
- **Vulkan's validation layer** (development only) prints ten warnings about storage image formats inside FSR's own shaders when it first runs. They come from AMD's DLL. The picture is the same as on D3D12.
- **No frame generation**, and no DLSS yet. DLSS would be a third method behind the same `Upscaler`.

## Tests

- `Renderer.Upscaling.*`: sizes, the shifts, mip levels, names.
- `RhiGpu.UpscalingGpuTest.*` and `RhiGpuD3D12.UpscalingGpuTest.*`: stripes too fine for the scene's size come closer to the ideal picture than one frame does, still and moving, with each method; the fallback without DLLs; drawing after FSR on the same command list. FSR's are skipped where it can't run.
- `RhiGpu*.GpuSceneTest.JitterLeavesMotionVectorsAtZero`: the shift moves the picture and not the motion vectors.
- `Editor.EditorRendererTest.UpscalesTheGameView`, `Editor.ViewportCommandsTest.SetsUpscaling`: the whole frame, and the command, settings and drop-downs.
