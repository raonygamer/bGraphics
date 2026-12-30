# Regression test

`tools/regression/run.py` plays the same camera paths with several builds of bGraphics and compares what they show. Run it on every change to ray tracing, sampling, filtering or upscaling before the build is installed.

```sh
cmake --build out/build/linux-release --target bGraphics bGraphicsRecorder
tools/regression/run.py 0.26.52 out/build/linux-release/mods/bgraphics
```

The first build is the baseline, the last one known to be good. It may be a version installed in `bRunner/run/mods` or the folder of a built package. The others are judged against it. `--scenes vratska-fire,naszran-turn` limits the run to some scenes.

The test needs a disc image in `bRunner/run/game.iso`, gamescope, FFmpeg, PyTorch, [FLIP](https://github.com/NVlabs/flip) and [CGVQM](https://github.com/IntelLabs/cgvqm) in `/opt/cgvqm` or `CGVQM_PATH`. It runs on a headless display of its own with a private copy of the saves, and it refuses to start while any game runs.

## What it records

A test-only mod, `tools/regression/recorder`, plays every scene from the first tick of its stage, so that each recording shows the same game:

* After the stage clock resets, the recorder holds it while the unit loads. The lead starts when the unit is ready. The world then advances by a sixtieth of a second a frame, however fast the build draws.
* The particles and the weapons draw the same random numbers at each tick, so flames, smoke and bullet holes repeat.
* The recorder holds the trigger and the camera from fixed ticks on.

The stage is started over before each recording, which leaves nothing of the one before. Each scene is recorded twice:

* **In motion**: one frame for each step of the path, as a player sees it.
* **Settled**: the same steps, each held until the filters and the upscaler have settled, with the last frames averaged.

## What it judges

* **Noise** is the [CGVQM](https://github.com/IntelLabs/cgvqm) error between a build's pictures in motion and its own settled pictures. CGVQM was fitted to people's ratings of path tracing, denoising and upscaling artefacts. Boiling, ghosting, smearing and noise on uncovered surfaces raise it. A deliberate change of brightness or colour does not, since it is in both recordings.
* **Look** is the [FLIP](https://github.com/NVlabs/flip) error between a build's settled pictures and the baseline's. It finds changes to the picture itself, such as missing lights, patterns or a different brightness.

Both are measured in 16 tiles of the screen, so that a fault in one corner is not averaged away. The baseline is recorded a second time at the end. A build fails where a tile differs from the baseline by more than three times the difference between those two runs, or by more than a small fixed margin if that is larger.

A build that is meant to change the picture reports `look changed`. Look at the evidence, and use that build as the baseline from then on if the change is right.

`tivliz-blast` fires an RPG under the first bridge. Its flash changes every tick, so it records one moving sequence per run. The scorer subtracts the unlit wall and averages equal phases of the lamp grid. A standard deviation above two red levels out of 255 fails. It also checks the railing against the bright sky for dark streaks shorter than ten pixels. More than 0.2% of the patch affected in any peak frame fails. The wall must brighten by at least 100 levels and the sky must reach 245 for at least three frames. These absolute limits also report faults in the reference runs.

The same recording checks the sky above the bridge for a second silhouette behind moving debris. After a dark pixel clears, the scorer checks for a midtone at least 28 levels darker than the surrounding sky on both sides. More than 2.5% of cleared pixels with this trace fails. A run with fewer than 1,000 cleared pixels fails too, so omitting the particles cannot pass.

## Results

Everything goes to `out/regression/latest`. The previous results are kept under their date.

| File | Content |
| --- | --- |
| `report.json` | Every figure and verdict |
| `evidence/<build>/<scene>.mp4` | The baseline and the build in motion, side by side |
| `evidence/<build>/<scene>.png` | The tile that got worst, with CGVQM's error map below it |
| `evidence/<build>/<scene>-look.png` | The settled pictures that differ most, side by side |

Evidence is written only for failures. The raw pictures are deleted after scoring.

## Adding a scene

Add a view to `tools/regression/scenes.json` for every fault a player reports, together with the fix. `scenario` holds the arguments of the runtime's `scenario` command. `path` lists offsets from that view, spread evenly over the steps: metres right, up and forward, then radians of heading and pitch. `fire` holds the trigger for that many ticks before the path starts. `lead` changes the ticks from the stage's beginning to the path's, 900 by default, where a scene takes longer to place the player or to burn evenly. A stage's own start takes up to about 460 of them, and Veblensk stays black until after 900. A recording that begins or ends black fails.

Move the camera as fast as a player does, four to five metres a second. Surfaces that motion uncovers show the most noise, and a slow path uncovers few. Keep fires out of the view unless they are what is tested: they start when the player comes near, so their flames differ a little between runs and hide smaller changes.

For shaft noise, keep the slower Unit 3 turns as well. In `tivliz-skylight` watch the far wall above the railing. In `tivliz-shaft` the broken glass roof lights a diagonal strip across the dark wall. In `tivliz-ledge` watch the dim wall just below the bright opening. As the camera turns, the opening crosses a row of scattering rays. Light should stay above the ledge. In `tivliz-crosslight` the forklift crosses a fluorescent fixture. The small angular steps expose changes within a single scattering cell. With the camera stationary, the filter can converge on a single ray and hide the fault.

Three more slow turns separate thin geometry from changes in the light. In `treneska-grass` compare the moving blades with the tree line behind them. In `treneska-beam` watch the gaps between the leaves crossing the searchlight. A leaf beyond the light should receive the same beam as the sky behind it. In `vratska-docks` follow the distant posts and the cables against the sky. Compare `air-background` with `air-composite` to locate a flash before inspecting the upscaled picture.

The docks check follows a bright post across the moving picture. It averages three adjacent columns over the height of the test strip, then takes the brightest group. The median contrast against the strip must reach six green levels out of 255. The RMS second difference of that peak must stay below eight levels. This catches a post that vanishes or flashes even if the surrounding tile looks clean. A separate patch on the distant wall must change by at most two levels between settled camera steps. Holding each step lets the shadow history converge and exposes self-shadowing that motion can hide.
