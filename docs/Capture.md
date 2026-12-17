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
