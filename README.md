# bGraphics

bGraphics is an optional [bFoundry](https://github.com/raonygamer/bFoundry) mod for [bRunner](https://github.com/raonygamer/bRunner). It adds FidelityFX Super Resolution, ray-traced ambient occlusion, shadows, reflections, one-bounce diffuse lighting and volumetric lighting, multisample and morphological anti-aliasing, anisotropic filtering, control of baked lighting and reload blur, and in-game HD texture generation with Real-ESRGAN. Players generate textures from their own mounted disc. The package contains the networks and their weights, with no game data or generated images.

## Install

Use the package for your operating system with bRunner 1.0.439 or newer and bFoundry `^1.1.287` with mod ABI 61. In **Mods**, choose **Import** and select `bgraphics@0.26.30.bmod`. Restart the game to load the mod. Alternatively, copy the built [bgraphics folder](out/build/linux-release/mods/bgraphics/) into the runner's mods directory before launch.

The mod links the Vulkan loader for ncnn. Generation needs a working Vulkan compute device. Drawing uses bRunner's renderer. Open **Options → Display → Graphics** in the main menu or while paused. The shared page lists **Texture Upscaler**, **Lightmaps**, **Lightshafts**, **Shaders** and **Ray Tracing**. Open **Settings** on Shaders to adjust raster ambient occlusion, MSAA, SMAA, AA UI, anisotropic filtering, draw distance and reload blur. Shaders starts on. Turning it off restores the game defaults without erasing those choices. **Rendering Preset** selects Custom (default), Shaders, Hybrid or Native. Use **Toggle** on a strength row to bypass the effect or restore its saved value. Left and right adjust strength. **Settings** opens its detail page. Shaders and Hybrid apply the surface, shadow and volumetric passes. Open the details of an effect to tune its sampling, reach or filtering. Directional lighting uses the resident map’s sun or moon, with two shadow cascades for opaque geometry and foliage cutouts.

The water, window and soft-particle effects draw on the original material passes. Water waves and reflections share the underlying scene. Disabling the wave effect restores both water passes. Disabling the smoke effect restores both opacity and intersection handling. Shadow maps remain active if directional shafts still need them. When both are off, caster buffers and maps retire with their last GPU frames. The ray scene retires once all ray effects and diagnostic views are off.

**Texture Upscaler** lets you enable upscaled textures, import a preset or choose one under **Presets**. To create your own cache, open **Advanced** on Windows or Linux. The first visit explains the cost. Choose **I Understand** to see the controls, or go back without starting anything.

**Ambient Occlusion** uses either the 16-tap SSAO pass or the three-slice GTAO estimator from Blackout Legacy. Both use a two-pass depth-aware filter. Open **Settings** on that row to change strength and radius. Ray-traced ambient occlusion takes precedence while enabled. Switching it off restores your previous choice.

**Local Lighting** uses the same world-space lights as ray tracing. Level fixtures form a spatial index when units stream in. Surface and volume queries skip branches outside their reach. The game supplies active device lights and the position and lifetime of fires, even when their sprites leave the screen. Sustained flames vary in brightness and colour on the game clock. Each source keeps its phase as the camera turns. Explosions use the active effect’s world position and start time, including fireballs attached to vehicles and fuel tanks. The follow-up fire starts on its own game timer. A fireball reaches full intensity in 75 ms and fades with a 270 ms time constant, even when the camera turns away. The light stays above the impact point so nearby objects cast shadows away from it. Overlapping sprites inside the plume contribute no extra light. Unrecognized effects retain sprite-based lighting. Small sparks retain the shorter response. **Local Light Fog** controls their scattering separately. The same emitter snapshot drives direct, indirect and volumetric ray lighting. Sprite measurements and tracking history retire when the last consumer switches off.

**MSAA** offers the sample counts supported by the device, up to 8×. **SMAA** uses luma edges and three passes with the [original SMAA lookup tables](assets/licenses/SMAA.txt). **AA UI** includes the foreground in anti-aliasing. All three start off. Changes take effect on the next frame.

## Temporal upscaling

Open **Display → Monitor → Upscaler** to select Off, Auto, FSR 3 or FSR 2. The setting starts off. Auto selects FSR 4 when the signed AMD Vulkan provider reports it on Windows. Otherwise it selects FSR 3. The menu skips unavailable choices. Press **Settings** for Quality and Sharpness. Render Scale follows the selected render height, Native AA uses the output height, and the remaining presets range from Quality to Ultra Performance. The scene keeps the fitted picture aspect at every preset. At 1920×1080 output, Quality renders 1280×720 and Native AA renders 1920×1080. FSR 2 and 3 use the same jitter cycle as the camera, calculated from the ratio of output to input pixel counts. The interface retains its own resolution.

FSR 2 and FSR 3 use the [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) compute passes. On Vulkan devices that support reading and writing storage images without a fixed shader format, FSR 3 stores colour, luminance history and masks in 16-bit floats to reduce memory traffic. Depth, motion vectors and shader arithmetic keep their full precision. Other devices use 32-bit storage. Windows packages also ship the signed AMD loader and upscaler under `assets/fidelityfx` with AMD’s notice in `assets/licenses/FidelityFX.md`. The FSR 4 path needs Vulkan 1.2 and an eligible adapter and driver. A failed FSR 4 context or dispatch returns to FSR 3. The mod reconstructs world motion from the camera and depth. A stencil bit follows visible first-person pixels so that leaves and other cutouts drawn later retain their camera motion. For skinned characters and first-person models it reprojects the visible triangles with the two most recent bone palettes. Grass uses the game’s per-tile clump offsets, wind direction and vertex weights. New blades at a distance transition only acquire motion once they appear in both frames. Items that use the reflective item program keep their own transforms as they drop and rotate. Ambiguous instances, newly visible meshes and other moving props retain the world or foreground estimate and can still leave trails. Changing resolution or algorithm discards the previous history.

**Frame Gen.** sits directly below Upscaler and starts off. Enable an upscaler first. Frame generation needs independent Vulkan queues. It runs during gameplay when the reconstructed picture fills the swapchain. Press **F2** to toggle and save the frame counter. The first number counts game frames. The **FG** number shows the total presentation rate only when the swapchain presents extra frames during the measurement interval. Menus without interpolation show just the game rate. Closing the swapchain logs both source frames and presentation requests. The monitor’s refresh rate and presentation mode determine how many are visible.

Linux and Windows run the same FidelityFX optical flow and frame interpolation passes on the renderer’s device. It uses the game’s depth, motion and HUD-free colour, then reads the composed picture for the HUD. The native path needs SDR, suitable compute subgroups, storage image formats and enough swapchain images to present in pairs. It skips an extra frame on a cut or when the next image is unavailable.

On Windows, an HDR10 surface or a device without the required native compute or presentation capabilities can use the signed AMD Vulkan frame generation provider if it supports linear compute derivatives. The signed provider has reported storage format mismatches in its optical flow and motion vector passes under validation. These can affect generated frames on that fallback path.

## Ray tracing

Ray tracing needs bRunner's Vulkan backend (Vulkan 1.1 or later) with compute, extended storage image formats, ray queries, acceleration structures and buffer device addresses. The driver must expose `VK_KHR_ray_query`, `VK_KHR_acceleration_structure`, `VK_KHR_deferred_host_operations`, `VK_KHR_buffer_device_address`, `VK_EXT_descriptor_indexing`, `VK_KHR_spirv_1_4` and `VK_KHR_shader_float_controls`. bRunner checks the driver's capabilities directly. The Vulkan version or GPU model alone cannot establish support.

Open **Display → Graphics → Ray Tracing**. Confirm or Left and Right change the switch. Press **Settings** (F on the keyboard or X on a standard Xbox layout) for **Quality**, **Tracing**, **Ambient Occlusion**, **Shadows**, **Global Illumination**, **Reflections**, **Volumetric Lighting**, **SVGF**, **Debug View** and **GPU Timing**. The selected setting has a short explanation above the controls. Press Settings on **Ambient Occlusion** to change strength, radius and rays per sample (Auto or 1–8), or on **Global Illumination** to change bounce distance (2–20 metres). **GPU Timing** writes device timestamps around each ray tracing pass to the log every half second: the monotonic time range, the frame count, the median and 95th percentile of the traced passes per frame, and the mean time of each pass. It reads results only after the frame has finished on the GPU, so it does not stall rendering.

Three optional sampling modes start off. **Ambient Occlusion → Share GI Rays** reuses compatible diffuse samples on High and Ultra with Cached tracing and both filters enabled. **Shadows → ReSTIR DI** needs the GI filter when GI is on. With GI, outside Cached, it traces one reused light per receiver instead of every light. Where many lights overlap, that saved up to 12% of traced time, and it cost up to 2.5% where few do. With Cached tracing, it samples groups of dim lights during movement. **Global Illumination → ReSTIR GI** reuses bounce paths from the previous frame and nearby receivers. It smooths GI in motion for one more ray per receiver, about 6% to 12% more traced time. Share GI Rays and the Cached form of ReSTIR DI can cost more than separate queries. The [measurements and test routes](docs/Visibility.md) explain when each mode applies.

The ambient occlusion pass ports the static-world ray tracing experiment from [Blackout RT](https://github.com/raonygamer/blackout-mods/tree/main/packages/blackout-rt). It needs a supported game revision and Vulkan ray queries. It starts off. Medium traces two rays per half-resolution texel and refines thin surfaces at full resolution. High and Ultra trace at full resolution. Where neighbouring depth samples disagree, a short ray checks the level mesh for the surface normal. This keeps distant ground from shadowing itself as the upscaler shifts the sampling pattern. The filter reprojects history between frames and uses depth, normals and variance to preserve edges.

* **Geometry** shows the triangles from the two streamed units in different colours. Purple marks opaque parts read from the live object pools. Orange marks geometry supplied by animated draws. Turquoise marks alpha-tested model parts such as grates and branches.
* **Alignment** compares ray hits with the game's depth. Green means agreement. Red marks a nearer ray hit, yellow a nearer raster surface and blue an unmatched raster surface.
* **Occlusion** shows filtered visibility before multiplication into the scene.
* **Reflections** isolates the reflected colour before blending. It is available when reflections are enabled.
* With AO on, **AO Traversal**, **AO Alpha Tests**, **AO Cache Hit**, **AO Rejection** and **AO Rays** show the work at each receiver. [Read the colour scales](docs/Visibility.md#ao-heatmaps).
* **Raw Shadows** and **Shadows** compare directional visibility before and after reconstruction. White means the receiver sees the light. **Sunlight** shows the coloured, cosine-weighted contribution of the sun or moon on the receiver. **Local Lights**, **Indirect Light** and **Scattering** isolate the corresponding radiance contributions.

Opaque rigid props use the component state and transforms of each active unit, including objects outside the camera frustum. Instances share one bottom-level acceleration structure per unique mesh until that unit unloads. Motion or damage changes the instances and invalidates the affected regions of the lighting cache. Rotating the camera alone leaves these placements intact. Alpha-tested model parts share opacity maps and UV records within the unit. Rays see through openings between wires and leaves, even after the raster draws leave the view.

Reflections and bounced light use the intersected model's material and surface orientation. Rigid placements share their geometry and surface data across instances. Animated draws use the posed triangles that built the current acceleration structure. Changes to the pose alone leave their index and texture streams intact. A missing small mip is generated from the base image in linear light. Moving hits are shaded again on the next frame, even when the camera stands still.

**Tracing** defaults to **Full** for new profiles and keeps sampling every frame. Saved selections are kept. **Cached** keeps live queries near moving objects, caches converged world-space visibility elsewhere and reuses stable direct shadows while indirect light converges. The visibility table costs 16 MiB and can save little in close quarters. With filtered GI, Cached also uses a 16 MiB world-space irradiance table when supported. It shares recent bounce estimates across camera motion, with fresh rays at changing lights and moving silhouettes. **Level** limits AO to static geometry, including cutouts. Level and Cached reuse filtered AO on stationary surfaces. Full and Cached include visible characters, rigid props, tree crowns and wind-driven grass in AO. All three modes use live geometry for lighting. The first-person model can receive light and reflections but stays out of the acceleration structures. The HUD is drawn separately. Lightmaps remain independently selectable.

**Jitter-Aware Cache** defaults to On under **Ray Tracing**. With an upscaler active, Level and Cached can reuse ambient visibility, shadows, indirect light and scattering when only the subpixel sample moves. The renderer checks the camera before reuse, then checks the current surface against the previous one. Reflections keep tracing the jittered rays. Switching this off restores normal reprojection and leaves FSR sampling enabled.

When jitter-aware caching is active, a refreshed direct shadow ray starts on the receiver plane at the unjittered pixel centre. The composite shifts the result back to the current sample. Disocclusion checks and indirect rays still use the sampled depth.

**Model LODs** defaults to Off during ray tracing. This keeps mesh and character detail at their nearest level while leaving culling, particle distance and terrain coverage alone. Turn it on to restore distance-based selection.

**Original Lighting** and **Original Reflections** control the game's contributions independently. With shadows or GI enabled, turning Original Lighting off removes broad static light gradients on surfaces and across the sky and lets the ray pass light opaque props, the first-person model and recognised depth-writing foliage. Blade edges retain the game’s alpha test and blend with the same unlit background before relighting. Small bulb halos can remain visible. Volumetric Lighting disables the original beam meshes by default. With Lightmaps off it also removes the remaining average atlas tint on supported scenery. Distance fog, particles and unrecognised materials keep their game shading. Turning Original Reflections off replaces spherical maps on supported models and glossy surfaces while RT reflections are active. Turning off the corresponding RT effects restores the game materials.

**Baked Light Reduction** softens painted highlights and shadows on reflective models when Original Lighting is off and Shadows or Global Illumination is on. It only reduces contrast shared by the base colour and the reflection mask. The original colour and lighting cannot be separated exactly. The default is 60%. Set it to 0% to keep the texture unchanged. The mask still controls reflection strength at every setting.

**SVGF** filters ambient occlusion and indirect light. Turn it off to inspect the unfiltered samples. Press Settings to switch each filter independently, adjust AO wavelet passes and set the history limits for AO, GI and GI in motion. Shorter histories respond more quickly but leave more noise.

The four lighting switches start off and work independently of ambient occlusion. They use the streamed world, visible animated models and rigid items. The sun or moon follows the [estimated direction](docs/lighting/README.md) for the active unit. Where no estimate is available, the renderer uses the nearest loaded sun or moon marker, then a fixed outdoor direction. Nearby sources include active game lights, bright particles and fixtures inferred from the connected glow and beam meshes of streamed areas and placed models. The gradient from a bright cap to a dim base gives the direction of a projector. Broad sky apertures do not become point lights. The test level uses live poses of the checkerboard floor and boxes.

* **Shadows** traces from receiving surfaces to the sky emitter and local lights. **Sun Softness** controls the apparent radius of the sun or moon. A nearby blocker casts a sharper shadow than a distant one. The shader filters wire and mesh shadows in their opacity textures and keeps a continuous sampling footprint on distant solids. Zero preserves the point-source edge. Bright fires and bursts cast softer shadows from a finite emitter. Twin fluorescent fixtures integrate both tubes through the measured opening and louvre of their housing, with one shadow ray per tube. It replaces the raster surface shadow and local lighting terms.
* **Global Illumination** follows a diffuse bounce up to eight metres by default and tests visibility at the hit. A small mip of each unit material supplies its average colour. Animated and unknown materials use a neutral approximation. A refreshed cell takes one cosine-weighted sample. Two variance-guided wavelet passes filter the bounce using surface normals and depth. Direct shadows remain separate. This replaces screen-space colour bounce.
* **Reflections** traces one specular ray per reflective receiver. Cached tracing can reuse the intersection during still or slow-turning views and always shades it with the current light and colour. Use Settings for strength, roughness and distance (10–120 metres). Roughness sets the reflection spread by material class and ray distance. Painted variations in reflection strength no longer change the surface finish. Only the reflected light is filtered. Set it to zero for mirror reflections without the extra signal buffer. Models use texture alpha for reflection strength. Glossy scenery multiplies texture alpha by vertex alpha, so Vratska’s cobbles reflect light only where the material allows it. The roughness filter skips rays whose contribution rounds to zero. Static hits interpolate the original diffuse UVs and sample a resident mip on both sides of the screen edge. Each unit retains up to 255 maps of at most 4,096 texels each with reflections enabled. Missing maps fall back to the average material colour. Dynamic and alpha-tested hits still use neutral materials. Sky and local lights update independently of the cached intersection. Breakable windows filter transmitted light with the original tint and opacity. The room behind the glass keeps its lighting and the nearest intact pane receives the reflection. Their original environment image and screen-space reflections return when RT reflections are disabled, subject to the shader settings. Painted windows have no separate pane. Water keeps its separate shader controls.
* **Volumetric Lighting** integrates scattered light along each view ray. The sun, local lamps and moving lights use the same world geometry for visibility. The active unit supplies particle density, scattering, absorption and anisotropy. Original beam meshes are disabled by default while this runs.

### Live lighting editor

Open **F7 → Ray Tracing** during a mission. Choose **Lights** for the nearest fixtures, **Sun and Sky** for direction and ambient light, **Atmosphere** for the medium, or **Bloom** for the camera effect. Use Left and Right to adjust a value. **Step** switches between normal and fine increments. Edits are visible during play. **Save Unit** persists them in the mod data directory. See [lighting profiles](docs/lighting/README.md#live-lighting-profiles) for the file format and reload behavior.


The surface and volume histories retire independently. Changing quality, streaming another unit, switching diagnostics or skipping a world frame resets the affected histories. Lights invalidate the areas inside their previous and current ranges. Moving geometry affects the receivers along its shadow and within bounce reach. The query tests leaf, grass and fence opacity at each candidate hit. Sky light and local light can pass through the holes. Blended particles and the first-person model stay outside the acceleration structures. Lighting baked directly into a diffuse texture remains part of the image. The **Lightmaps** control is independent.

The debug HTTP server can save [every pass surface of one frame](docs/Capture.md) for tests.

See [visibility reuse and measurements](docs/Visibility.md) for the limits of the cache and [lighting on the USA disc](docs/lighting/README.md) for the local catalog generator.

## Generate textures

1. For a quick first pass open **Texture Upscaler → Advanced → Network**, set **Scale** to **2X** and **Model** to **Fast**. The default **General** model is substantially slower. Its 2× and 3× outputs also use the 4× network, followed by reduction.
2. Return to **Advanced** and choose **Generate**. The progress row counts complete textures for the current settings. **ETA** estimates time left from the pixel count of missing textures and the speed of recent results, including background delays. It shows **Estimating** during warmup. You can play while generation runs. **Stop** finishes the current image. Choose Generate again to resume, including after restarting the game.
3. Switch **Use Upscaled Textures** off and on to compare with the originals. This keeps the files. To remove all generated variants choose **Advanced → Delete Cache** twice within four seconds.

The generation worker reads the same disc image or extracted folder as bRunner. It checks material bindings across containers before enlarging diffuse surfaces. Reflection masks use separate alpha correction. Unknown images, lightmaps and reflection maps retain their native detail. When an image is shared, a protected use excludes it from generation.

Completed images are published individually. Until a validated mip chain is ready, the title's own texture stays available. The GPU consumes the cached format directly. No inference runs on the draw thread.

## Controls

| Control | Effect |
| --- | --- |
| Lightshafts | Original beam meshes. Defaults to off with RT Volumetric Lighting and on otherwise. Each mode remembers its own switch. |
| Lightmaps | Defaults to off during ray tracing and on otherwise. Each mode remembers its own switch. Off removes baked contrast. With RT relighting active, supported scenery bypasses its atlas entirely. Other lightmapped draws use the atlas mean, excluding unused texels. |
| Draw Distance | Game default or 2×, 4×, 8×, 12× and 16×. Scales object, character and particle visibility. Scene initialization expands the draw queues for longer distances. |
| Reload blur | On by default. Available when the mod verifies both release-specific code sites. |
| Anisotropic Filtering | Game default at startup. Applies the selected ratio up to the device limit on linearly minified, mipmapped title textures. |
| Network | Select the general, anime or fast video model, output scale and optional eight-pass self-ensemble. |
| Cache | BC7 when supported, otherwise lossless BGRA8. Choose compression quality and whether to extend the chain to one texel. |
| Fidelity | Control how much of the original colour, alpha and reflection masks is restored after enlargement. |
| Performance | Choose GPU, tile size, rest between images and compression worker count. Full GPU use skips rest and allows larger automatic tiles. In Background mode a rest of 100% waits for the preceding image's processing time, up to two seconds. |

The per-mod data directory holds `settings.json` and `textures/`. Changing a model, scale, correction, mip or compression option selects the corresponding cache. Switching back reuses existing files. Scheduling changes share the same cache. **Restore Defaults** keeps generated files.

**Advanced → Export Cache** writes the selected texture recipe to `exports/<cache folder>.zip` in the mod data directory. You can export a partial set and generate missing images later. **Import Preset** checks the ZIP and adds missing textures without replacing local files. Open **Presets** and select the imported folder name to use its textures and restore its generation settings. GPU and worker preferences stay local. **Delete Cache** also removes imported textures and their list entries. Exported ZIP files remain available.

## Build

Shader compilation uses `glslc` and the DirectX Shader Compiler. If CMake cannot find `dxc`, it fetches a pinned compiler for x64 Linux or Windows build hosts and verifies the download.

Use C++23, CMake 3.25 or later, Ninja, a Vulkan development SDK and `glslangValidator`. Use [bRunner 8fbe4d5](https://github.com/raonygamer/bRunner/commit/8fbe4d5) or newer for the late world draw list. Place the recursive checkout in the sibling directory or pass `-DBRUNNER_SOURCE_DIR=<checkout>` at configuration. Initialize only the upstream submodules needed for inference.

```sh
git submodule update --init vendor/Real-ESRGAN-ncnn-vulkan
git -C vendor/Real-ESRGAN-ncnn-vulkan -c url.https://github.com/.insteadOf=git@github.com: submodule update --init src/ncnn
git -C vendor/Real-ESRGAN-ncnn-vulkan/src/ncnn submodule update --init glslang
cmake --preset linux-release
cmake --build --preset linux-release --target bGraphics bGraphicsTests -j "$(( $(nproc) * 4 / 5 ))"
ctest --test-dir out/build/linux-release --output-on-failure
bash tools/format.sh --check
doxygen Doxyfile
```

The [Real-ESRGAN fork](https://github.com/raonygamer/Real-ESRGAN-ncnn-vulkan) adds a switch for tile progress on stderr. bGraphics switches it off because the Texture Upscaler page already reports generation progress. Model loading and inference errors remain visible.

The Windows preset is `windows-release`. Use the matching bRunner toolchain and Vulkan SDK. CMake downloads the pinned bc7enc source and checks the upstream weight archive by SHA-256. `BGRAPHICS_MODELS_URL` also accepts a local copy of that archive. The [build recipe](cmake/Inference.cmake) packages five models and the associated licenses. The build produces a platform-specific archive in the preset build directory and a loose mod in the bFoundry mods output directory.

To cross-compile for Windows x64 on Linux, set `XWIN_ROOT` to the directory produced by `xwin splat` and put LLVM's `llvm-dlltool` on PATH. The build uses bRunner's Vulkan headers to produce an import library for the Windows Vulkan loader. From a sibling checkout of bGraphics, run

```sh
cmake --preset windows-release -DCMAKE_TOOLCHAIN_FILE="$PWD/../bRunner/cmake/toolchains/xwin.cmake"
cmake --build --preset windows-release --target bGraphics bGraphicsTests -j "$(( $(nproc) * 4 / 5 ))"
```

## Source and licenses

The [disc catalog](src/assets/Catalog.cpp), [generation worker](src/Streaming.cpp), [texture provider](src/TextureSource.cpp) and [settings](src/Settings.cpp) belong to this module. The material classification, reconstruction and compression paths build on the former Blackout runtime and texture upscaler. The mod is [GPL-3.0-only](LICENSE). The package includes license notices for Real-ESRGAN weights, Real-ESRGAN-ncnn-vulkan, ncnn, glslang, FidelityFX, Vulkan-Headers and bc7enc under `assets/licenses/`.
