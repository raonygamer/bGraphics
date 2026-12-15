"""Build one metadata catalog per USA mission from a player's extracted disc."""

import argparse
from collections import Counter
import json
import math
from pathlib import Path

from disc import Image, verify_title
from effects import EffectLibrary
from geometry import Model, instances, zones


# Disc IDs are not mission order. See bFoundry's MissionTools.
LEVELS = {
    0: ("Veblensk City Streets", 1),
    1: ("Treneska Border Crossing", 5),
    3: ("Naszran Foundry", 5),
    4: ("Tivliz Asylum", 7),
    5: ("Naszran Town", 7),
    6: ("Vratska Dockyard", 7),
    7: ("Graznei Bridge", 3),
    8: ("Spetriniv Gulag", 7),
}


def sky_estimate(estimate):
    """Convert the legacy study's azimuth and elevation to a vector toward the light."""
    if estimate is None:
        return None
    azimuth, elevation, confidence = estimate
    a, e = map(math.radians, (azimuth, elevation))
    return {"azimuth_deg": azimuth, "elevation_deg": elevation, "confidence": confidence,
            "towards_sky": [math.cos(e) * math.cos(a), math.sin(e), math.cos(e) * math.sin(a)]}


def stage_dictionaries(image):
    """The additional model containers indexed in MaterialUsage::Add."""
    name = image.path.name
    if name.startswith("guns"):
        if image.read(4):
            yield image.ref(0, 4)
        return
    if name == "StLevel.bin":
        image.require(image.read(0) == 10, 0, "unknown stage level version")
        if image.read(20):
            yield image.ref(0, 20)
        block = image.read(12)
    elif name.startswith("StUnit"):
        image.require(image.read(0) == 3, 0, "unknown stage unit version")
        block = image.read(8)
    else:
        block = 0
    if (block or image.path.suffix == ".db") and image.read(block + 32):
        yield image.ref(block, 32)


def stage_summary(folder, count):
    """Record coverage of the stage and FP model dictionaries independently of unit placements."""
    stage = folder / "stg_0001"
    files = [stage / "StLevel.bin", *(stage / f"StUnit{i:02}.bin" for i in range(1, count + 1)),
             stage / "guns.bin", stage / "guns_s.bin", *sorted((folder / "fpguns").glob("*.db"))]
    matches = []
    models = 0
    for file in files:
        image = Image(file)
        for base in stage_dictionaries(image):
            for key, offset in image.dictionary(base).items():
                models += 1
                model = Model(image, offset)
                if model.parts or model.names:
                    matches.append({"file": file.relative_to(folder).as_posix(),
                                    "model": key, **model.describe()})
    return {"files": len(files), "models": models, "matches": matches}


def catalog_level(folder, level, directions):
    """Join level FX templates to unit placements. Keep model-local and world-space data separate."""
    name, count = LEVELS[level]
    image = Image(folder / "LevelDat.bin")
    image.require(image.read(0) == 17, 0, "unknown level version")
    effects = EffectLibrary(image)
    models = {key: Model(image, m).describe() for key, m in image.dictionary(image.ref(0, 0x39C)).items()}
    templates = effects.templates(models)
    units = []
    for index in range(1, count + 1):
        unit = Image(folder / f"Unit_{index:02}.bin")
        unit.require(unit.read(0) == 24, 0, "unknown unit version")
        units.append({"unit": index, "sky_estimate": sky_estimate(directions.get(str(index))),
                      **zones(unit), **instances(unit), "effects": effects.placements(unit)})
    return {"level": level, "name": name, "effect_models": models, "effect_templates": templates,
            "stage": stage_summary(folder, count), "units": units}


def summarize(level):
    """Count independent evidence classes. Some refer to the same physical fixture."""
    templates = level["effect_templates"]
    result = Counter(units=len(level["units"]), stage_files=level["stage"]["files"],
                     stage_models=level["stage"]["models"], stage_matches=len(level["stage"]["matches"]),
                     templates=len(templates), layers=sum(len(t["layers"]) for t in templates.values()))
    for unit in level["units"]:
        draws = [draw for mesh in unit["zone_additive"] for draw in mesh["draws"]]
        objects = unit["objects"]
        result.update(glass_panes=len(unit["glass_panes"]),
                      baked_atlases=len(unit["baked_atlases"]), batches=sum(unit["batch_classes"].values()),
                      additive_draws=len(draws), components=sum(len(d["components"]) for d in draws),
                      moon_draws=len(unit["moon_draws"]), fixture_draws=len(unit["zone_fixture_candidates"]),
                      models=unit["models_scanned"], placements=unit["placements_scanned"],
                      additive_objects=sum(bool(obj["additive"]) for obj in objects),
                      fixture_only_objects=sum(not obj["additive"] for obj in objects),
                      effects=len(unit["effects"]))
    return dict(result)


def write_json(path, data):
    """Replace a single file only after serialization completes."""
    temporary = path.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(data, allow_nan=False, separators=(",", ":")) + "\n", encoding="utf-8")
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path, help="extracted USA disc containing default.xbe and levels/")
    parser.add_argument("--output", type=Path, required=True, help="local directory for generated JSON")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.is_relative_to(args.disc.resolve()):
        parser.error("output must be outside the disc")
    try:
        title = verify_title(args.disc / "default.xbe")
        path = Path(__file__).resolve().parents[2] / "docs/lighting/directions.json"
        directions = json.loads(path.read_text(encoding="utf-8"))
        output.mkdir(parents=True, exist_ok=True)
        summary = {}
        for level in LEVELS:
            stem = f"level_{level:02}"
            catalog = catalog_level(args.disc / "levels" / stem, level, directions[str(level)])
            summary[stem] = summarize(catalog)
            write_json(output / f"{stem}.json", catalog)
            print(stem, catalog["name"], summary[stem])
        write_json(output / "index.json", {"schema": 1, "title": title, "levels": summary})
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
