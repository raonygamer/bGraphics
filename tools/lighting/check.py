"""Compare spatial lighting probes and movement captures from matched campaign cameras."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
from statistics import fmean, median

from catalog import LEVELS


SCENES = Path(__file__).with_name("scenes")
MODES = {"original": 0, "rt": 0, "geometry": 1, "occlusion": 3, "reflections": 4,
         "raw": 10, "shadows": 11, "local": 12, "indirect": 13, "air": 14, "sun": 15}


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

    def region(self, rect):
        """Read only the world region of interest, excluding the UI and foreground model."""
        left, top, right, bottom = [round(v * n / 100) for v, n in zip(rect, (self.width, self.height) * 2)]
        require(0 <= left < right <= self.width and 0 <= top < bottom <= self.height, f"bad rectangle {rect}")
        rgb = b"".join(self.pixels[3*(y*self.width+left):3*(y*self.width+right)] for y in range(top, bottom))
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


def motion(sequence, rect):
    """Check a continuous camera pass for freezes, dropped illumination and one-frame flashes."""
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
    spike = max(abs(b - (a+c)/2) for a, b, c in zip(exposure, exposure[1:], exposure[2:]))
    require(spike < max(5, .2 * median(exposure)), f"exposure spike {spike:.2f}")
    return len(exposure), spike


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
        value = reading(images[channel].region(rect), metric)
        if not low <= value <= high:
            errors.append(f"{channel} {rect} {metric} {value:.2f} outside [{low}, {high}]")
    for channel, rect in scene.get("motion", {}).items():
        require(channel in images, f"movement without a matching {channel} still")
        with (base / f"{channel}.motion.ppm").open("rb") as stream:
            try:
                motion(frames(stream), rect)
            except ValueError as error:
                errors.append(f"{channel} {error}")
    return errors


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
        for scene in data["scenes"]:
            count += 1
            try:
                errors = check_scene(args.captures, level, unit, scene)
            except (ValueError, OSError, KeyError, TypeError) as error:
                errors = [str(error)]
            failures += bool(errors)
            print(path.stem, scene["name"], " | ".join(errors) or "PASS")
    print(f"{count - failures}/{count} camera checks passed")
    return int(failures > 0 or count == 0)


if __name__ == "__main__":
    raise SystemExit(main())
