# Performance overlay

Frames per second and where a frame's time goes, drawn over the picture as games do it. The same overlay in the editor, Meow2Renderer and the player.

## Using it

**F3** goes from off to a small counter, to everything, and back to off. The choice is kept for the next run.

- **Counter:** frames per second and the frame time.
- **Full:** also a graph of the last 120 frames, the slowest 1 %, CPU and GPU time, the six longest GPU passes, memory, and what's in the scene.

Green means at least 60 frames a second, amber at least 30, red fewer. The line across the graph is 60; bars that reach the top took a 30th of a second or longer.

| App | Setting | Notes |
|---|---|---|
| Editor | `editor.debug.overlay` | Over both viewports. Also in the Debug window and the View menu, and `debug.setOverlay {mode}` over MCP |
| Meow2Renderer | `overlay.mode` | With a scene open |
| Player | `overlay.mode`, `overlay.key` | In Release builds, which games are exported with, F3 belongs to the game: start it with `--set overlay.key=true` to have it there |

The modes are `off`, `counter` and `full`. It sits in the top left corner; in Meow2Renderer, whose windows are docked there, top right.

## Reading it

- **Frame** is the time from one frame to the next. With vsync it's never shorter than the display's refresh, however little there is to do: look at CPU and GPU to see how much room is left.
- **Slowest 1 %** is the average of the slowest ten of the last thousand frames. It shows stutter that an average hides.
- **CPU** is what the main thread worked, without the time it waited for the GPU or the display.
- **GPU** is the time it spent in passes. The larger of CPU and GPU is what limits the frame rate.
- **The passes** are the render graph's, by their names in RenderDoc and the Render graph window. A pass drawn for two viewports is added up.
- **GPU memory** is this program's use, of what the OS lets it have. **Engine memory** is missing in Release, where allocations aren't tracked.

The numbers change four times a second, averaged in between.

## How it works

- `Renderer::PerformanceOverlay` keeps the numbers. Each app calls `update()` once a frame and `build()` turns them into `UiQuad`s, which `UiPass` draws after the tone map, like the game's own UI. Nothing in it belongs to one app, and neither ImGui nor Qt is involved.
- `IRhiDevice::setGpuTiming(true)` has every pass marker write a timestamp when it opens and one when it closes. They're read when the frame's slot comes round again, so nothing waits for them, and they're a few frames old. See [RHI](Rhi.md#timing-passes).
- The timestamps are only written in the full mode. Off, the overlay costs nothing.
- `frameTimings().waitMilliseconds` is measured around the three calls that can block: waiting for the frame slot, acquiring a swapchain image, and presenting. The app times its loop and that wait is taken off.

## Limits

- The overlay's own work is in the numbers: a few hundred small rectangles in one draw.
- A pass that starts while an earlier one is still running is only charged from when that one ends.
- For a breakdown of the CPU's work, use [Tracy](Profiling.md).

## Tests

- `Renderer.PerformanceOverlay.*`: the numbers, and what each mode draws.
- `RhiGpu.RhiDrawTest.TimesPasses` and `RhiGpuD3D12.…`: passes timed by name, nested ones apart, nothing when off.
- `EditorGpu.EditorRendererTest.PerformanceOverlayCoversItsCorner`: only its corner of the picture changes.
- `Editor.DebugCommandsTest.PerformanceOverlay`: the command, the Debug window and the saved setting.
