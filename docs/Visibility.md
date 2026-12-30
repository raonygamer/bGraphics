# Reusing static visibility

The aim is to spend live rays on moving geometry and the surfaces it can affect. Use **Full** as the reference when testing **Cached**. Both modes trace the same level meshes, visible cutouts, skinned characters and rigid items submitted by the game. **Level** keeps the original static acceleration structures and the earlier draw boundary.

## AO heatmaps

Open **Ray Tracing → Debug View** with Ambient Occlusion on. The views instrument the main hemisphere queries at their actual sampling resolution. They exclude optional half-resolution edge refinement and the separate lighting passes. Normal rendering uses shaders compiled without counters and allocates no heatmap. The game can still apply colour correction, blur and HUD elements afterwards.

| View | How to read it |
| --- | --- |
| AO Traversal | Starts plus continuations of inline queries. Black at zero, cyan near two, yellow near seven and red at fifteen or more. This measures shader-visible work. Internal BVH node visits and execution time are unavailable here. |
| AO Alpha Tests | Cutout candidates tested, on the same logarithmic scale. |
| AO Cache Hit | Fraction of the estimate reused. Red means all new rays, green means full reuse, including a settled screen sample. An accumulating world cell shows the previous sample count divided by the updated count. |
| AO Rejection | Blue means settled and green means reprojected, brighter with stronger support. Grey marks reset, magenta outside the previous view, red depth mismatch, yellow normal mismatch and cyan missing or incompatible motion history. When multiple taps fail the colour shows the furthest test reached. |
| AO Rays | Actual query count after reuse and adaptive budgets, including short queries to recover surface normals. Black, blue, green, yellow and red denote zero through four or more rays. |

Cache and rejection views require the AO denoiser. Compare Full with Cached at the same camera angle. A turn or a unit change can expose new surfaces immediately.

## What can be reused

The cache holds a local estimate of the fraction of the hemisphere open to a finite radius. It is independent of brightness, light colour, the display resolution and the eventual AO strength. A streamed unit change or a change to the radius invalidates the estimates. The cache fills on demand, so turning a corner can cost as much as full tracing while newly visible cells converge.

Each of 4,194,304 slots uses a single atomic word. A fingerprint checks the quantized world-space ray origin, normal and cell size. The projected pixel footprint picks either the radius-limited cell size (up to 25 mm) or half that size. Even closer receivers trace independently. Two six-bit counters accumulate unblocked rays and the total ray count. A cell stops tracing at 60 samples. Competing writers can drop a sample or evict another cell. A tangent-plane offset varies the cell choice within a pixel's sampling sequence to reduce fixed grid edges. The table occupies 16 MiB on the device. It can briefly overlap a previous generation until the last frame using it retires.

All resident units share the same level structure. Each frame slot reuses an additional structure for animated triangles and a top-level structure referencing those and the level. The current draw's bone palette and projection place the triangles in world space. Three 4 KiB bit grids per frame slot mark two-metre cells near live geometry, changes to solids and cutouts, and swaying grass. Each moving actor invalidates its previous and current bounds individually. Wrapping the grid can mark extra cells for live tracing. A ray within reach of any actor tests the combined scene. Its result never enters the cache. This counts a direction blocked by both a wall and an actor once.

The level supplies static cutouts, including tree silhouettes, bushes and wire fences. Non-opaque ray candidates interpolate UVs and coverage, then test the bilinear opacity of the original texture. Tracing runs after the late world list so grass contributes to the depth buffer before lighting. Visible near trees and grass use the current draw's alpha reference. Clump translations, root weights and wind follow the same vertex math as motion reconstruction. The strip prefix limits the ray mesh to the current level of detail. For modulated draws the clump index and c2 fade the opacity independently of the wind weight. The cutout layout includes the fade interval. Bending alone leaves the atlas and opacity records intact.

## Resident scenery

At a frame boundary the title thread reads bFoundry’s regular banks and all earlier scenery. A generation follows each load when the game reuses a bank. Moving to an earlier area keeps the same meshes, model dictionaries and local lights, including the damage state of each lamp. The active gameplay unit still selects the sky, atmosphere and bloom. The renderer receives an owned snapshot and never follows a guest pointer.

Two descriptor banks each carry solid triangles and cutouts. Later units go to the bank with fewer opaque triangles to keep reflection hit indices compact. A directory resolves per-unit textures from a triangle number or a model surface address, so identical local texture numbers can name different pictures. The level structure uses four geometry indices regardless of how many units are present. A change of membership rebuilds the structure and uploads the affected bank. Camera motion alone does neither. Model structures remain shared while their own mesh is resident.

The device limits the number of level triangles and the storage range of each descriptor. Model coverage starts use 20 bits of the 24-bit instance tag. If a unit does not fit its usual bank, the renderer tries the other bank. When the full set exceeds capacity, it repacks the gameplay unit and its neighbour first, then keeps as much recent scenery as will fit. The log identifies any omitted meshes. The visibility mesh can still be used without optional material maps. Model surface offsets beyond the 23-bit word range lose their detailed shading.

## Earlier measurements

Until 0.27.4, the two original units each had separate structures for solids and cutouts. Naszran's painted hills surround the level, so the boxes of those structures did too, and every ray had to enter each of them, however short. Rebuilding the shared structure on a two-unit walk through Naszran took at most 3.2 ms of GPU time, once, against 2.7 ms with a structure for each unit.

The table compares median frame times on an RX 7600 under Linux, with FSR 3 Quality at 1920×1080 output, Ultra, Full tracing and every RT effect. Each version ran twice, and its two results lie within 0.07 ms.

| | 0.27.3 | 0.27.4 | Change |
|---|---:|---:|---:|
| Naszran Town, walking | 9.42 ms | 8.78 ms | −6.8% |
| Vratska Dockyard unit 6, still | 7.24 ms | 6.82 ms | −5.8% |
| Vratska Dockyard unit 6, firing | 8.13 ms | 7.64 ms | −6.0% |

Many of BLACK's textures hold 8-bit indices into a palette. Until 0.27.4 the ray scene did not read the palette. Cutouts with such a picture let every ray through, among them Naszran's hills and the dock buildings on Vratska's horizon, and surfaces with one reflected the same mid grey. Both now take the picture's own opacity and colour.

Naszran's trees draw one 256x256 picture of leaves on about 900 cards in the first unit alone. 68% of it is empty, so a ray through a crown stopped at card after card to read the mask. `assets/meshes/TreeHero.bin`, named after the game's `tree_hero1` and `tree_hero2` textures that share the mask, holds that picture as 487 triangles, which the hardware hits without a shader. When a unit loads, the mesh is cut to each shape the cards have, laid on every card and added to the solid triangles. Where a card fades out below the alpha reference, its triangles are left out. Only rays see the mesh. The game still draws its cards.

A mesh file holds little-endian values without padding: the picture's width and height, the 64-bit FNV-1a hash of its opacity bytes, the number of points and indices, the points as pairs of floats in picture coordinates, and the triangle list as 32-bit indices. A mesh replaces only the picture with its size and hash. Any other cutout, and any card that cannot be cut, keeps its mask.

Walking through Naszran Town on an RX 7600 with FSR 3 Quality, High ray tracing and Full tracing gave these mean frame times:

| Triangles for each picture | Leaves kept | Frame | Change |
| --- | --- | --- | --- |
| Masked cards | 100% | 13.79 ms | |
| 155 | 77% | 10.07 ms | -27.0% |
| 487 | 82% | 10.42 ms | -24.5% |
| 1,157 | 88% | 10.67 ms | -22.7% |
| 2,467 | 92% | 10.91 ms | -20.9% |
| 5,070 | 96% | 11.08 ms | -19.6% |

The mesh fills about as much area over holes as it loses at twigs and specks. The shadows differ in shape and have firmer edges. Views near the start of the mission measured 3% to 6% brighter, the street the same. Noise in motion did not increase in the regression test. The first unit takes 60 MB more video memory and 9 ms instead of 3 ms to read.

Where R8 linear filtering is available, the renderer uploads each distinct opacity plane in a batch once per layout. The right column, bottom row and lower right corner repeat the opposite edge. This lets one hardware sample reproduce wrapping even where two materials share an atlas. The live slot retains its image while grass vertices move. Unsupported formats, oversized layouts or allocation failures use the original four buffer reads. Linear interpolation precision depends on the device, so comparisons near the cutoff can differ by a fraction of one alpha step.

The grass vertex stream carries a clump index, wind weights, colour and UVs. It has no blade normals. Where a late pass sees these draws, visible clumps use the upward hemisphere for ambient visibility and incident light. Direct illumination is shared between the two sides of a blade. Reconstructing a normal from the flat card would change which side faces the ground as it bends. The depth stencil identifies the surviving grass pixels for both full-resolution tracing and thin-surface refinement. Visibility queries still test the actual animated cutouts in Full and Cached modes.

The first-person model and translucent particle draws stay outside the actor geometry. Near active fires, compound props also supply rigid parts from the streamed unit. Their damage states and joint transforms determine which parts cast shadows even outside the camera. The same part submitted by the game counts once. Other models outside the streamed mesh stop casting when the game culls them. Thin surfaces in the half-resolution refinement pass still use live queries. With lighting, Full or Cached active, the geometry and alignment views include live geometry. Orange marks solid models and green marks cutouts in the geometry view.

### Treneska terrain and moving specks

The USA disc has coarse class 15 batches in Treneska units 01 and 03. The bridge and terrain include overlapping detailed surfaces. Building both into the same visibility mesh placed a second surface above the forest floor. Ambient occlusion rays hit its underside on a fresh load even with shadows and GI disabled.

To check this, load the road beyond the tunnel and look from (−425, 12, 38) at heading −1.48 and pitch −0.113 radians. Compare **Alignment** with **Occlusion**. The red wedge across the ground matched the black wedge in AO. Omitting the distant batches removed 495 triangles from unit 03 and left the 28 cutout batches and 82 fixtures in place. At 1920×1080 with FSR 3 Quality, the share of pixels with all channels at or below 2 in the 511×72 region starting at (345, 488) fell from 99.1% to zero.

The floating specks use the `fairy` dictionary entry in both Treneska and Tivliz. Their 8×8 DXT3 mip chain has fingerprint `e4a85f84830e14af`. Matching the original image before particle tracking keeps the sprites visible without giving each one a 2.24 m point light. Other additive particles still reach the tracker.

The table compares 0.23.14 and 0.23.15 on a Radeon RX 7600 at (−488, 17.95, 242), with Ultra, Cached, all RT effects and FSR 3 Quality at 1920×1080. Values are medians of the last 35 frames at each fixed angle. Vulkan timestamps cover the RT passes only. The live light count excludes the fixed fixture tree.

| Heading, pitch in degrees | Live before | Live after | RT before | RT after |
| --- | ---: | ---: | ---: | ---: |
| 45, −3.4 | 3 | 3 | 4.73 ms | 4.36 ms |
| 135, 13.2 | 100 | 3 | 5.54 ms | 4.43 ms |
| 180, −3.4 | 72 | 3 | 7.45 ms | 6.34 ms |
| 225, −3.4 | 65 | 3 | 9.08 ms | 8.38 ms |
| 315, −3.4 | 5 | 3 | 7.01 ms | 7.11 ms |

The slowest angle still spent 3.38 ms tracing surface light and 3.09 ms preparing and tracing AO. Light count alone does not explain the cost of that view.

## Window beams and thin surfaces

The game draws some of its lighting with additive meshes. We classify these streams once when the unit loads. Directed strips identify beam shapes and can help aim nearby lamps. The Lightshafts option controls whether the game still draws those beams. Original Lighting controls broad static gradients, including the oversized atmospheric sheets in Naszran Foundry. The local light fitting distance does not limit this classification. Small bulb halos and untagged sky geometry remain visible.

The traced volume uses the same light sources as surface lighting. Scattering, absorption and density determine the contribution along the view ray. Visibility toward a source limits its contribution where geometry blocks the light.

The surface and air passes reconstruct lighting on the same pixel centres used for temporal reprojection. Thin fence wires can fall between all matching depth samples. Surface lighting fades toward the original surface as support falls. Air samples still contribute along the shared part of the view ray. The renderer applies ambient occlusion to surfaces before adding the scattered light.

The diffuse filter measures the distance to the plane at each lighting sample. Comparing view depths alone rejects alternating rows on the pavement near the Vratska Dockyard stairs. Sun visibility can use a depth match even when there is no reliable tangent. Narrow cell bars in Spetriniv use a camera-facing hemisphere for AO when neither side provides a tangent. A missing tangent used to brighten those pixels as they crossed the sampling grid.

### Railings at Vratska Dockyard

On High and Ultra, each 2 × 2 cell traces one surface sample. Taking the same corner in every cell can miss a whole post one pixel wide. The sample now alternates columns between cell rows and rows between cell columns. Every row and column in a 4 × 4 tile contains one sample, at the same location every frame. Reprojection, soft shadow filtering, the reflection and foreground resolves and shared AO rays all use that location. The air grid keeps its own spacing.

The four diffuse history samples around a projected point form a parallelogram. A horizontal step reverses the vertical shift and a vertical step reverses the horizontal shift. Reprojection chooses the two steps that enclose the point and computes bilinear weights along those edges. Choosing neighbours on a rectangular grid dropped bright samples partway through the Spetriniv lamp pan. At zero shift the same calculation gives ordinary bilinear weights.

The wall behind the cranes also flickered when the ray origin fell behind its own triangle. At 387 metres with a near plane of 8 cm, one step in 24-bit depth spans about 11 cm in view space, already more than the old 8 cm ceiling. The sun and surface lighting passes take the larger of the usual offset and three depth steps projected onto the surface normal. The old offset still wins close to the camera and at grazing angles.

A per-pixel sun ray already samples the solar disk. On a leaf or blade it filters the bilinear mask value over the projected pixel radius, keeping partial coverage at the cutout. Only the centre ray used for a whole lighting cell also integrates the spread of the disk and takes additional mask samples.

Between two rails, both two-pixel depth probes can land on the metal while the centre still sees pavement. The normal estimator first checks whether the immediate neighbours bracket the centre on a plane. With only one neighbour it bounds the slope by the projected width of a pixel. The lighting reconstruction normalizes a partially covered footprint so the pavement keeps its light along the rail.

On a single-sampled target, the AO and surface lighting composites estimate coverage across a depth step from its continuation in the adjacent rows or columns. They mix only the two lighting contributions. The source colour, sky, foreground mask and air pass stay separate. Multisampled targets already have individual depth samples. On a one-pixel strip, or across different receiver classes, keep each surface's own light.

For soft sky shadows the centre ray tests its footprint against the projected edges of the static triangle it hits. Near an edge four offsets on the receiver plane test whether another opaque face continues the silhouette. A fully covered surface keeps its blocker distance. A partially covered surface stores the blocked fraction in the direct cache, as do filtered opacity masks. A thin caster missed by all centre rays can still disappear. The filter cannot recover geometry absent from the acceleration structure.

For a repeatable camera sweep in unit 1, place the eye at (107.7, 9.2, 214.6), pitch −0.16 radians and heading −2.55 radians. Add a sine wave of amplitude 0.0004 radians to the heading over 64 game frames. At 1920 × 1080, inspect the 306 × 130 rectangle starting at (700, 420). It includes the diagonal bars, posts and stairs.

The table gives the root mean square of per-pixel temporal standard deviations in 8-bit luma, over 13 captures per setting on Linux. Lower values mean less variation. The camera and foliage move, so the measurement also includes real motion. Ultra quality, Cached tracing and the default SVGF filters were active with raster AA off.

| Effects | Native 0.23.13 | Native 0.23.14 | FSR 3 Quality 0.23.13 | FSR 3 Quality 0.23.14 |
| --- | ---: | ---: | ---: | ---: |
| AO | 2.55 | 2.41 | 1.75 | 1.65 |
| Shadows | 3.23 | 3.01 | 3.04 | 2.13 |
| AO and shadows | 3.88 | 3.43 | 2.91 | 2.42 |
| All RT effects | 4.05 | 3.57 | 3.17 | 2.62 |

On an RX 7600, the median GPU time of the surface composite changed from 0.442 to 0.490 ms and the AO composite from 0.067 to 0.067 ms over 160 native frames. The resolve adds no history buffer or rays. Subpixel openings can still disappear between raster samples.

## Measurements before live foliage

These are GPU timestamp medians on an RX 7600 in a headless Linux session. The output was 1920×1080, the scene 1440×1080, with native sampling, Ultra, 1.5 m reach, the Occlusion debug view and a 90 FPS cap. Each pair alternated modes in one session and included a camera turn. The first 30 samples per mode were excluded. The whole pass includes acceleration builds, guide generation, denoising and composition. It excludes other rendering work.

| Scene | Full rays | Cached rays | Full pass | Cached pass |
| --- | ---: | ---: | ---: | ---: |
| Treneska Border Crossing, spawn | 0.655 ms | 0.400 ms | 3.439 ms | 3.208 ms |
| Spetriniv Gulag, actor held close to the camera | 0.998 ms | 0.940 ms | 3.848 ms | 3.797 ms |

In the second test, four-frame means of the central 1440×780 area of the displayed debug view differed by 0.46 on an eight-bit scale on average. The 95th percentile was 1.42 and the 99th was 11.5. This comparison includes animation, sampling noise and temporal filtering. The two captures used different frames. In Treneska, moving foliage contributed substantial differences even between successive captures in the same mode. A still image comparison there cannot isolate cache error.

For regression checks, switch between the three modes near a character, move the camera, change radius and quality, and stream between units 1 and 3 in Treneska and back. Watch contact areas, thin edges, exposed surfaces after an actor moves, foreground masking and the first frames after a unit swap. Repeat with FSR and multisampling and check validation during shutdown.

## Sharing a diffuse ray

Share GI Rays is optional in the AO submenu. High and Ultra sample AO at every pixel and diffuse lighting on a two-pixel lattice. A fresh cosine-weighted bounce on the same receiver can answer one AO query when the bounce limit covers the AO radius. Grass with an upward guide and distant surfaces beyond the common ray bias keep independent samples. The count still includes the shared sample. This works with both filters and Cached tracing.

The sign of the scaled history age carries visibility for that frame only. Scaling by 256 is exact in binary16 for fresh ages in [1, 64]. Every history reader strips the marker before blending. No extra image or dispatch is required. The setting defaults off because the extra shader work outweighed the traversal savings on the RX 7600.

## Reusing filtered visibility

Level and Cached reuse the final filtered signal after 16 frames of history. Each pixel checks its view depth, world normal and accumulated motion. Reprojection follows the nearest previous texel. Residual drift accumulates up to half a pixel and each texel change charges at least a sixteenth of a pixel to that budget. A surface change restarts sampling. The previous result is read before the variance pass reuses that work image. The history also distinguishes receivers in reach of animated instances. Cached keeps tracing moving actors live and rejects their history as soon as they leave the moving region. Receivers in reach of grass test their depth and normal each frame. Disconnected strips mark separate areas. After convergence, one eighth of those workgroups refresh their rays each frame. Direct and indirect lighting retain the swept wind bounds for one rotation and check whether a light path can reach them. Newly exposed surfaces and moving models still update immediately. Full remains the reference. All modes invalidate history on a discontinuity, a unit change or a change to quality, depth mapping, sample count, radius or tracing mode.

On the same RX 7600 at Treneska spawn, with a 90 FPS cap, the 1440×1080 Ultra pass measured 2.69 ms before and 1.18 ms after in Level. Cached took 3.37 ms before and 1.21 ms after. The Cached run included a switch to 2× MSAA. These runs held two camera angles with a turn between them. Continuous camera motion, incoming geometry and subpixel jitter can require more updates. At half resolution unsupported thin surfaces still use per-pixel refinement.

## Visibility with live foliage

On an RX 7600 at Treneska spawn, the game submitted 7,850 live solid triangles and 24,980 live cutout triangles in addition to the streamed geometry. With Ultra, 1.5 m reach, native 1440×1080 scene sampling and 1920×1080 output, the complete AO pass gave these GPU timestamp medians. Each run held the same camera at a 90 FPS cap and switched from Level to Full, Cached, Full and Level. The first 35 frames after each switch were excluded. Other ray lighting was off.

| Sampling near foliage | First Full | Cached | Second Full |
| --- | ---: | ---: | ---: |
| All nearby receivers every frame | 6.69 ms | 6.87 ms | 6.70 ms |
| Staggered after convergence in Cached | 6.69 ms | 2.05 ms | 6.61 ms |

These are stationary-camera measurements. A camera move or disocclusion can require the full live query cost. The wind schedule does not change the Full reference.

## Shadows and indirect lighting

The surface pass traces towards the sky and each point or spot source. When a unit loads, compact bulbs at the narrow ends of gradient strips take the mean beam direction and the range of a placed lamp. The strips keep their authored lengths for the air pass. Windows without bulbs supply beams without creating local emitters. The air pass clips each sightline to the bright core of a projector before it integrates scattering. Its width follows the gradient mesh. The surface and bounce passes also receive light from the surrounding penumbra. A blocker between the receiver and a lamp removes that lamp's direct contribution. A separate cosine-weighted query gathers diffuse light at a secondary surface up to eight metres away. Upward misses also test the path to the sky. A surface hit uses the unit's material colour when available.

When direct shadows and indirect lighting run together, a separate RGBA16F image at the sampling resolution keeps the direct contribution and solar visibility. A change to a lamp or blocker replaces that contribution immediately. An unchanged cell keeps it. Either effect on its own needs no extra image.

The indirect history stores mean RGB, sample count and the second moment of luminance. Each refreshed cell takes one cosine-weighted sample. After reprojection consumes the previous frame, two variance-guided wavelet passes reuse its guide and radiance images as scratch space. The passes sample neighbours one and two cells apart, rejecting differences in surface normal, plane and luminance. Direct light joins the result after filtering. The next frame reads the unfiltered mean, so repeated passes do not spread light farther over time.

A receiver that motion has just uncovered, behind a moving object or at the edge of the screen, has no history. It starts from the settled receivers around it: twelve cells of the previous frame, up to 20 cells away, on the same plane with the same normal, weighted by age and distance. Their average counts as at most four frames, so the receiver's own paths soon replace it. Until a receiver reaches the history that moving cells keep, the first filter pass also reads 16 cells up to 12 away, with more weight for longer histories. Neither step traces a ray. Before both, one bounce path for each cell showed as dark blotches that followed the camera.

### Camera motion at Vratska Dockyard

The active gameplay unit selects a fixed sun or moon direction where the [lighting study](lighting/README.md) supplies an estimate. Preloading a neighbouring unit leaves that direction unchanged. When gameplay crosses the boundary, the renderer updates the light even if both meshes remain resident. The surface and air passes invalidate history when the direction or radiance changes.

Where there is no estimate, the renderer uses the nearest loaded sky disc. The direction to a disc can change as the camera moves, so history follows its world centre and radiance. If no disc is available, a fixed outdoor direction applies. Reprojection checks each receiver independently.

In unit 1, face the pipe and crates from (47.6, 4.55, 162) at heading −1.43 radians and zero pitch. In a diagnostic sweep the former exact direction comparison discarded history on all 187 frames with lateral motion and on 29 of 69 frames with rotation alone. The other history checks passed on all 256 frames.

### Fixtures and stair shadows

Tivliz Asylum unit 7 has a bank light at (−426.858, −3.507, 0.466). The unit file places it at byte offset 7699360. The model at offset 6813648 has separate lens and housing strips with 5 and 295 indices. The zone supplies the beams. Their bright ends lie inside the housing, so tracing from those ends made visibility depend on whether the camera submitted the housing. At (−420, −2.177, −12) with pitch 0.04, turning from heading −1.22 to −1.245 radians culled both draws.

The unit reader projects the bright ends onto the front plane of the bank light. The far ends stay in place. The air pass clips the visible eye segment to the taper of each beam before sampling. High and Ultra evaluate the unoccluded brightness at five positions along the clipped segment. The mean and variance of that distribution place three equally weighted visibility rays across the beam and the aperture. A tread blocking the bright centre used to remove most of the light in one step. It now blocks one third per sample. Low and Medium retain a single midpoint. Moving inside the beam keeps the sample in front of the camera.

To check the stairwell, use unit 7 at (−417, −2.175, −9) and pan from heading −1.4497 to −1.1857 radians and back. At native 1920×1080 with Ultra shadows and shafts, the reference used nine positions along the segment and three aperture samples at each position. The comparison used the 1200×640 region starting at (386, 140) in the recorded frames. Root mean square luma error fell from 1.64 to 1.45 at the first heading and from 1.68 to 1.46 at the second. These are capture comparisons at fixed poses. They include video compression.

On an RX 7600, alternating the two scattering shaders across 358 frames with Full tracing gave median GPU timestamps of 0.519 ms before and 0.515 ms after. The test used a 30 FPS cap and shared the GPU with another game instance. The difference is within run-to-run noise. The deployed shader still uses at most three visibility rays per beam, with no additional buffers or history.

The twin tube fixture has the opposite problem. Its gradient starts below the grille. For this model the reader uses the luminous mesh to locate both tubes above the crossbars. As the unit loads, `Cover::Fit` measures each enclosed pair's housing from the static zone triangles beside it: the rim of the opening, and the louvre bars when there are any. The bars of every strip in the campaign lie in one plane parallel to the tubes, so from any receiver they hide the same share of each tube, about a tenth. Their shadow is a constant factor, not a pattern. Sampling them with a few rays turns that constant into bands and moving cuts. The rim clips the visible span at the ends of the fitting. Across the tubes it covers part of the diameter, which gives a continuous penumbra without rays. A saved light profile takes the cover of the fitting at the same position.

The surface pass integrates each visible span in closed form, including the receiver's cosine. It takes one visibility ray per tube, two per fixture, as before. The ray ends at the rim, since the opening already accounts for everything behind it, and other casters still interrupt it. Lining surfaces inside the housing take the integral without a ray, since only the sockets separate them from the tubes. GI selects one point on one tube in proportion to its share, and the air pass integrates both spans at each step with one visibility ray. Pairs without a measured housing keep their beam lobe. Four samples per tube added GPU time throughout the cellblock, including areas with several overlapping fixtures, and still showed bands.

The measured opening spreads the light up to about 80 degrees from the fixture axis, where the former lobe ended near 34 degrees. More receivers, bounce hits, reflection hits and air samples are lit, and each of them traces its usual rays. The table gives GPU Timing medians in Tivliz unit 5 on an RX 7600 under Linux, at native 1920×1080 with Ultra, Full tracing, all RT effects and no MSAA. Each view was held still for 1.8 seconds, then panned for 2.7 seconds. Each cell is the mean of two alternating runs. Repeated runs of the same build agreed within 0.8%, apart from one 2.0% outlier. Only the surface lighting, scattering and reflection passes changed. The remaining passes changed by 0.02 ms or less. The reflection resolve gained about 0.05 to 0.1 ms in three views and lost 0.02 ms in the other.

| View | Traced passes 0.26.19 | 0.26.21 | Change | Surface lighting | Scattering | Reflection rays |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| P0 still | 12.42 ms | 13.82 ms | +11.3% | +0.33 ms | +0.64 ms | +0.35 ms |
| P0 pan | 13.00 ms | 14.37 ms | +10.5% | +0.32 ms | +0.66 ms | +0.30 ms |
| P2 still | 9.50 ms | 10.04 ms | +5.7% | +0.28 ms | +0.22 ms | +0.04 ms |
| P2 pan | 9.59 ms | 10.19 ms | +6.3% | +0.28 ms | +0.19 ms | +0.06 ms |
| P4 still | 11.41 ms | 12.26 ms | +7.4% | +0.35 ms | +0.26 ms | +0.17 ms |
| P4 pan | 11.58 ms | 12.45 ms | +7.5% | +0.34 ms | +0.28 ms | +0.19 ms |
| P7 still | 16.74 ms | 18.07 ms | +7.9% | +0.49 ms | +0.58 ms | +0.15 ms |
| P7 pan | 16.72 ms | 18.17 ms | +8.7% | +0.48 ms | +0.62 ms | +0.19 ms |

Replacing the tube integral at each air step with a point term recovered only 0.05 to 0.16 ms of the scattering increase. The remainder comes from the additional lit air and the visibility ray each lit sample traces.

### Diffuse lighting cost

Each secondary hit selects one local visibility ray with probability proportional to the incident luminance before occlusion. The estimate includes the inverse probability. Direct illumination tests each contributing source by default. During camera motion the renderer gathers the four nearest samples from the previous diffuse image, rejecting different depths and normals. The first and second moments share the same weights. Missing samples reduce the effective history length at newly exposed surfaces. Motion limits the history to 12 samples. Fully converged stationary cells can keep 32. Each 2×2 group samples all four quadrants of the diffuse domain. During the first few samples, the narrow filter trusts surface orientation and plane distance more than luminance.

In Spetriniv Gulag the stairs at the start of unit 2 and the large cellblock in unit 3 exercise different light sets. A Vulkan timestamp sweep in the intact cellblock at (−21, −16.4, −102), with heading 2.36 ± 0.26 radians and pitch −0.06, measured 21.46 ms of total RT work in 0.23.6 and 19.55 ms in 0.23.7. Limiting shafts to authored volumes reduced the median air pass from 5.64 to 3.69 ms. The combined surface lighting pass took 9.44 ms with GI and 1.89 ms with direct lighting alone. The test used an RX 7600 on Linux, native 1920×1080, Ultra and no MSAA. GPU pass times exclude the rest of the frame and do not describe combat spikes.

The following GPU timestamp medians cover lighting integration, filtering and composition in the Vratska Dockyard warehouse on an RX 7600. The scene used Ultra at 960×720 with a 60 FPS cap, no MSAA and no AO. Acceleration structure construction and unrelated rendering are excluded. Each run panned the camera and let it settle at the same view. The first column uses two bounce samples per refreshed cell and temporal accumulation alone. The second uses one sample and the two spatial passes. The last two columns show the cost once the cells have settled and stopped tracing.

| Lighting | Pan before | Pan after | Still before | Still after |
| --- | ---: | ---: | ---: | ---: |
| GI | 3.41 ms | 1.85 ms | 0.049 ms | 0.092 ms |
| GI and shadows | 4.16 ms | 2.67 ms | 0.053 ms | 0.096 ms |
| GI, shadows and shafts | 5.10 ms | 3.66 ms | 0.069 ms | 0.113 ms |

For GI alone the mean absolute difference between the first capture after the pan and the settled image fell from 0.49 to 0.25 on an eight-bit scale. Both captures averaged 35.5 over a 775×490 crop. This measures temporal stability at that view. It does not measure accuracy relative to a reference renderer.

Visibility along a view ray uses its own history. Each local volume is integrated on both sides of closest approach to the source. Visibility to the source is tested at the weighted centre of each interval. The sky integral stays separate so a flash can respond immediately without restarting sky samples.

A slow turn can reuse up to 31 previous samples of a scattering ray. The limit falls to seven as the projected centre of the ray travels from a quarter cell to one and a quarter cells. Translation counts twice because it also changes the origin. A squared depth error keeps similar endpoints on a sloped wall useful while still rejecting the first sample beyond the depth tolerance. Moving casters still shorten the disk and local histories. A change to the light itself still resets the local estimate immediately.

The air filter keeps the last resolved image separately from the ray samples. Three pairs of images rotate through the existing trace and filter passes. The filter reads the current samples and the last result, then writes over the previous ray samples once the trace has finished reading them. This costs one extra pair of RGBA16F images at the scattering resolution, or 900 KiB for a 1280×720 view with a four-pixel cell.

During a turn the filter projects each unjittered ray into the previous view. It reconstructs the distant radiance per unit opacity and the local lamp contribution separately. A bounded cubic reconstruction keeps the width of a shaft stable over repeated turns. A new surface, a change in radiance or too much camera translation rejects stale light. A lamp switching on or off invalidates its whole filter footprint in the same frame.

Local light samples move within the cell as well as along the ray. A bright opening behind a ledge can share a cell with the wall below it. At that edge the lamp filter uses the continuation of the wall to choose its brightness weights. The final resolve tests lamp depth more strictly than sky depth so the opening cannot light the near wall through the filter.

Each completed submission slot reuses matching opaque and coverage-tested acceleration structures independently. The top-level structure stays valid while both batches and the streamed world are unchanged. Vertex motion, appearance and removal invalidate affected receivers. Static filtered AO can settle beside an unchanged prop, while the world table excludes cells near all live meshes. Direct light changes affect the old and new emitter volumes immediately. Changes within bounce range queue a staggered update across four frames for converged workgroups. Wind refreshes converged lighting across eight frames.

### Foliage traversal during camera motion

In Treneska I replayed the same camera path through the forest, tunnel and hillside with all five lighting effects, ambient occlusion, Ultra, Cached and SVGF. The display was 1920×1080 at 100% scale without FSR. The times below are median GPU milliseconds inside the RT marker on an RX 7600. They exclude colour capture, post-processing and presentation. Each sweep lasted three to four seconds.

| Camera sweep | Indirect vertex reads | Packed triangle | Packed plus opacity tiles |
| --- | ---: | ---: | ---: |
| Forest near spawn | 23.40 | 22.91 | 23.04 |
| Tunnel | 12.92 | 12.80 | 12.91 |
| Hillside near (−488, 17, 242) | 9.83 | 9.61 | 9.58 |

The packed record trades 16 additional bytes per cutout triangle for three fewer dependent vertex loads. It retains all three UV pairs at full precision, the original opacity bytes, the material threshold and the same four bilinear taps. I also tested conservative min/max opacity tiles covering 4×4 samples and their wrapped border. Those added a dependent read and 6.25% plane storage with no consistent improvement, so the shipped shader uses the packed record alone. The tunnel is a useful control for run-to-run variation because the unit itself has no static cutouts.

### Irradiance across camera motion

Cached tracing with GI filtering uses two GPU banks of 524288 probes (16 MiB total). Each entry holds a tag for a 6.25 or 12.5 cm world cell, scale, orientation and plane, the frame number, RGB irradiance and a second luminance moment. Only the immediately preceding bank can supply a sample. Writers elect one publisher per slot. Aliases with a different tag miss. Missing storage support or a failed allocation leaves the screen history path available.

The moving camera can skip three of four bounce updates for matching, converged receivers. Direct visibility remains independent. Newly exposed geometry, untrusted normals, light changes and nearby motion keep their rays. The table is cleared on history breaks including stream changes. The same Treneska sweeps measured 9.52 to 8.32 ms for combined surface integration in the forest and 3.11 to 2.81 ms on the hillside. Total RT time in the tunnel went from 12.80 to 12.92 ms.

### AO ray budget

With Cached tracing, AO filtering and the preset ray count, the previous first and second moments can reduce a multi-ray estimate. The reprojected guide must agree on depth and normal, have at least eight frames of history and show both low variance and a near-unanimous visibility estimate. Motion and scheduled refreshes take priority. The sequence advances by the full preset count each frame. A manual count disables adaptation.

Median AO time on the moving Treneska routes changed from 6.76 to 6.65 ms in the forest, 2.16 to 1.84 ms in the tunnel and 2.73 to 2.53 ms on the hillside. The Naszran sewer sweep went from 2.80 to 2.63 ms. These figures include guide generation and exclude the denoiser.

Ultra traces one AO ray per pixel since 0.26.32, as High does; it keeps the longer five-step march. The temporal and wavelet filters recover the rest.

| Tivliz U5, native, FULL | 3 rays (ms) | 1 ray (ms) | Change |
| --- | ---: | ---: | ---: |
| View 0, panning | 10.45 | 9.58 | −8.3% |
| View 0, still | 10.57 | 9.67 | −8.5% |
| View 2, panning | 9.13 | 8.21 | −10.1% |
| View 2, still | 9.11 | 8.21 | −9.9% |
| View 4, panning | 10.94 | 9.93 | −9.2% |
| View 4, still | 10.83 | 9.94 | −8.2% |
| View 7, panning | 11.24 | 10.16 | −9.6% |
| View 7, still | 11.44 | 10.38 | −9.3% |

Each value is the mean of two paced runs in balanced order, and only the occlusion pass changed, from about 1.47 to 0.60 ms. Stills come out evenly 0.2 to 0.6% brighter, a slightly weaker occlusion, with no pattern in the difference. In the Veblensk pans grain rose by 0.6 to 0.9% natively and with FSR, against ±0.1% between two runs of the same build, and in play the difference was not visible.

### Direct visibility

In mixed lighting the direct image keeps the sun visibility separately from the local contribution. A changing lamp no longer forces a new sky ray. A bounce-only refresh keeps both terms. When a moving object's bounds intersect the bounce neighborhood, a tighter test checks the direct shadow paths. Displaced receivers still trace fresh visibility.

On Ultra outside Cached tracing, the sun is traced at every render pixel instead of on the lattice, whose cells then trace local lights alone. A shadow edge on the lattice stepped in two-pixel cells, which the upscaler enlarged to three output pixels. In 0.26.47, with zero softness, one R16F image held the obscured fraction of the sun for the composite, and the upscaler integrated the jittered edge of a point sun. With MSAA, a sample across a silhouette from the first sample takes the neighbouring pixel on its own surface.

The table gives medians at the benchmark view in Vratska Dockyard unit 6 on an RX 7600 under Linux, with FSR 3 Quality at 1920×1080 output, Ultra, Full tracing and every RT effect, against 0.26.46 in the same session. 0.26.47's pixel rays cost 0.31 ms at zero softness and 0.86 ms with a 0.12 ms penumbra pass at full softness. The lattice pass saved 0.08 and 0.28 ms.

| Frame time | 0.26.46 | 0.26.47 | Change |
|---|---|---|---|
| Still, zero softness | 8.62 ms | 8.78 ms | +1.9% |
| Reloading, zero softness | 9.93 ms | 10.13 ms | +2.0% |
| Still, full softness | 8.76 ms | 9.47 ms | +8.1% |
| Reloading, full softness | 10.09 ms | 10.84 ms | +7.4% |

That penumbra pass filtered the nearest blocker's range over a lattice step's reach, as the lattice does. It knew one blocker per pixel, so under overlapping or distant casters it drew the penumbra of the nearest alone. In the Veblensk test view it spread a rubble mound's shadow into a soft bulge that the disk does not cast. Since 0.26.48 each pixel's ray goes to one point of the solar disk, uniform in its area, and accepts its first hit. The points follow a low-discrepancy sequence that each pixel turns by its own offset, so a pixel's history covers the disk and neighbours carry independent errors. The occlusion's temporal, variance and wavelet programs integrate the samples with descriptor sets and constants of their own: 32 frames of history and three wavelet steps. Their storage takes 42 MiB at 1280×720. Near a moving caster, or under a held model, the newest sample keeps at least half the weight, as in the air.

A visibility signal has hard edges, which the occlusion's filter was not made for, so a flag in the effect constants changes three things for it. The upscaler moves the pixel grid by a subpixel jitter every frame, and bilinear resampling of the history under that jitter compounds into a blur of about 1.4 pixels, which turned a thin rod's shadow grey. Where all four bilinear taps are accepted, the history is resampled with a 4×4 Catmull-Rom kernel clamped to the range of those taps. Locking the history to whole pixels instead stepped the edges and lost history at silhouettes. A texel the variance pass cannot support from its neighbours keeps its own estimate rather than full variance, which had left white specks there. The history keeps the temporal result, not the first wavelet step: fed back, the wavelet lightened a thin shadow a little more every frame.

The first table compares the rods view in Veblensk City Streets unit 1 at full softness with 64 disk rays per pixel, unfiltered, in 8-bit levels of the final image. Flicker is the mean change between 16 still frames. The rod's shadow core reads 34 in the reference, 31 in 0.26.47 and 37 in 0.26.48. The second gives frame medians at the Tivliz benchmark view against 0.26.47 in the same session. At full softness the disk's ray costs 0.33 ms and its filters 0.56 ms, against 0.86 ms for 0.26.47's nearest-blocker ray and 0.12 ms for its penumbra pass. The zero-softness passes are unchanged, so their frame difference is run-to-run variation.

| Rods view, full softness | 0.26.47 | 0.26.48 | Change |
|---|---|---|---|
| Mean error against the reference | 1.52 | 1.49 | −2.0% |
| Error on the thin rod | 2.9 | 2.3 | −20.7% |
| Flicker | 0.265 | 0.267 | +0.8% |

| Frame time | 0.26.47 | 0.26.48 | Change |
|---|---|---|---|
| Still, zero softness | 8.91 ms | 8.76 ms | −1.7% |
| Reloading, zero softness | 10.27 ms | 10.18 ms | −0.9% |
| Still, full softness | 9.49 ms | 9.43 ms | −0.6% |
| Reloading, full softness | 10.86 ms | 10.92 ms | +0.6% |

Since 0.27.3 a surface turned away from the sun traces no ray to it: such a ray could only meet the surface it starts from. This needs a normal that is known for certain. Cards, which let light through their gaps, and receivers without a trusted normal still trace. Occlusion at every pixel takes the receivers the sun's trace has found this frame, so a normal that only a ray recovers costs one ray instead of two. The filters both signals share skip work that cannot change a value. A tile of the first wavelet step whose inputs are all equal and carry no variance returns them without reading its guides, and the history takes its sharp kernel only where its four nearest texels differ.

The table compares medians on a walk through Naszran Town on an RX 7600 under Linux, with FSR 3 Quality at 1920×1080 output, Ultra, Full tracing and every RT effect. Both versions ran twice in alternation, and each version's two frame times lie within 0.03 ms. Each figure is a median of its own, so the passes do not add up to the total.

| Naszran Town, walking | 0.27.2 | 0.27.3 | Change |
|---|---:|---:|---:|
| Sun rays | 0.90 ms | 0.48 ms | −46.0% |
| Occlusion rays | 1.00 ms | 0.87 ms | −13.2% |
| Sun's wavelet steps | 0.31 ms | 0.20 ms | −37.7% |
| Ray tracing | 8.20 ms | 7.67 ms | −6.5% |
| Frame time | 10.02 ms | 9.44 ms | −5.8% |

0.26.49 removed the Sun Softness setting and the point sun with it. The sun and moon keep their real angular radius of 0.00465 radians, the former 100%. The shadow maps' filter keeps its former default radius of two texels.

In the two fixed tunnel views this reduced median RT time from 7.68 to 7.44 ms and 8.88 to 8.49 ms. The moving tunnel sweep stayed near 12.5 ms. An earlier test reprojected direct light with an additional history image and four matching taps. It slowed the hillside sweep from 9.11 to 9.58 ms without improving the forest, so that path was dropped.

### Reflection hits

With single-sample native rendering, Cached tracing can reproject the previous hit into a steady view. Two banks of three R32U planes occupy 24 bytes per pixel in total (47.5 MiB at 1920×1080). Only the first plane is accessed for empty pixels. Receiver depth stays binary16, the response is rounded to eight bits and the octahedral normal retains both 16-bit axes. Distances from 2 mm to 120 m use four exponent and 16 fraction bits. Two reserved codes distinguish foliage from transient hits. Static units with over 524287 triangles bypass the cache. A clear record means no receiver. A valid record with zero distance means sky. A displaced hit expires on the next frame. The resolve always uses the current snapshot, lighting and visibility.

A hit on a surface that is also on screen takes its local light from the lighting cells of the same frame. Those cells hold the exact direct light of the visible receivers, traced before the reflection pass. The hit is projected to the screen and reads the 3×3 cells around it with the kernel the composite uses. Only cells on the plane of the hit count, with normals within about 26 degrees. Below 0.375 of the kernel's support the hit traces its own light, as does any hit off screen or behind other geometry. Ambient light and the sun ray are unchanged. The cells need Shadows, Global Illumination and its filter. With resampled lights the hits always trace their own light, because resampled light is noisy at each receiver.

Since 0.26.50 a hit that traces its own light draws one lamp in proportion to its unshadowed irradiance, as a diffuse bounce does, and traces one ray to it, weighted by the reciprocal of the selection probability. It traced a ray to every lamp in range before. The lamp's ray and the sun's share one traversal. The draw keeps the bounce's cut-off, which drops a lamp whose falloff and cosine fall below 0.001 whatever its colour, so reflected light from bright, distant lamps reads darker: on the lamp-lit reflections of the Vratska benchmark view the mean level fell from 46.4 to 41.8. The direct light's cut-off, scaled by the lamp's brightest channel, restored it, but in the shared draw it also raised that view's indirect light by 55%, and rays to distant lamps took back a third of the saving, so the bounce's cut-off stays. Frame-to-frame change on those reflections fell from 0.84 to 0.63 levels, and in the final image it stayed at 0.29.

| Vratska Dockyard unit 6, against 0.26.49 | 0.26.49 | 0.26.50 | Change |
|---|---|---|---|
| Frame, still | 9.36 ms | 8.77 ms | −6.3% |
| Frame, reloading | 10.78 ms | 9.93 ms | −7.9% |
| Reflection rays, still | 1.071 ms | 0.493 ms | −54.0% |
| Weapon reflection rays, reloading | 1.401 ms | 0.626 ms | −55.3% |

Depth or normal disagreement, a changed streamed unit, changed cutouts, a changed distance limit, a frame gap and dynamic blockers invalidate hits. A moving eye, fast turn, projection jitter, wind, MSAA or unavailable history storage takes the original per-sample path. A world without reflective draws needs neither the colour snapshot nor reflection dispatch. The Reflections diagnostic still draws an empty mask for such a frame.

On the Naszran Foundry sewer view, the median RT interval at rest changed from 3.90 to 3.38 ms. During translation it changed from 8.71 to 8.62 ms with the direct path selected. Both timings exclude video recording. The first prototype kept the cache active during translation. That added a resolve when most intersections had to be traced again.

### Light clustering

The fixture hierarchy bounds a shaft along its axis and across its widest end. Directed lamps with a forward cone keep the hemisphere facing the beam and a one-metre glow around the bulb. This trims branch overlap without changing the order of light selection or adding reads during shading. The CPU test compares traversal to a full scan over 601 lights and checks the occupied portions of parallel projectors. A GPU test with additional branch reads for normal-facing rejection took the warehouse side view from 6.30 to 6.59 ms. Those extra reads were removed.

### Variance and wavelet filtering

For a perspective projection, each pixel increment adds a constant vector to the view ray. SVGF projects the receiver normal onto those two increments and the centre ray once. A tap then needs its integer displacement and depth difference. This also avoids subtracting large world coordinates on distant terrain. The first pass classifies each tile on the GPU. Empty or fully converged tiles copy the signal without fetching a halo. Active tiles stage a 10 by 10 region in workgroup memory for each 8 by 8 output tile. The wider passes sample directly because their halos would cost more to load.

In the moving Treneska forest, tunnel and hillside sweeps the AO filter interval changed from 4.17, 2.57 and 2.70 ms to 3.04, 2.13 and 2.21 ms respectively. At rest the already converged tunnel still took about 1.49 ms.

The AO wavelet passes wider than one pixel read a checkerboard of their 5 by 5 kernel by default (SPARSE AO FILTER): 12 of the 25 taps, each weighted twice. Widths 2 and 8 take the even squares and widths 4 and 16 the odd ones, so the pattern alternates through the four passes and two consecutive passes together cover the full kernel. The one-pixel local pass takes every texel of a 3 by 3 kernel. It has to blend both parities of either axis, because every wider pass reads at even distances only, and the wider passes cover the rest of the reach its 5 by 5 kernel had.

A wide pass ends at a texel whose remaining noise is below half an 8-bit step. The cached modes ask for four frames of history before they trust that, and full tracing asks for 16. Right after a surface comes into view, a whole neighbourhood can miss a rare hit, and would otherwise be taken for fully open.

Both came with 0.27.5. The table compares medians on the walk through Naszran Town described above. Each version ran twice, and its two frame times lie within 0.05 ms.

| Naszran Town, walking | 0.27.4 | 0.27.5 | Change |
|---|---:|---:|---:|
| Occlusion's one-pixel pass | 0.21 ms | 0.10 ms | −55.6% |
| Occlusion's wider passes | 0.39 ms | 0.33 ms | −16.6% |
| Sun's wavelet passes | 0.20 ms | 0.14 ms | −26.3% |
| Frame time | 8.78 ms | 8.56 ms | −2.5% |

### One filter for occlusion and the sun

At Ultra with Full tracing, occlusion and the sun are both traced at every pixel from the same receivers. Until 0.27.5 each then ran a filter of its own, which read the same guides, found the same four texels of the previous frame and weighted the same neighbours. Since 0.27.6 occlusion is traced before the lighting composite, right after the sun, and one temporal pass, one variance pass and one first wavelet step filter the two together. Each signal keeps its own history length, blend, sharp kernel and edge stop, so the result is that of two filters. A receiver that only one of them covers, such as the first-person model or ground past the occlusion's reach, counts for that signal alone.

The wider wavelet steps stay apart. A texel that has settled leaves them early, and occlusion and the sun settle in different places. Filtering them together there cost as much as doing it twice. Estimating the variance of young receivers inside the first wavelet step, instead of in a pass of its own, was slower: 0.36 ms against 0.29 ms, because neighbouring tiles repeat the estimate along their borders.

The shared storage takes 74 MiB at 1280×720, where the two filters took 84 MiB. The separate filters remain for everything else: either effect alone, other qualities, Cached and Level tracing, MSAA, a manual number of wavelet passes, SPARSE AO FILTER off and the debug views.

The table compares medians on the walk through Naszran Town described above. 0.27.6 ran twice, with frame times of 8.27 and 8.31 ms. 0.27.5 ran four times in the same session, between 8.52 and 8.58 ms. The filters' row adds up the medians of their passes.

| Naszran Town, walking | 0.27.5 | 0.27.6 | Change |
|---|---:|---:|---:|
| Filters of occlusion and the sun | 1.11 ms | 0.94 ms | −15.0% |
| Occlusion rays | 0.78 ms | 0.73 ms | −6.8% |
| Ray tracing | 6.82 ms | 6.59 ms | −3.4% |
| Frame time | 8.56 ms | 8.29 ms | −3.2% |

The next table is the sparse filter's own, from before these changes.

| Tivliz U5, native, FULL, Ultra | Off (ms) | On (ms) | Change |
| --- | ---: | ---: | ---: |
| View 0, panning | 10.96 | 10.53 | −3.9% |
| View 0, still | 11.06 | 10.59 | −4.3% |
| View 2, panning | 9.61 | 9.10 | −5.4% |
| View 2, still | 9.60 | 9.10 | −5.1% |
| View 4, panning | 11.33 | 10.85 | −4.2% |
| View 4, still | 11.32 | 10.83 | −4.4% |
| View 7, panning | 11.71 | 11.16 | −4.7% |
| View 7, still | 11.96 | 11.44 | −4.4% |

Each value is the mean of two paced runs in balanced order. The four wide passes went from about 1.46 to 1.02 ms together, and no other pass moved by more than about 1%. On the Veblensk stills the mean absolute difference was 0.01 to 0.18 levels per view, below the 0.2 to 0.9 between two runs of the same build, and differences and overlays showed only scattered noise, evenly brighter and darker. The full regression routes passed natively and with FSR.

### Ray order

When tracing three AO rays, as a manual count can, each lane visits the sample with the highest sphere coordinate first. This aligns the traversal order within a wave. The loop still visits all three sample indices exactly once. Reordering the lanes of a GI workgroup by diffuse stratum also looked promising, but did not consistently help in the tunnel or on the hillside, so GI keeps the original pixel order.

The AO interval during the forest sweep changed from 6.58 to 6.42 ms. On the hillside it changed from 2.55 to 2.51 ms, though the median for the whole RT interval rose from 8.42 to 8.66 ms on that run. The tunnel AO interval stayed near 1.82 ms.

### Wind and acceleration inputs

A change in pose still updates vertex positions and rebuilds the moving cutout structure. A separate layout generation tracks the ordered mesh and opacity identities, strip lengths and cutoffs. Each retired submission slot can keep its packed face data, indices and opacity planes until that generation changes. A new allocation always requires a full upload. An unchanged bottom-level handle retains its device address.

A three-unit Treneska run hit that path on 1,360 of 1,554 live uploads, skipping 972 MiB of mapped writes over the run. A test build compared the resident indices and opacity planes byte for byte against the freshly assembled inputs. This saves host work. The forest acceleration interval on the GPU stayed near 0.22 ms.

### Air along a camera ray

The volume guide keeps track of the eye displacement and screen drift since the last integration. At a stride of four pixels or more, a projected sample can move less than 0.75 render pixels in total. A one-millimetre translation, a depth discontinuity, a changed emitter or an intersecting moving caster forces another integration. A moving camera that already exceeds the origin tolerance skips the history lookup.

To isolate scattering, the test kept AO active and disabled surface illumination and reflections. During a slow pan in the first Treneska unit, the median scattering interval changed from 1.12 to 0.84 ms. A fixed view took about 0.69 ms in both builds. Under translation both took about 1.12 ms.

### Query lifetime and occupancy

Shadow and AO calls execute sequentially within each invocation. Each helper uses one private query and initializes it for every traversal. This keeps inlining from creating a separate traversal stack for every call site. Since 0.26.23, the surface lighting pass shares a single query among normal recovery, the closest-hit bounce, the light and sun shadows and the sun's subpixel probes. RADV gives every query object its own stack in shared memory. Each traversal completes, and its committed hit is read, before the next one begins. The AO loop keeps its own accept-first query, because sharing it raised Occlusion from 64 to 80 registers.

Compiling the Vulkan compute pipelines with RADV on the RX 7600 produced these statistics. Subgroups per SIMD is the compiler's occupancy limit. Neither build spilled registers.

| Shader | Vector registers | Shared bytes per group | Subgroups per SIMD |
|---|---:|---:|---:|
| MixedProbes | 128 → 96 | 14,336 → 4,096 | 4 → 10 |
| Cached | 80 → 64 | 6,144 → 4,096 | 10 → 16 |
| Scattering | 96 → 96 | 6,144 → 4,096 | 10 → 10 |
| MixedMasked (0.26.23) | 128 → 112 | 8,192 → 4,096 | 8 → 9 |
| Scattering (0.26.24) | 128 → 112 | 8,192 → 4,096 | 8 → 9 |
| OcclusionMasked (0.26.25) | 80 → 64 | 4,096 → 4,096 | 12 → 16 |

In Tivliz Unit 5 at native 1080p Ultra with Full tracing, the 0.26.23 change reduced the mixed lighting dispatch by 9% to 18%. The median span of the traced passes fell by 3.6% to 5.3%, from 14.39 to 13.82 ms at P0, 10.16 to 9.62 ms at P2, 12.49 to 11.83 ms at P4 and 18.20 to 17.53 ms at P7 during pans. The rays are unchanged. Still frames differed from the base build by 0.20 to 0.46 of 255 on average, against 0.23 to 0.34 between two base runs, with brightness ratios of 1.0000 to 1.0004. In 0.26.24 the air pass shares the query too. Its light march first sets up both path segments of a source, then traces them, so the source is not held across the traversal. Scattering fell by 12% to 20% and the span by a further 0.6% to 2.3%. In 0.26.25 the reflection pass shades static and moving hits through one lighting call. Before, a moving hit was lit inside the intersection, so the pass held two copies of the light loop. RoughRays went from 78 to 47 KiB of code and its time fell by 1% to 9%, most where many lights reach the reflected surfaces. A moving hit's colour is no longer rounded to 8 bits before the 7-bit signal. AO and refinement trace normal recovery with constant flags, one traversal for alpha cards and one for solid geometry. With the choice made at run time, masked AO needed 80 registers instead of 64. OcclusionMasked fell by 6% to 9%. The lighting passes keep one traversal with run-time flags, because a second copy made Mixed 1.6% slower.

In 0.26.29 reflection hits on visible surfaces read the direct light of the lighting cells instead of tracing it again. The occlusion filter also replaces a power and a second exponential in each tap with multiplications. The span of the traced passes changed as follows, as the mean of two runs per build in the same test.

| View | Before | 0.26.29 | Change |
|---|---:|---:|---:|
| P0 still | 12.95 ms | 11.83 ms | −8.6% |
| P0 pan | 12.93 ms | 11.88 ms | −8.1% |
| P2 still | 9.78 ms | 9.70 ms | −0.8% |
| P4 still | 11.74 ms | 11.50 ms | −2.1% |
| P4 pan | 11.82 ms | 11.63 ms | −1.6% |
| P7 still | 16.86 ms | 15.90 ms | −5.7% |
| P7 pan | 16.90 ms | 15.56 ms | −7.9% |

The filter accounts for about 0.09 ms of it. No rays were added.

0.26.29 also takes one pair of shadow rays, instead of the preset's count, toward an emitter whose contribution at the receiver stays below 0.02. A fluorescent fixture that faint takes one ray for both halves of its tube. Such a light is too weak to show steps in its penumbra. Measured on top of the changes above:

| View | Still | Pan |
|---|---:|---:|
| P0 | −6.6% | −8.5% |
| P2 | −1.2% | −1.2% |
| P4 | −1.7% | −2.6% |
| P7 | −25.0% | −24.9% |

Still captures of Tivliz Units 5 and 7 differed by at most 0.034 of 255 in mean brightness. In Naszran Foundry Units 4 and 5 the mean absolute difference was at most 0.225 of 255. The difference in Naszran Town Unit 4 was no larger than between two captures of the same build. Frame-to-frame change during pans stayed within 1%.

From 0.24.8 to 0.24.11, median RT intervals during motion went from 20.04 to 13.91 ms in the forest, 11.71 to 7.91 in the tunnel, 8.66 to 6.52 on the hillside and 8.04 to 6.88 in the sewer. This comparison also includes the foliage upload and volumetric reuse changes. On the forest route the mixed lighting dispatch went from 8.29 to 3.84 ms.

### Visibility queries in 0.27.15

A point ray tests each cutout against its threshold and stops at the first accepted triangle. The sun still integrates partial coverage and finite emitters still use the nearest blocker where required. A single `Proceed` completes the normal and solid-edge queries because their flags either cull non-opaque triangles or force them opaque. This depends on the scene containing only triangles. If procedural geometry is added, revisit these queries.

The direct-light reservoir now takes the shadowed and unshadowed contributions from the same fixture evaluation. Both calculations use the same tube segments, attenuation and faint-light cutoff. A blocked segment counts toward the unshadowed total alone.

The Vulkan pipeline statistics below compare 0.27.14 with 0.27.15. These are static instruction counts. A loop may execute an instruction many times.

| Shader | RX 7600, RADV | Adreno 830 |
|---|---:|---:|
| ReservoirMixedMasked | 23,187 → 21,371 | 55,302 → 52,151 |
| MixedProbesMasked | 16,076 → 15,964 | 23,021 → 22,575 |
| OcclusionMasked | 2,707 → 2,668 | 4,396 → 4,268 |
| SunSamplesMasked | 2,127 → 2,126 | 3,452 → 3,363 |

Keep the cutout test inside a live query when checking changes to `Coverage.hlsli`. On Adreno 830, selecting the mask buffer and atlas at each load passed a standalone threshold test but changed 129,318 of 786,432 point-ray results inside traversal. Selecting the pair once per stream preserved every result. The comparison traced 256×192 rays through one, two or eight layers of triangles, covering resident and wind slots with atlas and packed opacity data. Point visibility, sun coverage and fixture lighting each matched 0.27.14 bit for bit on both GPUs.

On the RX 7600 the full RT interval changed by less than the spread of the reference runs in two paired checks. Each check ran 0.27.14, 0.27.15 twice, then 0.27.14 again, at 1920×1080 with FSR 3 Quality. The table averages frame-weighted half-second GPU medians over the camera path, excluding the lead-in and endpoints.

| Scene | First reference | First candidate | Second candidate | Last reference |
|---|---:|---:|---:|---:|
| Treneska turn | 8.075 ms | 8.074 ms | 7.962 ms | 7.987 ms |
| Tivliz turn | 4.813 ms | 4.861 ms | 4.854 ms | 4.874 ms |

### Dispatches and dependencies

AO now reconstructs its own guide, rounds it to the half precision used by the temporal filter and writes both the guide and visibility in one dispatch. At native 1080p this removes a separate dispatch, one intervening dependency and a 15.8 MiB guide read per frame. The logical read size does not imply that all of those bytes previously came from VRAM.

At frame entry, compute still waits for previous compute and fragment users of the shared fields. Each filter orders its output before the next compute pass. The final producers publish to the fragment stage. AO shares the initial dependency with lighting whenever both run. Distinct passes can overlap, so a timestamp interval between adjacent dispatches can include work from another stage.

### Moving camera checks

Linux, RX 7600, native 1920×1080, Ultra, Cached tracing, SVGF and all ray effects enabled. These numbers cover the GPU interval from RT scene work through the final composite. They exclude presentation, recording, colour capture and the remainder of the game. Compare the same camera paths across versions. Use the medians for typical cost and the 95th percentile for slower frames.

| Camera sweep | Earlier median / p95 (ms) | 0.24.12 median / p95 (ms) |
| --- | ---: | ---: |
| Treneska forest | 23.40 / 24.70 | 13.88 / 14.93 |
| Treneska tunnel | 12.92 / 13.70 | 7.93 / 8.62 |
| Treneska hillside | 9.83 / 11.52 | 6.38 / 7.40 |
| Naszran Foundry sewer | 6.88 / 7.14 | 6.72 / 7.05 |

The Treneska baseline is the first reflections build, 0.24.0. These views have no eligible reflective draws, so later versions skip the empty reflections pass. The sewer comparison isolates the last change against 0.24.11 with reflective receivers active. The initial sewer recording ran an encoder alongside the game, so it is excluded. These are short runs. Small differences can come from the timing of effects and other GPU activity.

### Independent geometry builds

Each retired slot can build its changed opaque and cutout triangle structures on a spare compute queue. Host writes finish before submission. The opacity atlas transfer and static world stay on the drawing queue. Drawing through the preceding scene runs independently, then the top-level build waits for the triangle structures before tracing. The drawing timeline retires both recordings. Devices without an available queue record the builds inline. An unchanged batch needs no build, and a frame with no independent work needs no extra submission.

In a 1920×1080 Ultra Cached Treneska test on the RX 7600, GPU timestamps covered the start of drawing or triangle building, whichever came first, through the end of drawing. This interval includes the RT passes and excludes presentation. The same build ran with the extra queue withheld for the serial reference. Initial tests with a single drawing submission and with two batches submitted together showed no overlap. Submitting earlier drawing before the compute work allowed the two queues to progress together.

| Forest view | Serial median / p95 (ms) | Parallel median / p95 (ms) | Median overlap (ms) |
| --- | ---: | ---: | ---: |
| Spawn | 6.68 / 6.95 | 6.56 / 6.83 | 0.22 |
| Trees | 4.08 / 4.23 | 3.98 / 4.12 | 0.16 |
| Camera sweep | 13.95 / 15.27 | 13.74 / 15.06 | 0.24 |

The queue intervals overlapped in 171 of 172 sampled frames during the sweep. Overlap includes contention for the same GPU. The reduction in elapsed time can be smaller than the overlap.

### ReSTIR direct lighting

**Ray Tracing → Shadows → ReSTIR DI** has two forms. With Cached tracing it samples groups of at least three dim fixed lights during camera movement. Strong lights, explosions and fires keep individual shadow queries. The shader weights candidates by their unoccluded contribution and merges the fresh draw with up to two draws from the previous frame, one at the projected receiver and one at a neighbour. It checks the contributor set, depth and normal, evaluates the weights at the new point and traces the selected shadow against current geometry. After movement stops, the next frame resolves sampled receivers exactly before caching them. The two 16-byte records per receiver cost 15.8 MiB at 960×540. On the RX 7600, moving through two Vratska Dockyard views at native 1080p Ultra, median RT time went from 7.60 to 7.81 ms and from 6.64 to 6.89 ms. The extra light selection and history traffic outweighed the saved rays there.

With Full or Level tracing and GI on, the option replaces the local light loop with one shadowed light per receiver. Every placed lamp enters a fresh weighted draw by its unoccluded brightness. Live sources keep exact queries in the direct image, since they change faster than history can follow: a flame with its pairs over the plume, and explosions, muzzle flashes, sparks and the game's own lights with one ray to the centre. A receiver reached by only one lamp skips the reuse, since the draw has no other outcome. Since 0.27.7 it takes one pair of rays at a moving point of the lamp, as every resampled receiver does. It took the preset's full set before, eight rays at Ultra. The fresh draw merges with the record of the projected receiver and of one previous-frame neighbour on the same plane. A reused record counts only while its emitter still reaches the receiver. The chosen light's shadow ray is traced against current geometry, and a shadowed choice is stored with zero weight so that the next frame does not keep drawing it. The result goes through the diffuse history and its filter with the bounce light, so the option requires GI filtering. Each receiver keeps one 16-byte record in each of two generations: 15.8 MiB at 960×540.

Tivliz Unit 5, RX 7600, native 1080p Ultra, Full tracing, median span of the traced passes:

| View | Off | ReSTIR DI | Change |
|---|---:|---:|---:|
| P0 pan | 14.39 ms | 13.71 ms | −4.7% |
| P0 still | 13.81 ms | 13.56 ms | −1.8% |
| P2 pan | 10.16 ms | 10.31 ms | +1.5% |
| P2 still | 10.03 ms | 10.19 ms | +1.6% |
| P4 pan | 12.49 ms | 12.80 ms | +2.5% |
| P4 still | 12.26 ms | 12.49 ms | +1.9% |
| P7 pan | 18.20 ms | 16.07 ms | −11.7% |
| P7 still | 18.09 ms | 15.98 ms | −11.7% |

The gain grows with the number of lights that reach a receiver: P7 faces the full tube array, while P2 and P4 see few fixtures. Still brightness against the exact loop was 0.988 to 1.000 of the reference. The small loss sits in penumbrae, where a shadowed choice briefly suppresses a partly visible light. Motion jitter in the same views dropped by 0.8% to 3.2%.

### Live light changes

Flames, explosions, muzzle flashes, sparks and the game's own lights come from the frame's live state, and most change every frame. Each keeps an identity while it moves or fades: the particle track that follows it, an effect's pool slot and start time, or the address of the game's light record. A particle track fades with the world's clock, as the sprites it follows do. Until 0.27.3 it faded in real time, so it went on fading while the world was paused, and two builds recorded with equal world steps showed different lights. A live light that moves or changes its radiance refreshes direct light within its reach. Only one that appears makes the stored bounce paths within its reach stale. It shortens the diffuse history there to its moving length, 12 frames by default, as do an explosion while it burns and a light that goes out.

Before 0.26.51 every change counted as a new light and cut the history to two frames. Firing at a dark wall while moving then showed about one GI sample per cell each frame, and the wall boiled. Live lights also joined the ReSTIR DI reservoirs, so their direct light sat in that history. Lighting them exactly costs one ray per lighting cell for each live light in reach, and only while it is lit. At the Tivliz Asylum unit 6 benchmark view the median traced time while firing and reloading stayed the same: 6.81 ms with 0.26.50 and 6.78 ms with 0.26.52, −0.3%. 0.26.51 skipped the lighting passes on most frames: two checks still expected the old size of the frame's light list, without the keys. 0.26.52 fixes them.

Since 0.27.11 the bounce light follows the live lights. From 0.26.51 to 0.27.10 a stored path kept the radiance it was found with while its light faded, so an explosion's bounce light went on rising after the blast and then faded slowly. Turning the camera uncovers receivers without history, which start from the true light. The same explosion therefore looked brighter or darker depending on how the camera moved. A path now records which live light lit its hit and how much of its radiance comes from that light. Each frame it is scaled by that light's radiance now over its radiance then. The paths around a receiver also give the change of their sum, and the diffuse history is scaled by it, between ½ and 2 a frame. This needs no further rays and no larger records.

The table shows the bounce light after a car explosion added to Tivliz Asylum, as a share of its true peak. The true light is the same step of the world held for 48 frames.

| Ticks after the blast | 6 | 15 | 30 | 45 | 60 |
|---|---:|---:|---:|---:|---:|
| True light | 91.0% | 30.8% | 8.8% | 4.7% | 3.8% |
| 0.27.10, camera still | 14.4% | 35.1% | 39.5% | 28.9% | 19.4% |
| 0.27.10, camera turning | 14.4% | 35.1% | 35.8% | 18.0% | 12.4% |
| 0.27.11, camera still | 25.9% | 18.3% | 8.1% | 4.9% | 4.0% |
| 0.27.11, camera turning | 26.0% | 18.3% | 8.3% | 5.5% | 4.5% |

At most it was 6.1 times too bright, and is now 1.08 times. Veblensk Bridge went from 2.1 to 1.05 times. The first tenth of a second stays too dark, since the history still blends the flash in over 12 frames.

The sprites of an explosion had two faults of their own. The tracker follows up to 128 clusters. Around the truck at Treneska's spawn the embers took every place before the fireball was drawn, so its puffs lit the scene only from views that showed fewer embers. A cluster that gives over twice the light of the weakest track now takes its place. The blast's light also ends after 1.5 seconds, while the puffs burn for about 2.4. They came back as new lights of up to 14 m range. The column of the fireball now belongs to the explosion for 2.5 seconds, and its puffs add no light. Embers and the flames on flying debris keep theirs.

### ReSTIR GI

**Ray Tracing → Global Illumination → Settings → ReSTIR GI** keeps each receiver's bounce path, the hit point, its normal and radiance, in two 16-byte records per generation, and reuses it the next frame and at neighbours. A fresh bounce ray is traced as before, in every other frame once the stored path is trusted (0.27.8, below). Its path merges with the projected receiver's stored path, weighted by its confidence, up to 20 frames. Only this temporal result is stored. Spatial winners are not stored: their reconnection Jacobian drifted upward over frames and caused white blowouts. Three previous-frame receivers within 10 lighting cells are then merged into the shaded result when they lie on the receiver's plane with a matching normal. The neighbour Jacobian is limited to the range ½ to 2, and paths shorter than 10 cm in either segment are discarded. Both limits removed sparkles on eaves and trunks. The reused path costs one extra visibility ray from the receiver to the stored hit, or toward the sky within the bounce reach for downward rays. An occluded path is shaded black, never replaced by a visible one, since replacement brightened the image by 29% to 72%.

The stored weight is not reduced when the path is occluded. Storing zero weight biased foliage strongly toward darkness, because random per-frame visibility, under wind, repeatedly empties the reservoirs. The remaining bias is local. In Treneska Unit 1, the GI view of the foliage was 11% darker at one view and 3% brighter at another. In the final image, the difference was 1.2% and 0.2%. Motion jitter in the GI view dropped by 2%, and the snow is visibly smoother.

Tivliz Unit 5, the same setup as above:

| View | Off | ReSTIR GI | Change |
|---|---:|---:|---:|
| P0 pan | 14.39 ms | 15.34 ms | +6.6% |
| P0 still | 13.81 ms | 14.84 ms | +7.4% |
| P2 pan | 10.16 ms | 11.27 ms | +11.0% |
| P2 still | 10.03 ms | 11.21 ms | +11.8% |
| P4 pan | 12.49 ms | 13.81 ms | +10.6% |
| P4 still | 12.26 ms | 13.67 ms | +11.5% |
| P7 pan | 18.20 ms | 19.23 ms | +5.7% |
| P7 still | 18.09 ms | 19.31 ms | +6.8% |

With both options, one lighting stage resamples bounce paths and lights:

| View | Off | Both | Change |
|---|---:|---:|---:|
| P0 pan | 14.39 ms | 14.91 ms | +3.6% |
| P0 still | 13.81 ms | 14.76 ms | +6.9% |
| P2 pan | 10.16 ms | 11.59 ms | +14.0% |
| P2 still | 10.03 ms | 11.47 ms | +14.4% |
| P4 pan | 12.49 ms | 14.12 ms | +13.0% |
| P4 still | 12.26 ms | 13.95 ms | +13.8% |
| P7 pan | 18.20 ms | 17.37 ms | −4.6% |
| P7 still | 18.09 ms | 17.26 ms | −4.6% |

Both options default to off. Without storage-buffer capacity, the ordinary paths remain active. GI reservoirs take 31.6 MiB at 960×540, and with ReSTIR DI 47.5 MiB.

### Rays for each lighting cell

With both options a cell's dearest parts are the light at the bounce's hit and the ray toward the drawn lamp. 0.27.7 takes fewer rays for each:

* A bounce's hit traced one ray to the lamp it drew and another to the sun. Now one ray goes to either, drawn by unshadowed brightness and weighted by the reciprocal of its probability. The weighted light is never brighter than the two together, so the draw adds no sparks.
* A cell in reach of a single lamp took the preset's full penumbra pattern, eight rays at Ultra. Now it takes one opposite pair at a point that moves over the lamp every frame, as every other cell does, and the diffuse history integrates the penumbra.

The figures are for one full turn on the spot in each area on an RX 7600, with FSR 3 Quality at 1920×1080, Ultra, Full tracing and every effect. 0.27.6 ran before and after, and its two frame times lie within 0.9%.

| Area | Pass, 0.27.6 | Pass, 0.27.7 | Change | Frame, 0.27.6 | Frame, 0.27.7 | Change |
|---|---:|---:|---:|---:|---:|---:|
| Vratska Dockyard unit 2 | 2.22 ms | 1.77 ms | −20.3% | 6.78 ms | 6.29 ms | −7.2% |
| Spetriniv Gulag unit 4 | 2.38 ms | 2.12 ms | −11.2% | 7.30 ms | 7.04 ms | −3.5% |
| Tivliz Asylum unit 5 | 1.38 ms | 1.30 ms | −5.6% | 6.24 ms | 6.17 ms | −1.2% |
| Treneska Border Crossing unit 5 | 1.99 ms | 2.00 ms | +0.7% | 8.55 ms | 8.57 ms | +0.1% |

Treneska's forest has no lamps in reach, so nothing changes there.

0.27.8 goes on from there:

* With ReSTIR GI, a cell whose stored path still lights it and has the confidence of at least four fresh paths traces a new one every other frame. In between it reuses its own and its neighbours' paths, whose visibility it still traces. An uncovered cell, one whose path went dark and one whose light changed trace a fresh path at once. Whole workgroups of 8×8 cells alternate. Alternating single cells saved half as much in Treneska's forest and nothing in the other three areas, since the lanes that rest wait for those that trace.
* A cell of the air takes four sun rays and two sky rays at Ultra, from eight and three. High takes three and two, from six and two, Medium two and one, from four and two. Low keeps its sky ray and takes one sun ray, from two. The rays stay spread over the path, and the air's history and filter integrate them.

Same setup, two runs of each build:

| Area | Lighting, 0.27.7 | Lighting, 0.27.8 | Change | Air, 0.27.7 | Air, 0.27.8 | Change | Frame, 0.27.7 | Frame, 0.27.8 | Change |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Treneska Border Crossing unit 5 | 1.98 ms | 1.88 ms | −5.3% | 0.90 ms | 0.59 ms | −35.0% | 8.55 ms | 7.96 ms | −6.9% |
| Spetriniv Gulag unit 4 | 2.12 ms | 1.95 ms | −8.3% | 0.44 ms | 0.37 ms | −16.8% | 7.05 ms | 6.71 ms | −4.8% |
| Vratska Dockyard unit 2 | 1.78 ms | 1.60 ms | −9.7% | 0.30 ms | 0.25 ms | −18.7% | 6.30 ms | 6.03 ms | −4.3% |
| Tivliz Asylum unit 5 | 1.30 ms | 1.15 ms | −11.8% | 0.23 ms | 0.17 ms | −25.4% | 6.15 ms | 5.95 ms | −3.3% |

Since 0.27.9 occlusion rests in the same way where it shares the sun's filter. A receiver with at least 16 frames of history traces its ray every other frame, in alternating workgroups. In between the temporal pass carries its value, moments and age over unchanged. Before it skips a ray, the trace puts the previous texel through the temporal filter's own test, so a receiver that loses its history always has a fresh sample. Occlusion that changes settles in twice the frames. The settled picture is about 0.7% darker than without it. Keeping the first wavelet step out of the history in resting frames, or stepping the ray sequence only in traced ones, did not change that.

| Area | Occlusion rays, 0.27.8 | Occlusion rays, 0.27.9 | Change | Frame, 0.27.8 | Frame, 0.27.9 | Change |
|---|---:|---:|---:|---:|---:|---:|
| Treneska Border Crossing unit 5 | 0.98 ms | 0.71 ms | −27.8% | 7.94 ms | 7.69 ms | −3.1% |
| Spetriniv Gulag unit 4 | 0.62 ms | 0.44 ms | −29.1% | 6.72 ms | 6.53 ms | −2.9% |
| Vratska Dockyard unit 2 | 0.49 ms | 0.35 ms | −28.3% | 6.04 ms | 5.88 ms | −2.7% |
| Tivliz Asylum unit 5 | 0.35 ms | 0.27 ms | −23.7% | 5.93 ms | 5.82 ms | −1.7% |

0.27.10 applies the idea to the lamps. With ReSTIR DI under full tracing, a cell with at least eight frames of history samples the lamps every other frame, in the frames in which its bounce rests. In between it repeats its last estimate: the stored lamp is shaded again where the cell is now, and keeps the visible share found a frame ago, which the record holds beside its confidence. That takes neither rays nor a walk over the lamps. A shadow that moves reaches such a cell one frame later. The occlusion that shares the sun's filter also leaves out the widest of its four wide wavelet steps.

| Area | Lighting, 0.27.9 | Lighting, 0.27.10 | Change | Wide steps, 0.27.9 | Wide steps, 0.27.10 | Change | Frame, 0.27.9 | Frame, 0.27.10 | Change |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Spetriniv Gulag unit 4 | 1.94 ms | 1.71 ms | −11.9% | 0.41 ms | 0.36 ms | −11.9% | 6.52 ms | 6.25 ms | −4.2% |
| Vratska Dockyard unit 2 | 1.60 ms | 1.42 ms | −11.8% | 0.42 ms | 0.36 ms | −13.7% | 5.89 ms | 5.66 ms | −3.9% |
| Tivliz Asylum unit 5 | 1.15 ms | 1.09 ms | −4.6% | 0.39 ms | 0.33 ms | −16.4% | 5.82 ms | 5.70 ms | −2.1% |
| Treneska Border Crossing unit 5 | 1.83 ms | 1.85 ms | +1.1% | 0.45 ms | 0.39 ms | −12.4% | 7.68 ms | 7.65 ms | −0.5% |

The forest has no lamps in reach, so the resting test costs its lighting pass about 0.02 to 0.08 ms there.

One ray at a reflection's hit, toward the lamp or the sun as for a bounce, was measured too. It saved 0.7% of the frame at most, so reflections keep both rays.

### Regression routes

The [regression test](Regression.md) covers fixed camera paths without a person watching. These routes cover what it does not.

* In Treneska Border Crossing, check the fuel tank at the Unit 1 spawn. The sign, ground and trees should pick up the flash even as the plume leaves the frame. The attached fire starts one second after the blast. The truck at (6.33, 1.95, 97.71) adds two secondary blasts. Compare with the three separate drum flashes in Naszran Town around (12, 0.4, −224).
* In Naszran Town, put the free camera at (−13, 2.794, −142) with zero pitch and a heading of 0.262 radians. Use FSR 3 Quality and High AO. Watch the pale ground between the grass and the churchyard stones with the camera still, then pan to 0.418 radians. Check for dark specks that repeat with the jitter pattern. Compare the Occlusion view with the final picture and repeat on Medium to exercise full-resolution refinement.
* In Vratska Dockyard, switch through Level, Full and Cached at the first railing. Change Ultra to Low, switch SVGF off and back on, and toggle each effect. In unit 2 start at (67.39, 5.07, 31.73) facing 3.06 radians. The nearby pipe and floor are useful for checking the near plane.
* In Naszran Foundry, compare the reflected image to the world at (200.8, 20.2, −8.43), then enter unit 2. At (−54, −5.3, 219), rotate and translate separately to test the transition between reuse and direct tracing. The camera crosses a railing on the wider translation.
* In Spetriniv Gulag, use the gate in unit 1 and the stairs in unit 2. Turn in front of the bars, check the reflections diagnostic, then compare Low and Ultra with 2× MSAA.

The Linux checks used isolated headless displays. The native Dockyard mode switches and Spetriniv MSAA run loaded the Khronos validation layer with synchronization validation enabled. Neither logged a validation error. Motion checks also covered FSR 3 Quality in both Dockyard units, with the 1280×720 scene upscaled to 1920×1080. Separate captures used the headless display’s PipeWire stream and VAAPI encoding.
