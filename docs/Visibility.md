# Reusing static visibility

The aim is to spend live rays on moving geometry and the surfaces it can affect. Use **Full** as the reference when testing **Cached**. Both modes trace the same opaque level meshes, skinned characters and rigid items submitted by the game. **Level** keeps the original static acceleration structures and the earlier draw boundary.

## What can be reused

The cache holds a local estimate of the fraction of the hemisphere open to a finite radius. It is independent of brightness, light colour, the display resolution and the eventual AO strength. A streamed unit change or a change to the radius invalidates the estimates. The cache fills on demand, so turning a corner can cost as much as full tracing while newly visible cells converge.

Each of 4,194,304 slots uses a single atomic word. A fingerprint checks the quantized world-space ray origin and normal. Two six-bit counters accumulate unblocked rays and the total ray count. A cell stops tracing at 60 samples. Competing writers can drop a sample or evict another cell. A tangent-plane offset varies the cell choice within a pixel's sampling sequence to reduce fixed grid edges. The table occupies 16 MiB on the device. It can briefly overlap a previous generation until the last frame using it retires.

The two streamed level structures remain shared. Each frame slot reuses an additional structure for animated triangles and a top-level structure referencing those and the level. The current draw's bone palette and projection place the triangles in world space. A 4 KiB bit grid per frame slot marks every two-metre cell touching an expanded actor bounding box. Wrapping the grid can mark extra cells for live tracing. A ray within reach of any actor tests the combined scene. Its result never enters the cache. This counts a direction blocked by both a wall and an actor once.

The first-person model, cutout vegetation and blended draws are excluded from the actor geometry. Offscreen actors that the game culls cannot contribute. Thin surfaces in the half-resolution refinement pass still use live queries. The static geometry and alignment debug views continue to show streamed units.

## Measurements

These are GPU timestamp medians on an RX 7600 in a headless Linux session. The output was 1920×1080, the scene 1440×1080, with native sampling, Ultra, 1.5 m reach, the Occlusion debug view and a 90 FPS cap. Each pair alternated modes in one session and included a camera turn. The first 30 samples per mode were excluded. The whole pass includes acceleration builds, guide generation, denoising and composition. It excludes other rendering work.

| Scene | Full rays | Cached rays | Full pass | Cached pass |
| --- | ---: | ---: | ---: | ---: |
| Treneska Border Crossing, spawn | 0.655 ms | 0.400 ms | 3.439 ms | 3.208 ms |
| Spetriniv Gulag, actor held close to the camera | 0.998 ms | 0.940 ms | 3.848 ms | 3.797 ms |

In the second test, four-frame means of the central 1440×780 area of the displayed debug view differed by 0.46 on an eight-bit scale on average. The 95th percentile was 1.42 and the 99th was 11.5. This comparison includes animation, sampling noise and temporal filtering. The two captures used different frames. In Treneska, moving foliage contributed substantial differences even between successive captures in the same mode. A still image comparison there cannot isolate cache error.

For regression checks, switch between the three modes near a character, move the camera, change radius and quality, and stream between units 1 and 3 in Treneska and back. Watch contact areas, thin edges, exposed surfaces after an actor moves, foreground masking and the first frames after a unit swap. Repeat with FSR and multisampling and check validation during shutdown.

## Reusing filtered visibility

Level and Cached reuse the final filtered signal after 16 frames of history. Each pixel checks its view depth, world normal and accumulated motion. A half pixel of travel or a surface change restarts sampling. The previous result is read before the variance pass reuses that work image. The history also distinguishes receivers in reach of animated instances. Cached keeps tracing those receivers live and rejects their history as soon as they leave the moving region. Full remains the reference. All modes invalidate history on a discontinuity, a unit change or a change to quality, depth mapping, sample count, radius or tracing mode.

On the same RX 7600 at Treneska spawn, with a 90 FPS cap, the 1440×1080 Ultra pass measured 2.69 ms before and 1.18 ms after in Level. Cached took 3.37 ms before and 1.21 ms after. The Cached run included a switch to 2× MSAA. These runs held two camera angles with a turn between them. Continuous camera motion, incoming geometry and subpixel jitter can require more updates. At half resolution unsupported thin surfaces still use per-pixel refinement.

## Shadows and indirect lighting

Directional shadows would need static visibility indexed by light direction and position. A moving occluder can cast a shadow much farther than the AO radius. A local receiver mask alone would miss those shadows. Retain per-direction visibility for the light and test dynamic blockers along that direction before applying direct light.

A scalar AO estimate discards direction, distance and material response. It cannot stand in for indirect radiance. A future indirect pass could share immutable level geometry or directional visibility, with separate invalidation for emitters, surface materials and lighting changes. Applying AO a second time to paths that already include visibility would darken the same occlusion twice.
