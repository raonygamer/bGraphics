"""Extract TIGR effects, including templates without an authored world placement."""

from disc import Image, placement


class EffectLibrary:
    """The v33 TIGR block referenced by LevelDat. The title looks up keys at 0x163F00."""

    def __init__(self, image: Image):
        self.image = image
        self.start = image.ref(0, 0x350)
        image.require(image.fields(self.start, "4sI") == (b"TIGR", 33), self.start, "unknown FX format")
        self.entries = image.dictionary(image.ref(self.start, 8))
        self.layers = image.table(image.ref(self.start, 16), 52, image.read(self.start + 48, "H"))

    def layer(self, index, frame):
        """Follow the layer-to-style mapping in 0x164F84 and the two style tables."""
        image = self.image
        base = self.start
        image.require(0 <= index < len(self.layers), base, "invalid FX layer")
        layer = self.layers[index]
        kind, style = image.fields(layer, "2H")
        image.require(kind in (1, 2), layer, "unknown FX style")
        count = image.read(base + 0x34 + 2 * kind, "H")
        image.require(style < count, layer, "FX style outside table")
        if kind == 1:
            offset = image.ref(base, 40) + style * 224
            texture = image.name(image.ref(offset, 96) + 0x44)
            colors = image.table(offset, 16, 3)
        else:
            offset = image.ref(base, 44) + style * 192
            texture = image.name(offset)
            colors = image.table(offset + 64, 16, 4)
        return {"layer": index, "type": kind, "style_offset": offset, "texture": texture,
                "local_frame": placement(frame), "rgba": [image.fields(i, "4f") for i in colors]}

    def templates(self, models):
        """Pair each referenced model and each layer transform with its effect."""
        image = self.image
        templates = {}
        for key, offset in self.entries.items():
            model = image.key(offset + 0x280)
            if not int(model, 16):
                model = None
            image.require(model is None or model in models, offset, "unknown FX model")
            layers = []
            for slot, index in enumerate(image.fields(offset + 14, "8h")):
                if index != -1:
                    layers.append(self.layer(index, image.frame(offset + 64 + slot * 64)))
            templates[key] = {"offset": offset, "name": image.name(offset, 14),
                              "model": model, "layers": layers}
        return templates

    def placements(self, unit: Image):
        """The 0x130-byte placement records processed by 0x1EB650 and 0x163E50."""
        records = []
        for offset in unit.table(unit.ref(0, 0x34), 0x130, unit.read(0x94, "B")):
            key = unit.key(offset)
            unit.require(key in self.entries, offset, "unresolved FX placement")
            records.append({"offset": offset, "template": key, **placement(unit.frame(offset + 16))})
        return records
