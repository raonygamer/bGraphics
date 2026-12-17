"""Compare spatial lighting probes and movement captures from matched campaign cameras."""

import argparse
from collections import Counter
from dataclasses import dataclass
import json
import math
from pathlib import Path
from statistics import fmean, median

from catalog import LEVELS


SCENES = Path(__file__).with_name("scenes")
MODES = {"original": 0, "rt": 0, "geometry": 1, "occlusion": 3, "reflections": 4,
         "raw": 10, "shadows": 11, "local": 12, "indirect": 13, "air": 14, "sun": 15}
SHADOW_MEASURES = ("stripe-contrast", "edge-width")


def require(condition, reason):
    """Fail on invalid evidence even when Python assertions are disabled."""
    if not condition:
        raise ValueError(reason)


@dataclass
class Image:
    """A display-referred frame. Bounds use percentages of its width and height."""

    width: int
    height: int
    pixels: bytes

    def region(self, rect, colour=False):
        """Read only the world region of interest, excluding the UI and foreground model."""
        left, top, right, bottom = [round(v * n / 100) for v, n in zip(rect, (self.width, self.height) * 2)]
        require(0 <= left < right <= self.width and 0 <= top < bottom <= self.height, f"bad rectangle {rect}")
        rgb = b"".join(self.pixels[3*(y*self.width+left):3*(y*self.width+right)] for y in range(top, bottom))
        if colour:
            return [b - r for r, b in zip(rgb[::3], rgb[2::3])]
        return [(54*r + 183*g + 19*b) >> 8 for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3])]


def frames(stream):
    """Read uncompressed P6 frames with the same format for stills and motion sequences."""
    while magic := stream.readline():
        require(magic.strip() == b"P6", "expected a binary RGB portable pixmap")
        width, height = map(int, stream.readline().split())
        require(width >= 64 and height * 16 == width * 9 and width <= 7680, "expected a 16:9 frame")
        require(stream.readline().strip() == b"255", "expected 8-bit channels")
        size = 3 * width * height
        pixels = stream.read(size)
        require(len(pixels) == size, "truncated frame")
        yield Image(width, height, pixels)


def camera(metadata, level, unit, view, channel):
    """Reject the wrong scene, an unloaded slot, a stale setting or an unsettled view."""
    scene, eye = metadata["scene"], metadata["camera"]
    require(metadata["level"] == level and scene["unit"] == unit, "wrong level or unit")
    require(any(s["active"] and s["settled"] and s["resident"] == unit for s in scene["slots"]),
            "unit is not active and settled")
    require(metadata["mode"] == MODES[channel] and metadata["rt"] is (channel != "original"),
            f"expected {channel} capture")
    x, y, z, yaw, tilt = view
    position = eye["position"]
    require(len(position) == 3 and all(map(math.isfinite, position)) and
            0 < position[1] - y < 2.5 and math.hypot(position[0] - x, position[2] - z) < .2, f"camera displaced to {position}")
    forward = (math.sin(yaw)*math.cos(tilt), math.sin(tilt), math.cos(yaw)*math.cos(tilt))
    require(math.dist(eye["forward"], forward) < .008, "camera turned away from probe")
    return position


def reading(samples, metric):
    """Measure a region without relying on a single bright pixel."""
    if metric == "mean":
        return fmean(samples)
    if metric == "clipped":
        return 100 * sum(x >= 250 for x in samples) / len(samples)
    if metric == "contrast":
        ordered = sorted(samples)
        return ordered[int(.95 * len(samples))] - ordered[int(.05 * len(samples))]
    require(metric in ("p10", "p90", "p95", "p99"), f"unknown measure {metric}")
    return sorted(samples)[int(int(metric[1:]) * len(samples) / 100)]


def grating(image, raw, rect):
    """Measure alternating shadows and edge coverage on the same receiving plane."""
    require((raw.width, raw.height) == (image.width, image.height) and image.width >= 1280,
            "use matching full-size shadow views")
    left, _, right, _ = [round(v * n / 100) for v, n in zip(rect, (raw.width, raw.height) * 2)]
    width = right-left
    base, resolved = raw.region(rect), image.region(rect)
    contrasts, weights = [], []
    minimum = max(2, round(3 * image.width / 1920))
    for x in range(width):
        line = [v >= 128 for v in base[x::width]]
        filtered = resolved[x::width]
        crossings = [i for i in range(1, len(line)) if line[i-1] != line[i]]
        # Discard the partial runs at the crop boundaries, then pair every
        # complete lit interval with the dark bar immediately next to it.
        for a, b, c in zip(crossings, crossings[1:], crossings[2:]):
            if min(b-a, c-b) < minimum:
                continue
            first, second = filtered[a:b], filtered[b:c]
            lit, dark = (first, second) if line[a] else (second, first)
            contrasts.append(max(lit)-min(dark))
            # A half-covered pixel contributes one, a fully lit or fully
            # shaded pixel contributes zero. Split shared runs at midpoints.
            middle = filtered[(a+b)//2:(b+c)//2]
            weights.append(sum(4*v*(255-v) for v in middle) / (255*255))
    require(len(contrasts) >= max(8, width//2), "missing shadow bars in raw view")
    return {"stripe-contrast": median(contrasts), "edge-width": median(weights)}


def measure(image, reference, rect, metric):
    """Check both the spatial result and the colour of the illumination."""
    if metric in SHADOW_MEASURES:
        return grating(image, reference, rect)[metric]
    if metric in ("grain", "grain-p99"):
        residuals = list(map(abs, detail(image, rect)))
        # An isolated step in a shaft can pass the average noise check.
        return fmean(residuals) if metric == "grain" else reading(residuals, "p99")
    if metric == "blue-red":
        return fmean(image.region(rect, colour=True))
    samples = image.region(rect)
    if metric == "ratio":
        baseline = fmean(reference.region(rect))
        require(baseline >= 2, "reference too dark for comparison")
        return fmean(samples) / baseline
    return reading(samples, metric)


def detail(image, rect):
    """Remove a smooth sky gradient without erasing the banding left by the ray lattice."""
    require((image.width, image.height) == (320, 180), "use 320x180 for scattering noise")
    left, _, right, _ = [round(n * v / 100) for n, v in zip((320, 180) * 2, rect)]
    values = image.region(rect)
    width = right - left
    height = len(values) // width
    require(min(width, height) >= 10, "noise patch too small")
    return [values[i] - .25 * (values[i-2] + values[i+2] + values[i-2*width] + values[i+2*width])
            for y in range(2, height-2) for i in range(y*width+2, (y+1)*width-2)]


def stability(sequence, rect):
    """Measure spatial and temporal noise separately on a patch free of silhouettes throughout."""
    previous = None
    spatial, temporal = [], []
    for image in sequence:
        current = detail(image, rect)
        spatial.append(fmean(map(abs, current)))
        if previous is not None:
            temporal.append(fmean(abs(a-b) for a, b in zip(current, previous)))
        previous = current
    require(len(temporal) >= 20, "too few noise frames")
    return fmean(spatial), fmean(temporal)


def motion(sequence, rect, minimum=0, spike=5):
    """Check a continuous camera pass for freezes, dropped illumination and one-frame flashes.

    A case can raise the spike allowance for game content that legitimately
    changes between frames, such as a flame sprite crossing the region."""
    previous = None
    changes, exposure = [], []
    for frame in sequence:
        samples = frame.region(rect)
        exposure.append(fmean(samples))
        if previous is not None:
            require(len(previous) == len(samples), "motion dimensions changed")
            changes.append(fmean(abs(a-b) for a, b in zip(samples, previous)))
        previous = samples
    require(len(changes) >= 20, "too few motion frames")
    require(max(changes) > 1 and sum(x > .5 for x in changes) > len(changes) / 5, "no sustained movement")
    require(min(exposure) > .1 * median(exposure), "blackout during movement")
    require(min(exposure) >= minimum, f"minimum luma {min(exposure):.2f} below {minimum}")
    jump = max(abs(b - (a+c)/2) for a, b, c in zip(exposure, exposure[1:], exposure[2:]))
    require(jump < max(spike, .2 * median(exposure)), f"exposure spike {jump:.2f}")
    return len(exposure), jump


def check_scene(root, level, unit, scene):
    """Read the reference first, then evaluate each named pass at that camera."""
    base = root / f"level_{level:02d}_unit_{unit:02d}" / scene["name"]
    images = {}
    errors = []
    required = {p[0] for p in scene["probes"]}
    require({"original", "rt"} <= required, "missing original or final brightness probe")
    require(all(channel in MODES for channel in required), "unknown diagnostic")
    for channel in ["original", "rt", *sorted(required - {"rt", "original"})]:
        source = base / channel
        position = camera(json.loads(source.with_suffix(".json").read_text()), level, unit, scene["view"], channel)
        if channel == "original":
            reference = position
        require(math.dist(reference, position) < .12, f"{channel} moved relative to lightmaps")
        with source.with_suffix(".ppm").open("rb") as stream:
            images[channel], = frames(stream)
    for channel, rect, metric, low, high in scene["probes"]:
        compare = "original"
        if metric in SHADOW_MEASURES:
            require(channel == "shadows" and "raw" in images, "grating requires raw and filtered shadows")
            compare = "raw"
        value = measure(images[channel], images[compare], rect, metric)
        if not low <= value <= high:
            errors.append(f"{channel} {rect} {metric} {value:.2f} outside [{low}, {high}]")
    minimum = scene.get("minimum", {})
    require(minimum.keys() <= scene.get("motion", {}).keys(), "minimum requires motion")
    spikes = scene.get("spike", {})
    require(spikes.keys() <= scene.get("motion", {}).keys(), "spike requires motion")
    for channel, rect in scene.get("motion", {}).items():
        require(channel in images, f"movement without a matching {channel} still")
        with (base / f"{channel}.motion.ppm").open("rb") as stream:
            try:
                motion(frames(stream), rect, minimum.get(channel, 0), spikes.get(channel, 5))
            except ValueError as error:
                errors.append(f"{channel} {error}")
    for channel, (rect, grain, change) in scene.get("stability", {}).items():
        require(channel in scene.get("motion", {}), "noise test requires motion")
        with (base / f"{channel}.motion.ppm").open("rb") as stream:
            spatial, temporal = stability(frames(stream), rect)
        if spatial > grain or temporal > change:
            errors.append(f"{channel} noise {rect} spatial {spatial:.2f}/{grain} temporal {temporal:.2f}/{change}")
    return errors


def fixtures(document, level, unit):
    """Count physical sources in a resolved game profile, including breakable fittings."""
    require(document["version"] == 1 and document["level"] == level and document["unit"] == unit,
            "wrong fixture list")
    lights = document["lights"]
    require(isinstance(lights, list), "unresolved fixture list")
    summary = Counter()
    for light in lights:
        axis = math.hypot(*light["direction"])
        require(axis == 0 or abs(axis-1) < .001, "invalid source direction")
        require(light["enabled"] and light["strength"] > 0 and max(light["colour"]) > 0, "dead source")
        if light["spacing"]:
            require(axis and math.hypot(*light["tube"]) > 0, "missing tube orientation")
            kind = "pair"
        elif light["source_radius"] > 0:
            kind = "disk" if axis else "sphere"
        else:
            kind = "cone" if axis else "point"
        summary[kind] += 1
        if "object" in light:
            require(int(light["object"], 16) > 0, "empty object key")
            summary["linked"] += 1
        if "parts" in light:
            require("object" in light and int(light["parts"], 16) > 0, "missing object or part")
            summary["masked"] += 1
    return dict(summary)


def main():
    """Run all selected checks. Missing evidence is a failure, never a skipped test."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", type=Path)
    parser.add_argument("--level", type=int, choices=LEVELS)
    parser.add_argument("--unit", type=int)
    args = parser.parse_args()
    count, failures = 0, 0
    order = [0, 1, 5, 3, 4, 6, 7, 8]
    for path in sorted(SCENES.glob("level_*.json"), key=lambda p: (order.index(int(p.name[6:8])), p.name)):
        data = json.loads(path.read_text())
        level, unit = data["level"], data["unit"]
        if args.level is not None and args.level != level or args.unit and args.unit != unit:
            continue
        require(path.name == f"level_{level:02d}_unit_{unit:02d}.json" and 1 <= unit <= LEVELS[level][1],
                f"wrong mission identifier in {path}")
        names = [s["name"] for s in data["scenes"]]
        require(names and len(names) == len(set(names)), f"empty or duplicate camera list in {path}")
        if "fixtures" in data:
            count += 1
            try:
                saved = args.captures / path.stem / "lights.json"
                actual = fixtures(json.loads(saved.read_text()), level, unit)
                require(actual == data["fixtures"], f"got {actual}, expected {data['fixtures']}")
                print(path.stem, "fixtures PASS")
            except (ValueError, OSError, KeyError, TypeError) as error:
                failures += 1
                print(path.stem, "fixtures", error)
        for scene in data["scenes"]:
            count += 1
            try:
                errors = check_scene(args.captures, level, unit, scene)
            except (ValueError, OSError, KeyError, TypeError) as error:
                errors = [str(error)]
            failures += bool(errors)
            print(path.stem, scene["name"], " | ".join(errors) or "PASS")
    print(f"{count - failures}/{count} lighting checks passed")
    return int(failures > 0 or count == 0)


if __name__ == "__main__":
    raise SystemExit(main())
