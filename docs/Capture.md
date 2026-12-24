# Capturing a frame's surfaces

bFoundry's debug HTTP server can ask bGraphics for every surface of one frame. The command is `bgraphics.capture`. It needs ray tracing on and a mission view.

1. Send the command with `name`, which may contain letters, digits, `-` and `_`. It answers `{"pending": true}`.
2. Send it without arguments until the answer has no `pending`. It then lists the frame, the folder and each surface's name, size and Vulkan format. A failure returns `error`.

The files go to `captures/<name>` in the mod's data directory, one NumPy array per surface with the shape height, width, channels. A later capture under the same name replaces files of the same surfaces and leaves others. The values are the ones on the GPU, before any conversion for display.

| File | Content |
| --- | --- |
| `scene-original` | World before ray tracing |
| `occlusion-guide`, `surface-guide`, `air-guide` | Depth and normal guides of each pass |
| `occlusion-raw` | AO as traced this frame, before accumulation |
| `sun-samples`, `sun-filtered` | Disk visibility and motion class before filtering, then visibility and variance |
| `joint-samples` | AO and disk samples in the combined filter, including reuse and motion codes |
| `joint-accumulated` | Temporal AO and variance, then temporal disk visibility and variance |
| `joint-ages` | Disk frames, disk visibility, AO frames and the negative of the remaining motion response |
| `surface-raw`, `air-raw` | Signal after tracing and accumulation, before spatial filtering |
| `occlusion-moments` | First and second moment of the AO signal, frames accumulated and reuse state |
| `occlusion-accumulated` | AO and its variance after accumulation, as the wavelet passes receive it |
| `occlusion-filtered`, `occlusion-refined` | AO after the wavelet passes, and after the thin-surface pass |
| `surface-direct` | Direct visibility when it has its own history |
| `surface-filtered`, `air-filtered` | Signal applied to the world |
| `reflection-raw`, `reflection-hits` | Rough reflection signal, and mirror hits as three planes stacked vertically |
| `scene` | World before the interface |
| `final` | Displayed picture |

Only the passes that ran write a file. Packed formats such as `A2B10G10R10_UNORM_PACK32` have one unsigned channel per texel, and `B8G8R8A8_UNORM` keeps its blue-first order.

The copies are recorded at the point where each pass finishes. A worker writes them after the frame returns from the device. The captured frame is slower, so leave it out of timings.

## Checking shadow and scattering noise

Use the cameras in `tools/regression/scenes.json` with Ultra, Full tracing and FSR Quality. Let the view settle and capture several frames at the same pose before panning. Leave the debug view off to exercise the combined filter.

* In `naszran-turn` check the right wall and the cobbles. In `treneska-searchlights` check the lower left of the road. Use pixels with stable depth in `occlusion-guide.w` that have both hits and misses in `sun-samples.x`. Compare temporal variation in `joint-accumulated.z` and `sun-filtered.x`. Track mean visibility and edge contrast as well. A moving actor should shorten the history only along its shadow.
* In `tivliz-fluorescents` check the wall under the nearest strip. Repeating dark cells in `air-raw.rgb` indicate misses in the local lighting integral. The sky and sun estimates are in `air-guide.xyz`. Inspect `air-filtered` before the full-resolution resolve to separate the two from upscaler noise.

## Timing a mission

Enable **GPU TIMING** in the ray tracing settings to log per-pass milliseconds at half-second intervals. Read the median and p95 as the sum of measured intervals on the graphics queue for each frame. The individual passes are means. BLAS covers moving geometry built on that queue. TLAS covers the combined scene and can include a dependency wait.

ParallelBLAS is the mean duration of independent build batches on the compute queue. It can overlap drawing, so adding it to graphics time would count some work twice. CPU.World, CPU.Collect, CPU.Assemble and CPU.RecordBVH measure the rendering thread preparing the scene and recording commands. They can overlap GPU work too. Leave timing off for normal play.
