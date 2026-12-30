#!/usr/bin/env python3
"""Judge the recordings of run.py with the metrics graphics research uses for rendered pictures.

Noise: CGVQM compares each build's pictures in motion with its own settled pictures of the same views, so it sees boiling,
ghosting, smearing and what uncovered surfaces show, whatever the build's look. Look: FLIP compares the settled pictures
with the baseline's. Both are taken per tile and judged against the difference between two runs of the baseline.

    tools/regression/score.py out/regression/latest
"""

import argparse
import json
import os
import pathlib
import subprocess
import sys

import flip_evaluator
import numpy
import torch

CGVQM = pathlib.Path(os.environ.get("CGVQM_PATH", "/opt/cgvqm"))
sys.path.insert(0, str(CGVQM))
import cgvqm  # noqa: E402
from utils import resnet18, utils  # noqa: E402

TILES = 4      # Per side, as CGVQM divides a video by default.
CLIP = 30      # Pictures per clip, as CGVQM divides a video by default.
STILLS = 10    # Every so many pictures FLIP compares.
FACTOR = 3     # Times the baseline's own spread a build may differ by.
NOISE = 1.0    # CGVQM points, of 100, a tile may always lose.
LOOK = 0.01    # Mean FLIP error, of 1, a tile may always have.


def load():
    """Load CGVQM-2, the variant with the finer error maps, the way run_cgvqm does."""
    model = resnet18.r3d_18(weights=resnet18.R3D_18_Weights.DEFAULT)
    model.__class__ = cgvqm.CGVQM
    model.init_weights(str(CGVQM / "weights/cgvqm-2.pickle"), num_layers=3)
    return model.eval()


def pictures(folder, scene, part):
    """Map the recorded pictures of a scene."""
    size = json.loads((folder / "recordings.json").read_text())[scene]
    return numpy.memmap(folder / f"{scene}.{part}.rgb", numpy.uint8, "r").reshape(-1, size["height"], size["width"], 3)


def tiles(height, width):
    """Return the corner of every tile and their size."""
    tall, wide = height // TILES, width // TILES
    return [(row * tall, column * wide) for row in range(TILES) for column in range(TILES)], (tall, wide)


def prepare(clip):
    """Turn pictures into the network's input."""
    return utils.preprocess(torch.from_numpy(numpy.ascontiguousarray(clip)).permute(0, 3, 1, 2).contiguous()).unsqueeze(0)


def compare(model, motion, settled, start, corner, size):
    """Return CGVQM's error and error map of one tile over one clip."""
    part = (slice(start, start + CLIP), slice(corner[0], corner[0] + size[0]), slice(corner[1], corner[1] + size[1]))
    with torch.inference_mode():
        error, where = model.feature_diff(prepare(motion[part]), prepare(settled[part]))
    return float(error), where.squeeze().numpy()


def noise(model, folder, scene):
    """Return CGVQM's error per clip and tile: what motion adds to the settled pictures.

    It takes minutes a scene without a fitting GPU, so it is kept beside the pictures, which never change.
    """
    kept = folder / f"{scene}.noise.json"
    if kept.is_file():
        saved = json.loads(kept.read_text())
        if saved["tiles"] == TILES and saved["clip"] == CLIP:
            return numpy.array(saved["errors"])
    motion, settled = (pictures(folder, scene, part) for part in ("motion", "settled"))
    corners, size = tiles(*motion.shape[1:3])
    errors = [[compare(model, motion, settled, start, corner, size)[0] for corner in corners] for start in range(0, len(motion) - CLIP + 1, CLIP)]
    kept.write_text(json.dumps({"tiles": TILES, "clip": CLIP, "errors": errors}))
    return numpy.array(errors)


def look(folder, baseline, scene):
    """Return the mean FLIP error per still and tile against the baseline's settled pictures."""
    test, reference = (pictures(place, scene, "settled") for place in (folder, baseline))
    corners, size = tiles(*test.shape[1:3])
    result = []
    for index in range(0, len(test), STILLS):
        error = flip_evaluator.evaluate(*(numpy.ascontiguousarray(video[index], numpy.float32) / 255 for video in (reference, test)),
                                        "LDR", applyMagma=False)[0]
        result.append([float(error[y:y + size[0], x:x + size[1]].mean()) for y, x in corners])
    return numpy.array(result)


def allowance(spread, margin):
    """Return what each tile may lose: a multiple of the most it or its neighbours vary between two runs of the baseline."""
    grid = numpy.pad(numpy.abs(spread).max(0).reshape(TILES, TILES), 1)
    near = numpy.array([grid[row:row + 3, column:column + 3].max() for row in range(TILES) for column in range(TILES)])
    return numpy.maximum(margin, FACTOR * near)


def region(frames, rectangle, channel):
    """Read one colour channel inside a rectangle given as fractions of the frame."""
    height, width = frames.shape[1:3]
    x, y, w, h = (int(value * scale) for value, scale in zip(rectangle, (width, height, width, height)))
    return frames[:, y:y + h, x:x + w, channel].astype(numpy.float32)


def stability(motion, settled, test):
    """Follow the bright post during a pan and check the far wall after each camera step settles."""
    # The post moves about one output pixel per frame. Integrate its width
    # before comparing successive steps so subpixel motion alone is harmless.
    columns = region(motion, test["post"], 1).mean(axis=1)
    peak = ((columns[:, :-2] + columns[:, 1:-1] + columns[:, 2:]) / 3).max(axis=1)
    contrast = float(numpy.median(peak - numpy.median(columns, axis=1)))
    flicker = float(numpy.sqrt(numpy.mean(numpy.diff(peak, n=2) ** 2)))
    # During motion shadow history can hide a bad depth reconstruction.
    # After settling, a self-shadow darkens the whole patch in one step.
    wall = region(settled, test["wall"], 1).mean(axis=(1, 2))
    jump = float(numpy.max(numpy.abs(numpy.diff(wall))))
    failures = []
    if contrast < 6:
        failures.append("missing post")
    if flicker > 8:
        failures.append("flashing post")
    if jump > 2:
        failures.append("unstable wall")
    return {"post_contrast": contrast, "post_flicker": flicker, "wall_jump": jump}, failures


def blast(frames, test):
    """Measure a lamp lattice on a wall, dark streaks in the flash and trails left by flying debris."""
    period = test["period"]
    count = len(frames)

    # Subtract the wall before the blast, then average like phases of the
    # repeating lattice. Taper the window so the lighting gradient cancels.
    face = region(frames, test["face"], 0)
    h, w = (side // period * period for side in face.shape[1:])
    light = face[:, :h, :w] - face[:1, :h, :w]
    window = numpy.outer(numpy.hanning(h), numpy.hanning(w))
    folded = (light * window).reshape(count, h // period, period, w // period, period).mean((1, 3)) / window.mean()
    grid = folded.std((1, 2))
    peak = float(light.mean((1, 2)).max())

    # At peak intensity the lamp is in front of the bridge and foliage.
    # Limit this check to the flash so real shadows and debris can return.
    rail = region(frames, test["rail"], 0)
    brightness = rail.mean((1, 2))
    lit = brightness >= 245
    dips = numpy.minimum(rail[:, :-10], rail[:, 10:]) - rail[:, 5:-5]
    spots = (dips > 64).mean((1, 2)) * lit

    # The sky between the bridge posts clears behind dark, rapidly moving
    # debris. Count a lingering midtone only on a vacated pixel with a
    # brighter background on both sides. Reject runs with no debris.
    sky = region(frames, test["debris"], 0)
    middle = sky[:, 5:-5, 5:-5]
    across = numpy.minimum(sky[:, 5:-5, :-10], sky[:, 5:-5, 10:])
    along = numpy.minimum(sky[:, :-10, 5:-5], sky[:, 10:, 5:-5])
    notch = numpy.maximum(across, along) - middle
    vacated = (middle[:-1] < 52) & (middle[1:] >= 52)
    vacated[:int(brightness.argmax())] = False
    trails = vacated & (middle[1:] > 68) & (middle[1:] < 196) & (notch[1:] > 28)
    samples = int(vacated.sum())
    trail = float(trails.sum()) / max(samples, 1)

    failures = []
    if samples < 1000:
        failures.append("missing debris")
    if trail > .025:
        failures.append("debris trails")
    if peak < 100 or lit.sum() < 3:
        failures.append("missing flash")
    if grid.max() > 2:
        failures.append("lamp grid")
    if spots.max() > .002:
        failures.append("dark streaks")
    return {"peak": peak, "grid": float(grid.max()), "grid_frame": int(grid.argmax()), "spots": float(spots.max()),
            "trail": trail, "trail_frame": int(trails.sum((1, 2)).argmax()) + 1, "vacated": samples,
            "spots_frame": int(spots.argmax()), "lit_frames": int(lit.sum()), "verdict": failures}


def encode(path, frames, rate):
    """Write pictures as a video, or one as a still."""
    height, width = frames[0].shape[:2]
    quality = [] if path.suffix == ".png" else ["-c:v", "libx264", "-crf", "14", "-pix_fmt", "yuv420p"]
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{width}x{height}", "-r", str(rate),
                    "-i", "-", *quality, str(path)], input=b"".join(frame.tobytes() for frame in frames), check=True)


def show(model, folder, baseline, scene, place, output):
    """Save what got noisier: both builds in motion side by side, and the worst tile with its error map below."""
    clips = [pictures(source, scene, "motion") for source in (baseline, folder)]
    corners, size = tiles(*clips[0].shape[1:3])
    (y, x), start = corners[place[1]], int(place[0]) * CLIP
    encode(output / f"{scene}.mp4", [numpy.concatenate([clip[index] for clip in clips], 1) for index in range(len(clips[0]))], 60)
    maps = [compare(model, clip, pictures(source, scene, "settled"), start, (y, x), size)[1] for clip, source in zip(clips, (baseline, folder))]
    frame = int(maps[1].mean((1, 2)).argmax())
    scale = max(float(numpy.quantile(maps[1][frame], .995)), 1e-6)
    crops = numpy.concatenate([clip[start + frame, y:y + size[0], x:x + size[1]] for clip in clips], 1)
    heat = numpy.concatenate([(numpy.clip(where[frame] / scale, 0, 1) * 255).astype(numpy.uint8) for where in maps], 1)
    encode(output / f"{scene}.png", [numpy.concatenate([crops, numpy.repeat(heat[..., None], 3, 2)])], 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("recordings", type=pathlib.Path, help="output folder of run.py")
    parser.add_argument("--scenes", help="comma-separated names, all by default")
    parser.add_argument("--keep", action="store_true", help="keep the raw pictures, about 750 MB a scene and run")
    options = parser.parse_args()
    os.nice(10)
    folders = {path.name: path for path in sorted(options.recordings.iterdir()) if (path / "recordings.json").is_file()}
    baseline, repeat = folders["baseline"], folders["repeat"]
    recorded = {name: json.loads((path / "recordings.json").read_text()) for name, path in folders.items()}
    versions = {name: json.loads((path / "build.json").read_text())["version"] for name, path in folders.items()}
    model = None
    report, failed = [], False
    print(f"{'scene':<18}{'build':<12}{'noise':>8}{'worst tile':>12}{'allowed':>9}{'look':>8}{'worst tile':>12}{'allowed':>9}  verdict")
    for scene in dict.fromkeys(name for results in recorded.values() for name in results):
        if options.scenes and scene not in options.scenes.split(","):
            continue
        broken = {name: results.get(scene, {"error": "not recorded"}).get("error") for name, results in recorded.items()}
        if broken["baseline"] or broken["repeat"]:
            failed = True
            print(f"{scene:<18}{versions['baseline']:<12}no baseline: {broken['baseline'] or broken['repeat']}")
            continue
        if "blast" in recorded["baseline"][scene]:
            regions = recorded["baseline"][scene]["blast"].copy()
            if "debris" not in regions:
                # The original lamp captures predate the particle trail check.
                definitions = json.loads(pathlib.Path(__file__).with_name("scenes.json").read_text())
                regions["debris"] = next(item["blast"]["debris"] for item in definitions if item["name"] == scene)
            for name, folder in folders.items():
                entry = {"scene": scene, "run": name, "version": versions[name]}
                report.append(entry)
                if broken[name]:
                    failed = True
                    entry["error"] = broken[name]
                    print(f"{scene:<18}{versions[name]:<12}{broken[name]}")
                    continue
                frames = pictures(folder, scene, "motion")
                entry.update(blast(frames, regions))
                if entry["verdict"]:
                    failed |= name not in ("baseline", "repeat") or len(folders) == 2
                    output = options.recordings / "evidence" / name
                    output.mkdir(parents=True, exist_ok=True)
                    for key in ("grid", "spots", "trail"):
                        encode(output / f"{scene}-{key}.png", [frames[entry[f"{key}_frame"]]], 1)
                print(f"{scene:<18}{versions[name]:<12}peak {entry['peak']:6.2f}    grid {entry['grid']:6.2f}    "
                      f"streaks {entry['spots']:7.3%}    trails {entry['trail']:7.3%}  {', '.join(entry['verdict']) or 'ok'}", flush=True)
            continue
        if model is None:
            model = load()
        reference, again = noise(model, baseline, scene), noise(model, repeat, scene)
        allowed = allowance(again - reference, NOISE)
        same = look(repeat, baseline, scene)
        unlike = allowance(same, LOOK)
        rows = [("baseline", reference, None), ("repeat", again, same)]
        for name, folder in folders.items():
            if name in ("baseline", "repeat"):
                continue
            if broken[name]:
                failed = True
                print(f"{scene:<18}{versions[name]:<12}{broken[name]}")
                report.append({"scene": scene, "run": name, "version": versions[name], "error": broken[name]})
                continue
            rows.append((name, noise(model, folder, scene), look(folder, baseline, scene)))
        check = next((data[scene]["stability"] for data in recorded.values() if "stability" in data.get(scene, {})), None)
        for name, errors, differences in rows:
            # The tile that goes furthest beyond what it may lose decides.
            worse, differences = errors - reference, numpy.zeros_like(same) if differences is None else differences
            place, where = (numpy.unravel_index((values - limits).argmax(), values.shape) for values, limits in ((worse, allowed), (differences, unlike)))
            noisier, changed = float(worse[place]), float(differences[where])
            judged = name not in ("baseline", "repeat")
            verdict = [text for text, wrong in (("noisier", noisier > allowed[place[1]]), ("look changed", changed > unlike[where[1]])) if judged and wrong]
            entry = {"scene": scene, "run": name, "version": versions[name], "noise": float(errors.mean()), "noise_worse": noisier, "noise_allowed": float(allowed[place[1]]), "noise_tile": int(place[1]),
                     "look": float(differences.mean()), "look_worst": changed, "look_allowed": float(unlike[where[1]]), "look_tile": int(where[1]), "verdict": verdict}
            if check:
                measures, failures = stability(pictures(folders[name], scene, "motion"), pictures(folders[name], scene, "settled"), check)
                entry.update(measures)
                if judged or len(folders) == 2:
                    verdict.extend(failures)
            if verdict:
                failed = True
                output = options.recordings / "evidence" / name
                output.mkdir(parents=True, exist_ok=True)
                show(model, folders[name], baseline, scene, place, output)
                still = int(where[0]) * STILLS
                encode(output / f"{scene}-look.png", [numpy.concatenate([pictures(source, scene, "settled")[still] for source in (baseline, folders[name])], 1)], 1)
            report.append(entry)
            print(f"{scene:<18}{versions[name]:<12}{entry['noise']:>8.2f}{noisier:>+12.2f}{entry['noise_allowed']:>9.2f}{entry['look']:>8.4f}{changed:>12.4f}{entry['look_allowed']:>9.4f}  "
                  f"{', '.join(verdict) or ('ok' if judged else name)}", flush=True)
    (options.recordings / "report.json").write_text(json.dumps(report, indent=2))
    if not options.keep:
        for folder in folders.values():
            for raw in folder.glob("*.rgb"):
                raw.unlink()
    print(f"{'FAILED' if failed else 'PASSED'}, see {options.recordings / 'report.json'}")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
