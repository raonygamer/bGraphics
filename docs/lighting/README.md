# Lighting on the USA disc

A lamp can have a textured case, an additive cone, a pool of light in a baked atlas and a particle effect. Counting each as a new point light would overlight the scene. Keep the evidence separate. The disc gives us visual effects and their placement. The native renderer also supports lights whose state exists only while the game runs.

## Campaign exposure

Run `python3 -B tools/lighting/ambient.py /path/to/Black_USA` to reproduce the campaign estimates in `assets/lighting/`. The offline pass samples unique P8 texels at triangle centroids using the last UV pair of class 1 and 8 vertices. It skips degenerate charts and the DXT1 Bridge backdrop. Pooled samples give each mission one exposure across its streaming boundaries.

The numbers estimate the response of a neutral grey surface in the subtractive material shader, `max(0, 1 - 2 * rgb) * alpha`. Averaging the 15th through 40th luminance percentiles estimates shade. Subtracting that from the 75th through 95th estimates directional contrast. Lamps and interior lighting still influence these bands. These values do not measure physical irradiance.

| Mission | P8 atlases | Samples | Shade RGB | Directional RGB |
| --- | ---: | ---: | --- | --- |
| Veblensk City Streets | 21 | 41,987 | 0.06286, 0.06338, 0.06333 | 0.17981, 0.17607, 0.16828 |
| Treneska Border Crossing | 54 | 136,780 | 0.07170, 0.07290, 0.07332 | 0.17900, 0.19272, 0.19873 |
| Naszran Foundry | 37 | 120,813 | 0.08880, 0.08979, 0.08855 | 0.21274, 0.20576, 0.18618 |
| Tivliz Asylum | 47 | 146,677 | 0.06185, 0.06282, 0.06348 | 0.15262, 0.15036, 0.14207 |
| Naszran Town | 64 | 191,862 | 0.02777, 0.02801, 0.02903 | 0.30077, 0.27889, 0.26891 |
| Vratska Dockyard | 57 | 162,174 | 0.05257, 0.05330, 0.05350 | 0.15826, 0.16352, 0.16146 |
| Graznei Bridge | 32 | 88,529 | 0.13245, 0.13117, 0.13186 | 0.32358, 0.28650, 0.23651 |
| Spetriniv Gulag | 38 | 103,549 | 0.05422, 0.05411, 0.05404 | 0.14267, 0.14000, 0.13474 |

Each mission takes its ambient light, sun or moon, atmosphere and bloom from the unit with the brightest combined ambient and directional light. Naszran Town uses unit 6. Tivliz Asylum has the same sky throughout, so it uses unit 5 for the strongest in-scattering. The other missions use unit 1. Placed lights and model overrides remain local to each unit. Naszran Town uses 158° at 31°, fitted to its matched views, because the prior estimate of its unit 1, 164° at 20°, darkened or overlit four of them. Treneska and Vratska keep one moon direction even where the visible moon billboard changes or is absent.

Sunlight takes its colour from its height. A lower sun crosses more air, which scatters blue light out first. The tint is the transmission through Kasten and Young's relative air mass, with vertical optical depths of 0.1418, 0.2131 and 0.3912 for red, green and blue. They cover Rayleigh scattering and aerosols at an Ångström turbidity of 0.05, integrated over a 5778 K spectrum, and treat sunlight above the atmosphere as white. Red is normalized to one, so `strength` still sets the intensity. Town's sun at 31° gives (1, 0.87, 0.62) and Spetriniv's at 48° gives (1, 0.91, 0.72). Smoke and dust can redden a real sun further. The two moonlit missions keep their measured tint, and so does a sun that follows the sky mesh.

Physical plausibility comes before matching the original. Its baked lightmaps brighten places that no source lights, and a traced image leaves those places darker. The ratios against the original are sanity bounds against blackouts, blowouts and regressions. Where real shadows move a view outside one, widen that bound and record the reason. Do not add lamps or ambient light to satisfy it.

Pooled estimates set the starting point. Units checked against the original at matched views carry their own exposure. Naszran Town's sunlit streets give the lowest pooled shade, 0.028. Its interior units 2 and 6 receive daylight only through openings, and the unit 4 sewer receives none. At twice that shade their darkest spawn views reached 0.38 to 0.45 of the original brightness. Units 2, 4 and 6 use ambient 0.14, 0.10 and 0.17, which puts every spawn view between 0.57 and 1.30.

The renderer uses twice the shade response for ambient light. The peak directional channel sets intensity at 2× for daylight and 0.65× for the two night missions. These gains are exposure choices. The renderer combines RGB irradiance from these sources, visible lamps and bounces before applying it to diffuse albedo. A cosine-weighted diffuse ray escaping above the horizon samples a sky distribution normalized to the measured shade. Where GI is off or outside its support, the receiver uses this distribution's integral instead. The sun or moon has its own visibility ray. The sky angles remain estimates.

The scene uses display-encoded UNORM textures. A gamma-two approximation makes multiplication by the square root of the linear gain equivalent to decoding the albedo, multiplying and encoding again. Both terms of the colour blend apply half that factor, allowing gains up to four in linear light without a colour copy. Dark materials stay dark under an intense lamp. Alpha still carries the reflection mask.

BLACK's display ramp at 0x176360 raises each channel to the power 1.2 and multiplies by 2.2, the channel gain, the transition fade and the picture brightness factor. At the reference settings, white reaches the display at a scene value of approximately 0.518. The lens uses that reference for the bloom threshold and the smooth highlight rolloff. It scatters the fraction `1 - exp(-strength)` of linear energy above the threshold. The composite removes that light from its source as it redistributes it across the image. The game still controls brightness, colour grading and fades.

The traced fixture tree treats light strength as intensity. Irradiance follows inverse square falloff, bounded at the effective source radius, and the diffuse response includes the Lambert factor of 1/π. The range limits the influence volume. The title's live lights supply their own attenuation. The scattering integral uses incident energy before the Lambert factor.

## Generate the catalog

Use Python 3.10 or later from the bGraphics root. Supply an extracted USA disc containing `default.xbe` and `levels/`.

```sh
python3 -B tools/lighting/catalog.py /path/to/Black_USA --output out/lighting
python3 -B tools/lighting/test_catalog.py
```

The reader expects the USA XBE with SHA-1 `c5bfed25449c8212d7a976f15246e87ead57713f`. It validates the direct light calls against that image and reads the level files without launching the game. Keep the generated catalog local under the ignored `out/` tree. The mod neither packages nor loads this research output.

`index.json` contains the revision, light call sites, attenuation coefficients and per-level counts. Each `level_NN.json` contains the units and the level-wide effects they share. Disc offsets are decimal byte offsets in the corresponding file. Dictionary keys are 16-digit hex strings. Use the level, unit, placement offset and part or draw offset together to distinguish repeated instances. For example, to find every placed flame and the colors of its individual layers in Treneska, run the following in the repository root.

```python
import json
from pathlib import Path

level = json.loads(Path("out/lighting/level_01.json").read_text())
for unit in level["units"]:
    for instance in unit["effects"]:
        effect = level["effect_templates"][instance["template"]]
        if effect["name"].startswith("FL_W_FIR_"):
            for layer in effect["layers"]:
                print(unit["unit"], instance["position"], layer["texture"], layer["rgba"])
```

## Coverage

The USA release has eight level directories. Their numeric IDs differ from campaign order. The table counts authored content across units, including content in units that cannot all be resident together.

| ID | Mission | Units | Baked atlases | Additive zone draws | Additive objects | FX templates | Placed FX | Notable evidence |
|---|---|---:|---:|---:|---:|---:|---:|---|
| 00 | Veblensk City Streets | 1 | 21 | 5 | 6 | 80 | 10 | Three bulb objects and eight fires |
| 01 | Treneska Border Crossing | 5 | 54 | 20 | 23 | 99 | 251 | 23 telescopic fixtures with 46 additive parts, 12 fires, 46 fairy effects, seven electrical effects |
| 03 | Naszran Foundry | 5 | 37 | 49 | 159 | 103 | 76 | Three fires and three molten effects, distant orange geometry with strength up to 5.5 |
| 04 | Tivliz Asylum | 7 | 47 | 20 | 95 | 88 | 27 | 80 lobby strip fixtures, four fairy effects |
| 05 | Naszran Town | 7 | 64 | 26 | 0 | 86 | 175 | Five post draws and two fires |
| 06 | Vratska Dockyard | 7 | 57 | 59 | 329 | 88 | 73 | Bulbs, metal lamps, four moon draws and 11 fires |
| 07 | Graznei Bridge | 3 | 33 | 48 | 6 | 81 | 90 | Six metal lamps, fog, drift and oil particles |
| 08 | Spetriniv Gulag | 7 | 38 | 78 | 69 | 96 | 56 | 47 lobby strip fixtures, 13 additional floodlight candidates and one fire |
| **Total** | | **42** | **351** | **305** | **687** | **721** | **758** | |

The extractor walked 4,615 zone batches, 3,704 unit model definitions, 7,626 placements and 3,178 particle layers. The additive objects contain 815 additive parts. Another 89 model placements and 59 zone draws match fixture texture names only. The stage and first-person files contributed 505 more model entries across 205 files. None of these matched the additive class or the fixture name filter. This check covers the model dictionaries, not every stage script or runtime-spawned effect.

## Reading the evidence

All positions use the game's Y-up world space, in game units conventionally treated as metres. Model positions are at the authored bind pose. A local effect frame is relative to the effect. A frame's forward axis is an orientation reference, which can differ from the direction of emission.

* **Baked illumination.** `baked_atlases` is keyed by texture offset within the unit. Classes 1 and 8 bind their first texture as the lightmap. The list of batch offsets identifies the contributing surfaces. The 350 P8 atlases have a base-mip RGBA mean in byte units including padding. The single DXT1 atlas in Bridge unit 03 has a null mean. Alpha follows baked shadows in the [legacy shadow study](https://github.com/raonygamer/blackout-legacy/blob/67c596eaa04f67719473208898898ef9eade6470/docs/research/sun-direction.md). The independent meaning of RGB remains unknown. Atlas means cannot identify a lamp or yield luminous intensity.
* **Additive geometry.** `zone_additive` and `objects[].additive` report the two authored RGBA vectors, including their unclamped alpha strengths, and the separate shader scalar. A single strip can contain many disconnected sheets. The 305 zone draws split into 4,983 components after ignoring degenerate joins and welding equal positions. Each component has bounds and a center. To estimate an axis, weight each edge vector by the change in summed RGB bytes. The length of the sum divided by the sum of lengths gives `gradient_agreement`. A ratio below 0.5 or a zero vector leaves `towards_brighter_vertices` null. This estimate points up the color gradient. A rim or sheet can give a coherent gradient without being a directional light.
* **Fixtures.** `objects` retains the placement, primary model ID, secondary key, frame forward and matched texture names. An empty `additive` array means the texture name alone matched. `zone_fixture_candidates` is the equivalent for zone geometry. The name filter in [geometry.py](../../tools/lighting/geometry.py) deliberately excludes generic references to beams, concrete and bright colors. Fixture geometry has no verified physical power, cone angle or falloff.
* **Effects.** `effects[].template` resolves into `effect_templates`. Its layers contain a local frame, texture name and color vectors. Templates can also refer to `effect_models`, where geometry is in model space. Smoke, dust and fog are included so that neighboring effects can be distinguished from fire, electrical sparks and flashes. Many templates have no explicit placement. The time, position, lifetime and instantaneous intensity of such effects depend on the running title.
* **Sky.** `moon_draws` measures the direction from the world origin to a visible mesh. Treneska's three moons differ by unit. Dockyard's four moon draws share a center near (-270.642, 383.631, 567.951). Separately, [directions.json](directions.json) records azimuth, elevation and confidence from the legacy shadow study, keyed by disc ID and unit. `sky_estimate` converts those estimates into vectors towards the light using `(cos(el) cos(az), sin(el), cos(el) sin(az))`. Angles are in degrees. For Dockyard the outdoor estimate applies to the four moon units. The remaining 17 units without a supported estimate retain null. These 25 directions are prior fits, not directions recovered from an explicit sun field. Gulag unit 01 has an especially uncertain elevation, with shadows near 48° and glows near 14°.

## Executable evidence

Addresses below are virtual addresses in the USA executable. See also [DiscLayouts.hpp](../../include/graphics/assets/DiscLayouts.hpp) and [MaterialUsage.cpp](../../src/assets/MaterialUsage.cpp) for the resource containers bGraphics uses.

| Path | Evidence in the title |
|---|---|
| Zone geometry | `0x1D3290` relocates Unit v24. Zones at +0x1C have count +0x90 and stride 48. `0x16130` resolves each 36-byte batch's parameter and material references against its zone. `0x1605D0` relocates each draw's indices. |
| Material binding | `0x146E0` and `0x157DB0` build the dispatch table. The two lightmap binders are `0x1714F0` and `0x171350`. Class 10 reaches `0x1706F0` and `0x16E850` via `0x173209`. The latter takes RGBA at +0x10 and +0x20, scales a vector by the scalar at +0x30, and uploads shader constants. An optional runtime multiplier can change the strengths. |
| Instanced geometry | `0x1D36AA` visits the placement table at +0x2C, count +0x92, stride 0x50, model key +0x40. `0x1640B0` resolves the model part table. `0x173740` selects part parameters. `0x1CBCA8` walks parent indices, and `0x1D9EB6` accesses model transforms. |
| Level effects | LevelDat v17 +0x350 references TIGR v33. `0x1EB650` passes Unit +0x34 and byte count +0x94 to `0x163E50`. `0x163F00` compares both halves of the key. `0x177F00` updates the two resident slots. The placement frame starts at +0x10 in each 0x130-byte record. |
| Particle styles | `0x164F84` indexes 0x34-byte layers. `0x164FD0` and `0x168729` resolve style data. Type 1 uses three float4 colors in a 224-byte record. Type 2 has four in a 192-byte record. `0x1766E2` looks up an optional model from the effect's +0x280 key. |

A material-relative guess loses data. In all 151 additive zone batches the space between the parameter base and the material is 64 bytes per draw. The observed draw loop at `0x17325A` passes a shared parameter pointer and a separate ordinal. `0x16E850` reads the base vectors directly. Five batches contain a total of 48 later records whose values differ from that base. The catalog retains those as `alternate_constants` by ordinal without assuming the renderer uploads them. Town unit 02 has a base scalar of 15 and an alternate of 25. The other four cases are Dockyard units 01, 03, 05 and 07. Neither scalar nor distance alone separates distant halos from local effects.

## Native runtime lighting

The two direct calls to `SetLight` at `0x26AE50` identify possible runtime sources. `LightEnable` at `0x26B210` controls active slots through calls at `0x46E59`, `0x46E79` and `0x46EC9`.

| Kind | Source and interpretation |
|---|---|
| Directional and ambient | `0x46A30` walks the current world's light list at +0x3C. Type 1 supplies RGBA from light +0x18 and direction from the parent frame's +0x20 axis, reaching the call at `0x46B21`. The other accepted entries contribute to the ambient sum at `0x46B35`. |
| Local | `0x46CB0` reads type +1, range +0x14, RGBA +0x18 and frame position +0x30. Type 0x80 is a point light. Types 0x81 and 0x82 are spots using frame direction +0x20. The call is at `0x46E25`. |
| Falloff and cones | Local attenuation coefficients are `(1, 0, 5 / range²)`. `0x432C0` converts the negative cosine at +0x28 to a half-angle. The outer angle is twice that in radians. The inner angle equals the outer for 0x81 and zero for 0x82. |

During campaign play the world pointer at `0x56A664` is null at the Naszran Foundry unit 1 and 5 spawns. The light passed to `SetLight` at `0x297BA0` keeps a zero diffuse colour and the direction (0, 0, 1). The list therefore supplies no sun direction for the units. This establishes what the renderer can consume. An offline scan cannot establish whether a slot is enabled in a particular draw, which light reaches a custom shader, or whether a level ever populates the world list. For an exact active-light inventory, capture those calls and the enabled slots alongside the relevant draw and resident unit IDs, including transitions, destruction and transient effects. No live light counts or photometric units are implied here.

## Breakable glass

Each unit's `glass_panes` array records the zone and pane offsets, group flags, face normal and world bounds. On the USA disc, offset 24 in each 48-byte zone points to a group relative to that zone. The group's first word gives the start of the 112-byte pane records relative to the same zone. The low half of the next word gives their count. The corner coordinates match the live 24-byte vertex stream for the glass combiner in Veblensk.

The 42 units contain 5,391 authored panes. Two panes in the same window may break independently. Painted windows and sky textures have no entry in this table. At runtime only the surviving triangles submitted for the current view can receive a reflection.

| Mission | Panes |
| --- | ---: |
| Veblensk City Streets | 725 |
| Treneska Border Crossing | 214 |
| Naszran Foundry | 1,560 |
| Tivliz Asylum | 665 |
| Naszran Town | 417 |
| Vratska Dockyard | 1,127 |
| Graznei Bridge | 76 |
| Spetriniv Gulag | 607 |

## Live lighting profiles

F7 → Ray Tracing edits the current unit. The Lights list sorts fixtures by distance when opened. Reopen it after moving. Each lamp has an ID within its unit. Adjust its gain, colour, radius and position, choose point or directed emission, or move it to the camera. A directed source also has azimuth, elevation and an inner half angle. Disable a light to keep its values. Add at Camera starts a white point source at the current view origin.

The next captured frame uses the current edits. The renderer refreshes affected lighting history without rebuilding the level acceleration structures. Bloom changes do not invalidate tracing history. A unit transition invalidates the old subtab selection. Go back to the root to edit the new unit. Session edits survive streaming out and back in.

Each packaged file in `assets/lighting/` supplies a version 1 profile for one of the 42 campaign units. User overrides live under `mods/data/bgraphics/lighting/level_03_unit_01.json` for Naszran Foundry unit 1, with the corresponding two-digit numbers for other units. Files use the disc level number and one-based unit number.

| Field | Meaning |
| --- | --- |
| `sky` | RGB ambient fill, source colour, strength, moon flag and angles in degrees. Azimuth runs from +X toward +Z, elevation toward +Y. Null angles use the resident sky mesh when present. A null colour gives a sun with angles the tint of its height. |
| `medium` | Relative density, scattering and absorption per metre, and Henyey–Greenstein anisotropy from −0.9 to 0.9. Positive values favour forward scattering. The medium is homogeneous within the active unit. |
| `models` | Optional table keyed by 16-digit hexadecimal model IDs. An entry supplies `strength` and optionally `colour` to all inferred instances of a fitting. A saved, explicit light list takes precedence. |
| `lights` | Null reconstructs fixtures from the player's level geometry. Save after lighting loads to materialize the complete list. An array replaces that unit's fixtures. An empty array deliberately removes them. Dynamic lights still follow the game. |
| Each light | World position in metres, RGB colour, linear strength, optional enabled flag, range, direction and cone_cosine. A zero direction is omnidirectional. Nonzero directions are normalized. Keep tube and spacing data for fluorescent fittings. |
| `lights[].object` | Optional placement ID within this unit. Use the 16 hexadecimal digits of the catalog's `secondary_key`, including leading zeros, as a JSON string. The model key identifies a shared asset and cannot distinguish instances. |
| `lights[].parts` | Optional 16-digit hexadecimal mask of emitting model parts. Requires `object`. Any surviving selected part keeps this light active. Without a mask the whole placement owns it. |
| `bloom` | Optional post-process strength, highlight threshold and filter radius. Zero strength skips the image capture and filter. Bloom uses resolved scene colour before the HUD. |

Fluorescent fittings use the two luminous tubes in model space, with exposed pairs emitting on both sides of their mounting plane. A zero cone cosine on a pair denotes a bare pair. The long axis sets the projected area and the short axis sets the separation plane. This includes fittings with only a short halo. `source_radius` records one tube’s radius. For the traced inverse-square path, the inferred intensity scales with the combined projected area, relative to the 16 cm diameter compact bulb in the same level. This estimates relative output from the meshes. No absolute photometry is available. Older tube entries with zero radius keep their supplied intensity.

Naszran Town places each bulb as a single-part `Glass1` model, a closed shell with a bounding radius of 0.12 to 0.15 m. The texture appears in no other mission. The renderer fits a spherical source to every such shell in a 24-byte class 0 or 2 stream. The unit profiles calibrate them against the original baked lighting. Six caged hand lamps in the unit 4 sewer light the wall around them. They use strength 0.4, which matches the mean of the original pool at the spawn views and keeps clipping near 1%. The seventh, `90cd9edc7d27ea00`, hangs above a dark ceiling, and the two bare bulbs in the unit 7 bunkers leave their rooms dark. These three use strength 0. Unit 3's five shells use the class 1 lightmapped stream and are not inferred.

Naszran Foundry's corridor and warehouse pendants, model `5b40858d17ce7c00` in units 4 and 5, pair an `Ms_ight1` bulb with an additive glow. Inferred at strength 1 they left the unit 4 corridor at 0.38 to 0.44 of the original brightness. The original corridor is lit warm by them. Both units use strength 10 with the incandescent colour (1, 0.82, 0.58) of the `Bulb` rule. This raises the unit 4 spawn views to 0.55 to 0.77 without clipping. Unit 2 is a sealed concrete room with a single ammo crate and no light-bearing geometry in it or in unit 3. The original's baked lighting brightens the far wall and ceiling without a source. Ambient cannot reproduce that: raising it to 0.26 lifts the spawn view from 0.57 to 0.70 of the original but the right and left views from 1.37 and 1.79 to 1.78 and 2.26. The spawn probe accepts 0.45 instead of 0.54, since FSR measures 0.49 there.

Inferred model lights carry their placement ID and emitting part mask. When the unit activates, the runtime links them to compact or compound instances. It reads component damage states before visibility and LOD selection. A missing or disabled owner, or the loss of the selected part, stops its light. A restored part can emit again. Static zone lights and custom entries without an ID remain independent.

The light editor shows the ID, mask and live source status. **Absent** means the owner is absent from the active world or has lost the emitting part. Area and camera visibility leave intact lights and their shadow geometry in place. **Off** is the separate, persistent editor switch. Saving while a fixture is broken preserves the authored state. For an older saved list without IDs, **Restore Defaults** recovers the inferred bindings. Back up custom edits before saving over that list.

Save Unit writes a temporary file and replaces the writable override only on success. Reload Unit validates the override off the frame thread and keeps the current settings on error. Restore Defaults applies the package settings and reconstructed fixtures in memory. Save explicitly to persist the reset.

For point lights, `source_radius` is the radius of the luminous surface in metres. It controls the apparent source size and the shadow penumbra. `range` controls the reach. A radius of zero gives a point sample. The editor exposes the radius under each point light. When importing an older list, reset the unit to infer source sizes from its meshes, then save to keep them.

The volume pass uses single scattering. Extinction is density times the sum of the two coefficients. The renderer attenuates the eye segment with exponential transmittance and integrates each local source over its intersection with the view ray. Sunlight and moonlight use visibility along the fitted direction. For diffuse skylight the renderer convolves the overcast sky distribution with the scattering phase function in Legendre bands. It traces directions on the upper hemisphere to measure visibility, weighted by phase. The ratio of visible to total weight equals one everywhere under a clear sky. This keeps the brightness of unoccluded air independent of the sampling pattern, including on the first moving frame. Solar visibility and local radiance accumulate separately. A sealed room receives no direct sky scattering. The renderer filters the scattering integral separately from surface lighting and combines both in linear light. Light on surfaces and in the air comes from the same emitters. Authored gradient shapes help infer fixture axes during loading. They supply no additional radiance to the volume pass. Smoke particles rendered by the game do not provide a 3D density field.

A bare fluorescent pair has two measured axes and a projected area. Light at a receiving point includes the projected width along the full length of each cylinder. For a point at radial distance r, the integral along the axis uses the primitive x / (r sqrt(r² + x²)). Visibility rays end on the side of the tube facing the point. A reflector changes the emitting plane and the angular distribution.

For a local beam the renderer first clips the eye segment to the light range and the forward cone. It splits the interval at closest approach and integrates attenuated radiance on each side. Four quadrature weights define a distribution of scattering distances. A 4×4 group of rays covers sixteen equal shares of that energy, interleaved with samples across the emitting aperture. This lets a blocker hide just one part of the integral. Neighbouring segments of similar depth contribute through a tent kernel that gives each share equal total weight on a flat surface. The cache stores the unfiltered result. Moving casters trigger new visibility rays. Their combined bounds can cover a whole room, so segments that still match the previous view retain up to four samples’ worth of weight for the sun and local lamps. A changed lamp resets the local estimate immediately. Newly exposed segments start without history.

For sustained fires the title supplies an effect pivot and a template name. The calibrated templates describe a distribution above that pivot. Measurements use the additive particles in world space, weighted by projected area, colour and opacity, including the distribution of energy inside the texture. Direct lighting samples the column in pairs across its width. Indirect lighting draws one sample per path. The volume integral uses the same distribution and range. The fire remains active independently of sprite visibility, so a barrel rim can block its lower part while light escapes above it or through a hole.

## Campaign regression captures

The camera routes in [scenes](../../tools/lighting/scenes) use disc level IDs and one-based units. Each view contains player X, Y, Z in metres followed by heading and pitch in radians. Use the same 16:9 viewport, FOV, weather, game state and render scale on each pass. Let the unit settle and the history converge before taking stills. Record a continuous walk for the named movement channels. Compare native resolution and upscaling in separate runs.

Where the route specifies `fixtures`, load the shipped profile on a clean test save and use **Save unit** in the lighting editor after extraction. Copy the resulting resolved profile into the unit capture directory as `lights.json`. These checks count the inferred source shapes and verify placement and part links independently of the visible camera. The local-light view checks whether those sources actually illuminate the scene. Keep the test save separate from normal play, since saving replaces automatic discovery with that list.

Place captures under `out/check/level_00_unit_01/windows/` and the corresponding directory for each view. For each required channel supply a binary RGB8 P6 file such as `local.ppm` and a sibling `local.json` containing the live `level`, `camera` and `scene` responses from the debug client, the active boolean `rt` setting and the numeric debug `mode`. Use `original` with RT disabled and lightmaps enabled, `rt` for the final image, and the pass names in [check.py](../../tools/lighting/check.py) for diagnostics. Downsample stills to 320×180 by area averaging. For scenes measuring a shadow grid, keep both `raw` and `shadows` at the same full output resolution (1920×1080 for the reference route). Movement files such as `rt.motion.ppm` contain consecutive 128×72 P6 frames at 12 Hz. For channels with a `stability` probe, use 320×180 at 12 Hz to preserve visible noise. Each such probe names a sky patch that stays clear during the walk and sets limits for spatial variation and its frame-to-frame change. The `grain` still probe uses the mean absolute four-neighbour residual. `grain-p99` checks its 99th percentile to catch a sharp boundary across otherwise smooth air. A separate luminance check prevents a missing atmosphere from passing. Keep game imagery outside the repository.

At the Treneska unit 2 truck, keep the view fixed towards the cab. Strafe from X = −201 m to −196 m and back at Z = 24 m. Record both the final view and scattering. The optional `minimum` for a motion channel is a lower bound on the mean luma of its rectangle in every frame. It catches a dark wedge sweeping across the firelight, even when the average for the whole walk looks right.

Each probe gives a channel, a left/top/right/bottom rectangle in percent, a measure and its accepted interval. The brightness measures use display luma from 0 to 255. `ratio` divides mean brightness by the same region in the original view. `blue-red` measures the mean difference between blue and red display values, so a night scene that loses its tint fails even with the same brightness. Two views have wider bounds because the shared sun shades them differently from the original's lightmaps: the right view of Naszran Foundry unit 3 accepts up to 2.8, and the spawn view of Naszran Town unit 6, an interior lit only through its openings, accepts down to 0.45. Contrast is the 95th minus the 5th percentile. For a grating, `stripe-contrast` measures the median peak-to-trough separation of adjacent bars identified in raw sunlight. `edge-width` counts partially lit pixels per transition, weighted most strongly at half coverage. This distinguishes gentle edge filtering from softened interiors or a binary, unfiltered edge. Clipping is the percentage of pixels at 250 or above. A scene must include both a matching original and a final RT capture. Missing passes, displaced cameras, wrong units, blackouts and transient exposure jumps fail the run. Inspect motion recordings separately for local shimmer, aliasing and trails that do not change average exposure.

```sh
python3 -B tools/lighting/test_check.py
python3 -B tools/lighting/check.py out/check --level 0 --unit 1
```
