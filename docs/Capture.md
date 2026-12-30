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
| `surface-raw` | Surface signal after tracing and accumulation, before spatial filtering |
| `air-raw` | Local scattering before spatial filtering. The magnitude of alpha is the sample count. A negative value marks a change of emitter. |
| `air-span` | Near and far view depths of the equivalent illuminated segment. A thin surface beyond this interval receives the whole local scattering integral. |
| `occlusion-moments` | First and second moment of the AO signal, frames accumulated and reuse state |
| `occlusion-accumulated` | AO and its variance after accumulation, as the wavelet passes receive it |
| `occlusion-filtered`, `occlusion-refined` | AO after the wavelet passes, and after the thin-surface pass |
| `surface-direct` | Direct visibility when it has its own history |
| `surface-filtered` | Surface signal applied to the world |
| `air-filtered` | Local scattering in RGB. From 0.27.45, alpha carries the far view depth from `air-span.y`. Earlier builds stored opacity there. |
| `air-distant` | Filtered sky and sun radiance per unit opacity. Multiply RGB by `1 - exp(-extinction * rayLength)` before adding local scattering. Alpha holds the view depth of the endpoint. |
| `air-background`, `air-composite` | Full-resolution colour immediately before and after the volume pass. In the scattering debug view only the composite is captured. |
| `reflection-raw`, `reflection-hits` | Rough reflection signal, and mirror hits as three planes stacked vertically |
| `scene` | World before the interface |
| `final` | Displayed picture |

Only the passes that ran write a file. Packed formats such as `A2B10G10R10_UNORM_PACK32` have one unsigned channel per texel, and `B8G8R8A8_UNORM` keeps its blue-first order.

The copies are recorded at the point where each pass finishes. A worker writes them after the frame returns from the device. The captured frame is slower, so leave it out of timings.

## Checking motion

Send `{"name":"recoil","motion":true}` to capture temporal passes in place of the lighting passes. Use a fresh name for each recording. `scene` and `final` are common to both modes. The `fg-` files need frame generation and two consecutive frames after a reset.

| File | Content |
| --- | --- |
| `fsr-depth`, `fsr-motion` | Device depth and current-to-previous UV offset before dilation. Multiply the offset by display width and height for output pixels. |
| `fg-previous`, `fg-current` | Display-sized colour endpoints before the interface |
| `fg-previous-depth`, `fg-dilated-depth`, `fg-dilated-motion` | Previous device depth and the current frame's expanded depth and motion |
| `fg-previous-luma`, `fg-current-luma` | Optical flow luminance at one sample per 64 × 64 pixels |
| `fg-flow` | Filtered optical flow in 8 × 8 blocks |
| `fg-game-x`, `fg-game-y`, `fg-optical-x`, `fg-optical-y` | Packed midpoint vector fields. The low 16 bits contain a floating-point UV offset and the high bits give its priority. |
| `fg-visibility`, `fg-holes` | Endpoint visibility and interpolation holes before filling |
| `fg-raw`, `fg-output` | Generated picture before and after hole filling and interface composition |

### Recoil and muzzle flashes

Use the `tivliz-footbridge` camera with the weapon visible, FSR 3 Quality and frame generation. Capture entry into ADS, a burst, the return from recoil, hip fire and a reload. Include the first and last frames of the flash. Check the two real exposures on either side of `fg-raw` before judging the filled frame or the HUD.

* Where the camera cuts through a moving model, depth can be zero across part of the weapon. Follow `fsr-motion` into `fg-previous-depth`. Inside the model the vectors should follow the animation, including on those clipped triangles. A case that has just been ejected may have no previous surface.
* Follow the midpoint's primary vector to its previous and current samples with opposite signs. Where the two depth maps and the visibility mask agree on the foreground, a flash behind it must not light a dark sight. Check the opening as well as the rim.
* Check the exposed background just outside the sight as the muzzle rises. The lit exposure should contribute on both the rising and falling edge of a flash. Pan past a bright sky without firing to check for false positives.

## Checking shadow and scattering noise

Use the cameras in `tools/regression/scenes.json` with Ultra, Full tracing and FSR Quality. Let the view settle and capture several frames at the same pose before panning. Leave the debug view off to exercise the combined filter.

* In `naszran-turn` check the right wall and the cobbles. In `treneska-searchlights` check the lower left of the road. Use pixels with stable depth in `occlusion-guide.w` that have both hits and misses in `sun-samples.x`. Compare temporal variation in `joint-accumulated.z` and `sun-filtered.x`. Track mean visibility and edge contrast as well. A moving actor should shorten the history only along its shadow.
* In `tivliz-fluorescents` check the wall under the nearest strip. Repeating dark cells in `air-raw.rgb` indicate misses in the local lighting integral. The sky and sun estimates are in `air-guide.xyz`. Inspect `air-filtered` and `air-distant` separately before the full-resolution resolve. A flash should appear in the local estimate immediately and leave no light on a wall when the source goes out.
* Compare `air-composite` with `scene` during a slow pan. The game draws additional effects between these two captures. In the scattering view the debug resolve runs again just before reconstruction, after the `scene` capture.

## Timing a mission

Enable **GPU TIMING** in the ray tracing settings to log per-pass milliseconds at half-second intervals. Read the median and p95 as the sum of measured intervals on the graphics queue for each frame. The individual passes are means. BLAS covers moving geometry built on that queue. TLAS covers the combined scene and can include a dependency wait.

ParallelBLAS is the mean duration of independent build batches on the compute queue. It can overlap drawing, so adding it to graphics time would count some work twice. CPU.World, CPU.Collect, CPU.Assemble and CPU.RecordBVH measure the rendering thread preparing the scene and recording commands. They can overlap GPU work too. Leave timing off for normal play.
