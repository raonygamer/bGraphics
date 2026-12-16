"""Estimate campaign lighting from samples inside the original lightmap charts."""

import argparse
from collections import Counter
from pathlib import Path

from catalog import LEVELS
from disc import Image, verify_title


def spread(value):
    """Leave one bit free between consecutive coordinate bits (Xbox P8 layout)."""
    result = 0
    for bit in range(value.bit_length()):
        result |= (value & (1 << bit)) << bit
    return result


def chart_samples(image):
    """Collect one vote per texel containing a visible chart triangle's centroid."""
    samples = {}
    for zone in image.table(image.ref(0, 28), 48, image.read(144, "H")):
        for batch in image.table(image.ref(zone, 16), 36, image.read(zone + 20)):
            material = image.relative(zone, batch + 4)
            if image.read(material, "B") not in (1, 8):
                continue
            texture = image.ref(material, 4)
            fmt, width, height = image.fields(texture + 52, "3I")
            if fmt == 12:
                # Bridge's DXT1 backdrop has no continuous baked alpha channel.
                continue
            image.require(fmt == 11 and width == height and width and not width & (width - 1),
                          texture, "expected a square P8 lightmap")
            occupied = samples.setdefault(texture, set())
            vertices = image.ref(batch + 8, 4)
            stride = image.read(batch + 28)
            image.require(stride in (28, 36), batch, "unknown lightmap vertex layout")
            uv = {}
            for draw in image.table(image.ref(batch + 8, 12), 48, image.read(batch + 24)):
                mode, count = image.fields(draw + 32, "IH")
                image.require(mode in (5, 6), draw, "unknown topology")
                indices = image.fields(image.ref(draw, 40), f"{count}H")
                for i in set(indices) - uv.keys():
                    uv[i] = image.fields(vertices + (i + 1) * stride - 8, "2f")
                for i in range(2, count, 3 if mode == 5 else 1):
                    (a, b), (c, d), (e, f) = (uv[j] for j in indices[i-2:i+1])
                    if (a - e) * (d - f) == (b - f) * (c - e):
                        continue
                    x = min(width - 1, max(0, int((a + c + e) * width / 3)))
                    y = min(height - 1, max(0, int((b + d + f) * height / 3)))
                    occupied.add((x, y))
    return samples


def histogram(image):
    """Sample the subtractive atlas on neutral 50% albedo before the common gain."""
    tones = Counter()
    charts = chart_samples(image)
    for texture, occupied in charts.items():
        pixels = image.ref(texture, 4)
        colors = image.relative(texture, image.ref(texture, 20) + 4)
        size = image.read(texture + 0x68)
        image.require(1 <= size <= 256, texture, "invalid palette size")
        counts = Counter(image.read(pixels + spread(x) + 2 * spread(y), "B") for x, y in occupied)
        for index, count in counts.items():
            image.require(index < size, pixels, "invalid palette index")
            b, g, r, a = image.fields(colors + 4 * index, "4B")
            tones[tuple(max(0., 1 - v / 127.5) * a / 255 for v in (r, g, b))] += count
    return tones, len(charts)


def band(tones, low, high):
    """Trim by luminance, keeping the channels of each sample together."""
    scale = tones.total()
    if scale == 0:
        raise ValueError("no sampled lightmap texels")
    total = [0., 0., 0.]
    start = 0
    for rgb in sorted(tones, key=lambda p: (p[0] + 2 * p[1] + p[2], p)):
        end = start + tones[rgb]
        weight = max(0., min(high * scale, end) - max(low * scale, start))
        for i in range(3):
            total[i] += rgb[i] * weight
        start = end
    return tuple(value / ((high - low) * scale) for value in total)


def extract(root):
    """Pool all units within a mission so streaming does not change the exposure."""
    verify_title(root / "default.xbe")
    for level, (name, units) in LEVELS.items():
        tones = Counter()
        count = 0
        for unit in range(1, units + 1):
            image = Image(root / "levels" / f"level_{level:02}" / f"Unit_{unit:02}.bin")
            image.require(image.read(0) == 24, 0, "unknown unit version")
            values, atlases = histogram(image)
            tones.update(values)
            count += atlases
        ambient = band(tones, .15, .40)
        lit = band(tones, .75, .95)
        direct = tuple(max(0., a - b) for a, b in zip(lit, ambient))
        yield level, name, count, tones.total(), ambient, direct


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path)
    for level, name, count, samples, ambient, direct in extract(parser.parse_args().disc):
        print(level, name, count, samples, *(f"{v:.5f}" for v in (*ambient, *direct)), flush=True)
