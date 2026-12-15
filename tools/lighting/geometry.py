"""Map visual evidence to world positions without turning it into invented lights."""

from collections import Counter, defaultdict
import math
import re

from disc import Image, placement, transform, unit_vector


FIXTURE = re.compile(r"lamp|bulb|floodlight|whitelight|lightspost|striplight|(?:^|_)lights?(?:_|$)", re.I)


def bounds(minimum, maximum):
    """Represent extents and their midpoint, which need not be the emitter's origin."""
    center = [(lo + hi) * 0.5 for lo, hi in zip(minimum, maximum)]
    return {"center": center, "min": minimum, "max": maximum}


def component_summary(vertices, brightness, edges):
    """Estimate a direction only if the vertex color gradients agree."""
    axes = tuple(zip(*vertices.values()))
    vector = [0.0] * 3
    weight = 0.0
    for a, b in edges:
        gradient = brightness[b] - brightness[a]
        delta = [gradient * (y - x) for x, y in zip(vertices[a], vertices[b])]
        weight += math.hypot(*delta)
        vector = [x + y for x, y in zip(vector, delta)]
    coherence = math.hypot(*vector) / weight if weight else 0.0
    return {**bounds(list(map(min, axes)), list(map(max, axes))),
            "towards_brighter_vertices": unit_vector(vector) if coherence >= 0.5 else None,
            "gradient_agreement": coherence}


def components(image, batch, draw, frames):
    """Split disconnected meshes sharing one additive strip, ignoring degenerate joins."""
    count = image.read(draw + 36, "H")
    indices = image.fields(image.ref(draw, 40), f"{count}H")
    first = image.ref(batch, 4)
    image.require(image.read(batch + 20) == 28 and image.read(draw + 32) == 6, batch,
                  "unknown additive vertex format or primitive")
    positions = {}
    brightness = {}
    for index in set(indices):
        vertex = first + index * 28
        positions[index] = transform(image.fields(vertex, "3f"), frames)
        brightness[index] = sum(image.fields(vertex + 16, "3B"))

    # Weld coordinate duplicates for connectivity, but retain individual vertex colors.
    neighbors = defaultdict(set)
    at_point = {}
    for a, b, c in zip(indices, indices[1:], indices[2:]):
        if len({positions[a], positions[b], positions[c]}) != 3:
            continue
        for i, j in ((a, b), (b, c), (c, a)):
            twin = at_point.setdefault(positions[i], i)
            neighbors[i].update((j, twin))
            neighbors[twin].add(i)
            neighbors[j].add(i)

    parts = []
    while neighbors:
        queue = [next(iter(neighbors))]
        vertices = {}
        edges = []
        while queue:
            node = queue.pop()
            if node not in neighbors:
                continue
            vertices[node] = positions[node]
            next_nodes = sorted(neighbors.pop(node))
            edges.extend((node, other) for other in next_nodes if node < other)
            queue.extend(next_nodes)
        parts.append(component_summary(vertices, brightness, edges))
    return parts


def shader_constants(image, parameters):
    """Keep alpha strengths above one intact, as in the native color vectors."""
    return {"parameter_offset": parameters,
            "rgba": [image.fields(parameters + i, "4f") for i in (16, 32)],
            "scalar": image.read(parameters + 48, "f")}


def additive(image, batch, material, parameters, frames=()):
    """0x16E850 binds two color vectors and a separate scalar for material 0x0A."""
    draws = image.table(image.ref(batch, 12), 48, image.read(batch + 16))
    return {"material_offset": material, "material_tag": f"{image.read(material):08x}",
            **shader_constants(image, parameters),
            "draws": [{"offset": d, "index_count": image.read(d + 36, "H"),
                       "components": components(image, batch, d, frames)} for d in draws]}


def atlas(image, texture):
    """Report stored base-mip statistics, including padding. Swizzle does not affect means."""
    format_id, w, h = image.fields(texture + 52, "3I")
    metadata = {"name": image.name(texture + 68), "size": [w, h], "batch_offsets": []}
    image.require(w and h and format_id in (11, 12), texture, "unexpected baked texture")
    data = image.ref(texture, 4)
    if format_id == 12:
        image.check(data, (w + 3) // 4 * ((h + 3) // 4) * 8)
        return {**metadata, "format": "DXT1", "mean_rgba8": None}

    palette = image.ref(texture, 20)
    colors = image.relative(texture, palette + 4)
    size = image.read(texture + 0x68)
    image.require(1 <= size <= 256, texture, "invalid palette size")
    image.check(data, w * h)
    histogram = Counter(image.data[data:data + w * h])
    image.require(max(histogram) < size, palette, "invalid palette index")
    totals = [0] * 4
    for index, frequency in histogram.items():
        b, g, r, a = image.fields(colors + index * 4, "4B")
        totals = [v + frequency * c for v, c in zip(totals, (r, g, b, a))]
    return {**metadata, "format": "P8", "mean_rgba8": [v / (w * h) for v in totals]}


def glass(image, zone):
    """Read the zone's breakable panels. A pane has a plane, four padded XYZs and UV pairs.

    The Veblensk draw with combiner 0x0820C428 submits the same world coordinates
    in batches of up to 60 quads. Group references are relative to the zone.
    """
    if not image.read(zone + 24):
        return
    group = image.ref(zone, 24)
    count, flags = image.fields(group + 4, "HH")
    for offset in image.table(image.relative(zone, group), 112, count):
        normal = image.fields(offset, "3f")
        image.require(abs(math.hypot(*normal) - 1) < .02, offset, "invalid pane normal")
        corners = [image.fields(offset + 16 * i, "3f") for i in range(1, 5)]
        axes = list(zip(*corners))
        yield {"zone": zone, "offset": offset, "flags": flags, "normal": normal,
               **bounds(list(map(min, axes)), list(map(max, axes)))}


def zones(image: Image):
    """Walk the zone batches relocated by 0x16130, including the two lightmap classes."""
    atlases = {}
    meshes = []
    candidates = []
    moons = []
    panes = []
    classes = Counter()
    for zone in image.table(image.ref(0, 0x1C), 48, image.read(0x90, "H")):
        panes.extend(glass(image, zone))
        for batch in image.table(image.ref(zone, 16), 36, image.read(zone + 20)):
            material = image.relative(zone, batch + 4)
            kind = image.read(material, "B")
            classes[kind] += 1
            if kind == 10:
                params = image.relative(zone, batch)
                mesh = additive(image, batch + 8, material, params)
                image.require(params + 64 * len(mesh["draws"]) == material, batch,
                              "unexpected zone parameter array size")
                # 0x17325A passes the same parameter base for every draw. Retain
                # any additional authored values separately from the actual binding.
                for index, draw in enumerate(mesh["draws"]):
                    authored = shader_constants(image, params + 64 * index)
                    if any(mesh[k] != authored[k] for k in ("rgba", "scalar")):
                        draw["alternate_constants"] = authored
                meshes.append({"batch_offset": batch, **mesh})
                continue

            mapped = kind in (1, 8)
            if mapped:
                texture = image.ref(material, 4)
                if texture not in atlases:
                    atlases[texture] = atlas(image, texture)
                atlases[texture]["batch_offsets"].append(batch)

            slot = 8 if mapped else 4
            if not image.read(material + slot):
                continue
            name = image.name(image.ref(material, slot) + 68)
            if not FIXTURE.search(name) and name.lower() != "moon":
                continue
            for draw in image.table(image.ref(batch + 8, 12), 48, image.read(batch + 24)):
                region = bounds(image.fields(draw + 16, "3f"), image.fields(draw, "3f"))
                record = {"draw_offset": draw, "texture": name, **region}
                if name.lower() == "moon":
                    moons.append({**record, "from_origin": unit_vector(region["center"])})
                else:
                    candidates.append(record)
    return {"batch_classes": dict(classes), "baked_atlases": atlases, "zone_additive": meshes,
            "zone_fixture_candidates": candidates, "moon_draws": moons, "glass_panes": panes}


class Model:
    """Parts and bind transforms indexed by the model fixup at 0x1640B0."""

    def __init__(self, image, offset):
        self.image = image
        self.offset = offset
        self.parts = []
        self.names = set()
        name_table = image.table(image.ref(offset, 0x4C), 4, image.read(offset + 0x50))
        parts = image.table(image.ref(offset, 32), 6, image.read(offset + 36))
        for index, part in enumerate(parts):
            material = image.ref(offset, 56) + image.read(part, "h")
            kind = image.read(material, "B")
            if kind == 10:
                parameters = image.ref(offset, 64) + image.read(part + 2, "h")
                batch = image.ref(offset, 28) + 28 * index
                self.parts.append((batch, material, parameters, image.read(part + 4, "B")))
            else:
                slot = image.read(material + (8 if kind in (1, 8) else 4))
                if 1 <= slot <= len(name_table):
                    name = image.name(image.relative(offset, name_table[slot - 1]))
                    if FIXTURE.search(name):
                        self.names.add(name)

    def bind_frames(self, index):
        """Compose the parent chain used in 0x1CBCA8. The root has no parent."""
        image = self.image
        base = self.offset
        seen = set()
        if index == 255:
            return
        while index != -1:
            image.require(0 <= index < image.read(base + 0x5C) and index not in seen, base,
                          "invalid model transform chain")
            seen.add(index)
            yield image.frame(image.ref(base, 0x54) + index * 64)
            index = image.read(image.ref(base, 0x58) + index * 4, "i")

    def describe(self, placement_frames=()):
        """Return additive parts in model space or at the supplied world placement."""
        parts = []
        for batch, material, params, index in self.parts:
            frames = (*self.bind_frames(index), *placement_frames)
            parts.append({"batch_offset": batch, **additive(self.image, batch, material, params, frames)})
        return {"model_offset": self.offset, "fixture_textures": sorted(self.names), "additive": parts}


def instances(image):
    """Resolve 0x50-byte object placements from the table relocated at 0x1D36AA."""
    models = {key: Model(image, m) for key, m in image.dictionary(image.ref(0, 32)).items()}
    placements = image.table(image.ref(0, 44), 80, image.read(0x92, "H"))
    objects = []
    for offset in placements:
        key = image.key(offset + 64)
        image.require(key in models, offset, "unknown model instance")
        model = models[key]
        if model.names or model.parts:
            frame = image.frame(offset)
            objects.append({"offset": offset, "model": key, "secondary_key": image.key(offset + 72),
                            **placement(frame), **model.describe((frame,))})
    return {"models_scanned": len(models), "placements_scanned": len(placements), "objects": objects}
