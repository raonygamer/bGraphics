"""Negative controls for the campaign lighting comparison."""

import io
import json
from pathlib import Path
import tempfile
import unittest

from check import Image, check_scene, frames, motion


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
