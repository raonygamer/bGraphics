"""Negative controls for the campaign lighting comparison."""

import io
import json
from pathlib import Path
import tempfile
import unittest

from check import Image, check_scene, fixtures, frames, grating, measure, motion, stability


def flat(value):
    """A uniform frame at a known display level."""
    return Image(64, 36, bytes([value]) * (64 * 36 * 3))


class LightingChecks(unittest.TestCase):
    """Verify that broken evidence and rendering regressions fail the comparison."""

    def test_frame_boundary(self):
        """A valid first frame cannot mask a damaged second frame."""
        header = b"P6\n64 36\n255\n"
        data = header + flat(10).pixels
        self.assertEqual(list(frames(io.BytesIO(2 * data))), [flat(10), flat(10)])
        with self.assertRaisesRegex(ValueError, "truncated"):
            list(frames(io.BytesIO(data + data[:-1])))

    def test_grating(self):
        """Binary edges, a soft edge and a lost shadow must give different scores."""
        def bands(tones):
            rows = b"".join(bytes([v]) * (3*1280) for v in tones)
            return Image(1280, 720, rows * (720//len(tones)))

        raw = bands([0, 0, 0, 255, 255, 255])
        soft = bands([40, 0, 40, 215, 255, 215])
        crop = [40, 44, 43, 53]
        self.assertEqual(grating(raw, raw, crop)["edge-width"], 0)
        self.assertGreater(grating(soft, raw, crop)["edge-width"], 1)
        self.assertEqual(grating(soft, raw, crop)["stripe-contrast"], 255)
        self.assertEqual(grating(bands([128]), raw, crop)["stripe-contrast"], 0)
        with self.assertRaisesRegex(ValueError, "missing shadow bars"):
            grating(soft, bands([128]), crop)

    def test_stability(self):
        """Diagonal bands keep mean exposure but should fail even when frozen."""
        rect = [25, 10, 65, 60]

        def sky(sign):
            pixels = bytearray()
            for y in range(180):
                for x in range(320):
                    value = 50 + y + sign * (6 if (x+y) % 8 < 4 else -6)
                    pixels.extend([value]*3)
            return Image(320, 180, pixels)

        clean, a, b = sky(0), sky(1), sky(-1)
        self.assertEqual(stability([clean]*24, rect), (0, 0))
        pattern, fixed = stability([a]*24, rect)
        self.assertGreater(pattern, 4)
        self.assertEqual(fixed, 0)
        self.assertEqual(stability([a, b]*12, rect), (pattern, 2*pattern))
        with self.assertRaisesRegex(ValueError, "too few noise frames"):
            stability([clean], rect)

    def test_shaft_cutoff(self):
        """A hard boundary through open air is visible even in an otherwise smooth frame."""
        def beam(step):
            row = bytes(x // 4 + (step if x > 160 else 0) for x in range(320) for _ in range(3))
            return Image(320, 180, row * 180)

        region = [25, 20, 75, 60]
        clean, cutoff = beam(0), beam(18)
        self.assertLess(measure(cutoff, clean, region, "grain"), 1)
        self.assertLess(measure(clean, clean, region, "grain-p99"), 1)
        self.assertGreater(measure(cutoff, clean, region, "grain-p99"), 3)

    def test_fixtures(self):
        """A removed housing link or a disk classified as a point changes the inventory."""
        light = dict(direction=[0, -1, 0], source_radius=.08, enabled=True, strength=2,
                     spacing=0, colour=[.6, .8, 1], object="ca70", parts="02")
        document = dict(version=1, level=1, unit=1, lights=[light])
        self.assertEqual(fixtures(document, 1, 1), dict(disk=1, linked=1, masked=1))
        del light["object"]
        with self.assertRaisesRegex(ValueError, "missing object"):
            fixtures(document, 1, 1)
        del light["parts"]
        light.update(direction=[0, 0, 0], source_radius=0)
        self.assertEqual(fixtures(document, 1, 1), dict(point=1))
        light.update(enabled=False)
        with self.assertRaisesRegex(ValueError, "dead source"):
            fixtures(document, 1, 1)
        with self.assertRaisesRegex(ValueError, "unresolved"):
            fixtures(dict(document, lights=None), 1, 1)

    def test_moonlight(self):
        """Equally bright grey and cool lighting should have different chroma."""
        rect = [0, 0, 100, 100]
        moon = Image(64, 36, bytes([15, 24, 48]) * (64*36))
        self.assertEqual(measure(moon, flat(23), rect, "blue-red"), 33)
        self.assertEqual(measure(flat(23), flat(23), rect, "blue-red"), 0)
        self.assertEqual(measure(flat(46), flat(23), rect, "ratio"), 2)
        with self.assertRaisesRegex(ValueError, "reference too dark"):
            measure(flat(46), flat(1), rect, "ratio")

    def test_motion(self):
        """Stationary input, a blackout and a one-frame exposure spike must all fail."""
        area = [0, 5, 100, 70]
        good = [Image(64, 36, bytes([64+i]*3 + [126-i]*3) * (32*36)) for i in range(0, 64, 2)]
        self.assertEqual(motion(good, area), (32, 0))
        for change, reason in [(0, "blackout"), (155, "exposure spike")]:
            with self.assertRaisesRegex(ValueError, reason):
                motion(good[:15]+[flat(change)]+good[16:], area)
        with self.assertRaisesRegex(ValueError, "movement"):
            motion([good[0]] * 30, area)

    def test_spike_allowance(self):
        """A case allowance admits a small sprite flare and still rejects a flash."""
        area = [20, 20, 70, 60]
        dim = [flat(10 + i % 3) for i in range(32)]
        flare = dim[:15] + [flat(18)] + dim[16:]
        with self.assertRaisesRegex(ValueError, "exposure spike"):
            motion(flare, area)
        motion(flare, area, spike=8)
        with self.assertRaisesRegex(ValueError, "exposure spike"):
            motion(dim[:15] + [flat(40)] + dim[16:], area, spike=8)

    def test_crossing(self):
        """A brief loss of scattering may be too dim to trigger the flash threshold."""
        area = [20, 20, 70, 60]
        beam = [flat(10 + i % 3) for i in range(32)]
        motion(beam, area, 5)
        beam[14:19] = [flat(i) for i in (8, 6, 3, 6, 9)]
        motion(beam, area)
        with self.assertRaisesRegex(ValueError, "minimum luma"):
            motion(beam, area, 5)

    def test_lamp(self):
        """Retaining the overall mean while losing one lamp still fails."""
        scene = {"name": "light", "view": [0, 0, 0, 0, 0],
                 "probes": [["original", [0, 0, 100, 100], "mean", 45, 55],
                            ["rt", [0, 0, 100, 100], "mean", 45, 55],
                            ["local", [0, 0, 50, 100], "mean", 30, 120]]}
        shot = {"level": 0, "scene": {"unit": 1, "slots": [{"resident": 1, "active": True, "settled": True}]},
                "camera": {"position": [0, 1.5, 0], "forward": [0, 0, 1]}}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            directory = root / "level_00_unit_01" / "light"
            directory.mkdir(parents=True)
            header = b"P6\n64 36\n255\n"
            for name in ("original", "rt", "local"):
                shot.update(mode=12 if name == "local" else 0, rt=name != "original")
                (directory / f"{name}.json").write_text(json.dumps(shot))
                (directory / f"{name}.ppm").write_bytes(header + flat(50).pixels)
            self.assertFalse(check_scene(root, 0, 1, scene))
            row = bytes(32*3) + bytes([100]) * (32*3)
            (directory / "local.ppm").write_bytes(header + 36*row)
            self.assertEqual(len(check_scene(root, 0, 1, scene)), 1)
            for key, value in [("rt", False), ("mode", 13), ("level", 1),
                               ("camera", {"position": [0, 1.5, 0], "forward": [1, 0, 0]})]:
                (directory / "local.json").write_text(json.dumps({**shot, key: value}))
                with self.assertRaises(ValueError):
                    check_scene(root, 0, 1, scene)


if __name__ == "__main__":
    unittest.main()
