"""Checked reads of the USA disc's little-endian resources and RenderWare frames."""

import hashlib
import math
from pathlib import Path
import struct


class Image:
    """An unrelocated disc file. References and dictionary offsets are relative to their owner."""

    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()

    def require(self, condition, offset, reason):
        """Fail at the offending file offset rather than producing a partial catalog."""
        if not condition:
            raise ValueError(f"{self.path} + {offset:#x}: {reason}")

    def check(self, offset, length):
        self.require(0 <= offset <= offset + length <= len(self.data), offset, "invalid span")

    def fields(self, offset, layout):
        self.check(offset, struct.calcsize("<" + layout))
        values = struct.unpack_from("<" + layout, self.data, offset)
        if "f" in layout:
            self.require(all(map(math.isfinite, values)), offset, "non-finite float")
        return values

    def read(self, offset, layout="I"):
        return self.fields(offset, layout)[0]

    def ref(self, base, field):
        """Resolve a displacement stored within its owner."""
        return self.relative(base, base + field)

    def relative(self, base, pointer):
        """Resolve an entry in another table relative to the enclosing resource."""
        target = base + self.read(pointer, "i")
        self.check(target, 1)
        return target

    def table(self, start, stride, count):
        self.check(start, count * stride)
        return range(start, start + count * stride, stride)

    def name(self, offset, length=32):
        self.check(offset, length)
        return self.data[offset:offset + length].partition(b"\0")[0].decode("ascii")

    def key(self, offset):
        return f"{self.read(offset, 'Q'):016x}"

    def dictionary(self, base):
        """Index the same 64-bit resource IDs used by the title's dictionary lookup."""
        resources = {}
        for entry in self.table(self.ref(base, 12), 16, self.read(base + 8)):
            key = self.key(entry)
            self.require(key not in resources, entry, "duplicate resource ID")
            resources[key] = self.relative(base, entry + 8)
        return resources

    def frame(self, offset):
        """The fourth word of each row carries flags or padding, not a coordinate."""
        return tuple(self.fields(offset + row * 16, "3f") for row in range(4))


def transform(point, frames):
    """Apply object, parent and placement transforms in row-vector order."""
    for frame in frames:
        point = tuple(x * point[0] + y * point[1] + z * point[2] + t for x, y, z, t in zip(*frame))
    return point


def unit_vector(vector):
    """Normalize a nonzero direction, leaving missing directions unknown."""
    length = math.hypot(*vector)
    return [x / length for x in vector] if length > 1e-8 else None


def placement(frame):
    """Preserve authored orientation separately from any inferred optical direction."""
    return {"position": frame[3], "frame_forward": unit_vector(frame[2])}


def verify_title(path):
    """Verify the USA revision and the two SetLight paths and slot controls in its XBE."""
    image = Image(path)
    digest = hashlib.sha1(image.data).hexdigest()
    image.require(digest == "c5bfed25449c8212d7a976f15246e87ead57713f", 0, "unsupported XBE")
    calls = {"set_light": (0x26AE50, [0x46B21, 0x46E25]),
             "light_enable": (0x26B210, [0x46E59, 0x46E79, 0x46EC9])}
    for target, sites in calls.values():
        for site in sites:
            offset = site - 0x10000
            opcode, delta = image.fields(offset, "Bi")
            image.require(opcode == 0xE8 and site + 5 + delta == target, offset, "unexpected call")
    # The local light path loads the constant and quadratic coefficients from .rdata.
    constant = image.read(0x295C74 - 0x11FE0, "f")
    quadratic = image.read(0x295C7C - 0x11FE0, "f")
    return {"sha1": digest, "call_sites": {k: v[1] for k, v in calls.items()},
            "attenuation_constant": constant, "attenuation_quadratic_numerator": quadratic}
