#!/usr/bin/env python3
"""Writes images as uncompressed BGRA8 DDS files, the form unlit texture sets load from.

Usage: dds.py <output directory> <image>...
Each image keeps its stem: bg1_m45_r.png becomes bg1_m45_r.dds.
"""
import struct
import sys
from pathlib import Path

from PIL import Image


def write(source: Path, target: Path) -> None:
    image = Image.open(source).convert("RGBA")
    width, height = image.size
    words = [0] * 32
    words[0] = 0x20534444            # "DDS "
    words[1] = 124                   # Header size.
    words[2] = 0x100F                # Caps, height, width, pitch, pixel format.
    words[3] = height
    words[4] = width
    words[5] = width * 4             # Pitch.
    words[19] = 32                   # Pixel format size.
    words[20] = 0x41                 # RGB with alpha.
    words[22] = 32                   # Bits per pixel.
    words[23:27] = [0xFF0000, 0xFF00, 0xFF, 0xFF000000]
    words[27] = 0x1000               # Texture.
    r, g, b, a = image.split()
    pixels = Image.merge("RGBA", (b, g, r, a)).tobytes()
    target.write_bytes(struct.pack("<32I", *words) + pixels)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    directory = Path(sys.argv[1])
    directory.mkdir(parents=True, exist_ok=True)
    for name in sys.argv[2:]:
        source = Path(name)
        target = directory / (source.stem + ".dds")
        write(source, target)
        print(f"{target}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
