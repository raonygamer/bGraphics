"""Regression checks for an offline USA catalog. No disc data is embedded in the tests."""

import json
import math
from pathlib import Path
import struct
import tempfile
import unittest

from ambient import band, spread
from collections import Counter
from disc import Image, transform
from geometry import Model, component_summary


class ReaderTests(unittest.TestCase):
    def test_baked_light(self):
        self.assertEqual([spread(v) for v in range(5)], [0, 1, 4, 5, 16])
        self.assertEqual(spread(255) * 3, 65535)
        # Trimming must operate on whole colours and split boundary weights.
        tones = Counter({(0., 0., 0.): 1, (1., 0., 0.): 2, (0., 1., 0.): 1})
        self.assertEqual(band(tones, .25, .75), (1., 0., 0.))
        self.assertEqual(band(tones, .625, .875), (.5, .5, 0.))
        with self.assertRaises(ValueError):
            band(Counter(), .25, .75)

    def test_invalid_reference(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "invalid"
            file.write_bytes(struct.pack("<i", -1))
            image = Image(file)
            with self.assertRaises(ValueError):
                image.ref(0, 0)
            with self.assertRaises(ValueError):
                image.fields(0, "4f")

    def test_parent_cycle(self):
        data = bytearray(0xA4)
        struct.pack_into("<III", data, 0x54, 0x60, 0xA0, 1)
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "cycle"
            file.write_bytes(data)
            with self.assertRaisesRegex(ValueError, "transform chain"):
                list(Model(Image(file), 0).bind_frames(0))

    def test_world_order(self):
        child = ((1, 0, 0), (0, 1, 0), (0, 0, 1), (2, 0, 0))
        parent = ((0, 0, 1), (0, 1, 0), (-1, 0, 0), (10, 0, 0))
        self.assertEqual(transform((1, 0, 0), [child, parent]), (10, 0, 3))

    def test_uniform_color_has_no_direction(self):
        record = component_summary({0: (0, 0, 0), 1: (2, 1, 4)}, [128, 128], [(0, 1)])
        self.assertIsNone(record["towards_brighter_vertices"])


class USAResults(unittest.TestCase):
    """Run after generating out/lighting as described in docs/lighting."""

    @classmethod
    def setUpClass(cls):
        output = Path(__file__).resolve().parents[2] / "out/lighting"
        if not (output / "index.json").exists():
            raise unittest.SkipTest("Generate the USA catalog in out/lighting for integration checks")
        index = json.loads((output / "index.json").read_text(encoding="utf-8"))
        cls.levels = {}
        for stem in index["levels"]:
            payload = json.loads((output / f"{stem}.json").read_text(encoding="utf-8"))
            cls.levels[payload["level"]] = payload

    def test_glass_by_unit(self):
        expected = {0: [725], 1: [112, 0, 19, 0, 83], 3: [261, 0, 427, 0, 872],
                    4: [116, 0, 157, 20, 176, 20, 176], 5: [125, 0, 8, 0, 131, 0, 153],
                    6: [413, 8, 270, 15, 124, 60, 237], 7: [38, 0, 38], 8: [533, 0, 0, 0, 0, 0, 74]}
        for level, counts in expected.items():
            self.assertEqual([len(u["glass_panes"]) for u in self.levels[level]["units"]], counts)

    def test_retail_coverage(self):
        # Compare the independent map inventory in blackout-legacy/docs/map-lighting.md.
        expected = {0: (1, 5, 5, 0), 1: (5, 13, 20, 3), 3: (5, 16, 49, 0), 4: (7, 9, 20, 0),
                    5: (7, 13, 26, 0), 6: (7, 12, 59, 4), 7: (3, 19, 48, 0), 8: (7, 64, 78, 0)}
        self.assertEqual(set(self.levels), set(expected))
        for level, counts in expected.items():
            units = self.levels[level]["units"]
            batches = [batch for unit in units for batch in unit["zone_additive"]]
            self.assertEqual((len(units), len(batches), sum(len(b["draws"]) for b in batches),
                              sum(len(u["moon_draws"]) for u in units)), counts)
            self.assertEqual(self.levels[level]["stage"]["matches"], [])

    def test_foreign_keys_and_coverage(self):
        totals = [0, 0, 0, 0]
        for level in self.levels.values():
            templates = level["effect_templates"]
            layers = [layer["layer"] for t in templates.values() for layer in t["layers"]]
            self.assertEqual(sorted(layers), list(range(len(layers))))
            totals[0] += len(layers)
            for t in templates.values():
                if t["model"]:
                    self.assertIn(t["model"], level["effect_models"])
            for unit in level["units"]:
                for fx in unit["effects"]:
                    self.assertIn(fx["template"], templates)
                totals[1] += len(unit["effects"])
                totals[2] += sum(bool(o["additive"]) for o in unit["objects"])
                totals[3] += len(unit["baked_atlases"])
                mapped = sum(unit["batch_classes"].get(k, 0) for k in ("1", "8"))
                used = [b for a in unit["baked_atlases"].values() for b in a["batch_offsets"]]
                self.assertEqual(mapped, len(set(used)))
        self.assertEqual(totals, [3178, 758, 687, 351])

    def test_known_landmarks(self):
        first = self.levels[1]["units"][0]
        halo = next(m for m in first["zone_additive"] if m["material_offset"] == 0x54AEC0)
        self.assertEqual(halo["draws"][0]["index_count"], 951)
        self.assertAlmostEqual(halo["rgba"][0][3], 0.99)
        self.assertEqual(halo["scalar"], 9999)
        for unit in self.levels[6]["units"][::2]:
            moon = unit["moon_draws"][0]
            self.assertLess(math.dist(moon["center"], (-270.642, 383.631, 567.951)), 0.001)
            self.assertAlmostEqual(math.hypot(*moon["from_origin"]), 1.0)
        town = self.levels[5]["units"][1]["zone_additive"][0]
        self.assertEqual(town["scalar"], 15)
        self.assertEqual(town["draws"][1]["alternate_constants"]["scalar"], 25)


if __name__ == "__main__":
    unittest.main()
