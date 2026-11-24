"""Reads Fallout: New Vegas plugins (TES4 format, form version 15) and writes the test cell's ESP.

Reading: every record of a master, nested groups included, for EditorID lookups and for the vanilla subrecord sizes
the self test compares against. Writing: records, nested cell and worldspace groups, a stable form ID allocator and the
TES4 header with its record count and next object ID.
"""

import struct
import zlib
from dataclasses import dataclass, field

RECORD_HEADER = struct.Struct("<4sIIIIHH")  # type, data size, flags, form ID, revision, form version, unknown
GROUP_HEADER = struct.Struct("<4sI4siHHHH")  # "GRUP", group size, label, group type, stamp, unknown, version, unknown
FLAG_MASTER = 0x00000001
FLAG_PERSISTENT = 0x00000400
FLAG_COMPRESSED = 0x00040000
FORM_VERSION = 15

GROUP_TOP = 0
GROUP_WORLD_CHILDREN = 1
GROUP_INTERIOR_BLOCK = 2
GROUP_INTERIOR_SUB_BLOCK = 3
GROUP_EXTERIOR_BLOCK = 4
GROUP_EXTERIOR_SUB_BLOCK = 5
GROUP_CELL_CHILDREN = 6
GROUP_CELL_PERSISTENT = 8
GROUP_CELL_TEMPORARY = 9

# The order of the top-level groups in a plugin, as FalloutNV.esm has them (only the types this tool writes).
TOP_GROUP_ORDER = [b"STAT", b"CONT", b"ACTI", b"LIGH", b"CELL", b"WRLD"]


@dataclass
class Subrecord:
    type: bytes
    data: bytes


@dataclass
class Record:
    type: bytes
    flags: int
    form_id: int
    subrecords: list = field(default_factory=list)
    revision: int = 0
    version: int = FORM_VERSION
    unknown: int = 0

    def get(self, sub_type: bytes):
        for sub in self.subrecords:
            if sub.type == sub_type:
                return sub
        return None

    @property
    def editor_id(self) -> str:
        sub = self.get(b"EDID")
        return sub.data.rstrip(b"\0").decode("cp1252") if sub else ""


def zstring(text: str) -> bytes:
    return text.encode("cp1252") + b"\0"


def sub(sub_type: bytes, data: bytes) -> Subrecord:
    return Subrecord(sub_type, data)


# ---- Reading ----------------------------------------------------------------------------------------------------


def parse_subrecords(data: bytes) -> list:
    subs = []
    pos = 0
    big_size = None
    while pos < len(data):
        sub_type, size = struct.unpack_from("<4sH", data, pos)
        pos += 6
        if sub_type == b"XXXX":
            big_size = struct.unpack_from("<I", data, pos)[0]
            pos += size
            continue
        if big_size is not None:
            size, big_size = big_size, None
        subs.append(Subrecord(sub_type, data[pos:pos + size]))
        pos += size
    return subs


class Plugin:
    """Every record of a plugin file, in file order, with the group path above each one."""

    def __init__(self, path: str, types=None):
        """`types`: the record types to keep (all when None)."""
        self.types = set(types) if types is not None else None
        with open(path, "rb") as f:
            self.data = f.read()
        d = self.data
        rtype, size, *_ = RECORD_HEADER.unpack_from(d, 0)
        if rtype != b"TES4":
            raise ValueError(f"{path}: not a TES4 plugin")
        self.header = Record(b"TES4", 0, 0, parse_subrecords(d[RECORD_HEADER.size:RECORD_HEADER.size + size]))
        self.records = []  # (record, group path as a tuple of (group type, label))
        self._walk(RECORD_HEADER.size + size, len(d), ())
        self._by_edid = {}
        for rec, _ in self.records:
            edid = rec.editor_id
            if edid:
                self._by_edid.setdefault((rec.type, edid.lower()), rec)

    def _walk(self, pos: int, end: int, path: tuple):
        d = self.data
        while pos < end:
            if d[pos:pos + 4] == b"GRUP":
                _, gsize, label, gtype, *_ = GROUP_HEADER.unpack_from(d, pos)
                self._walk(pos + GROUP_HEADER.size, pos + gsize, path + ((gtype, label),))
                pos += gsize
                continue
            rtype, size, flags, form_id, revision, version, unknown = RECORD_HEADER.unpack_from(d, pos)
            body = d[pos + RECORD_HEADER.size:pos + RECORD_HEADER.size + size]
            pos += RECORD_HEADER.size + size
            if self.types is not None and rtype not in self.types:
                continue
            if flags & FLAG_COMPRESSED:
                # Raw deflate after the size and the zlib header: some vanilla records carry a wrong checksum.
                body = zlib.decompressobj(-15).decompress(body[6:])
            self.records.append((Record(rtype, flags & ~FLAG_COMPRESSED, form_id, parse_subrecords(body), revision,
                                        version, unknown), path))

    def lookup(self, record_type: bytes, editor_id: str):
        """The record of this type with this EditorID (case-insensitive), or None."""
        return self._by_edid.get((record_type, editor_id.lower()))

    def of_type(self, record_type: bytes):
        return [rec for rec, _ in self.records if rec.type == record_type]


def lookup(master_path: str, record_type: bytes, editor_id: str):
    """(form ID, record) of a master's record by EditorID; raises KeyError when it has none."""
    rec = Plugin(master_path).lookup(record_type, editor_id)
    if rec is None:
        raise KeyError(f"{record_type.decode()} {editor_id} not found in {master_path}")
    return rec.form_id, rec


# ---- Writing ----------------------------------------------------------------------------------------------------


def write_subrecords(subs: list) -> bytes:
    out = bytearray()
    for s in subs:
        if len(s.data) > 0xFFFF:
            out += struct.pack("<4sHI", b"XXXX", 4, len(s.data))
            out += struct.pack("<4sH", s.type, 0)
        else:
            out += struct.pack("<4sH", s.type, len(s.data))
        out += s.data
    return bytes(out)


def record_bytes(rec: Record) -> bytes:
    body = write_subrecords(rec.subrecords)
    return RECORD_HEADER.pack(rec.type, len(body), rec.flags, rec.form_id, rec.revision, rec.version,
                              rec.unknown) + body


def group_bytes(label: bytes, group_type: int, content: bytes) -> bytes:
    return GROUP_HEADER.pack(b"GRUP", GROUP_HEADER.size + len(content), label, group_type, 0, 0, FORM_VERSION,
                             0) + content


def form_label(form_id: int) -> bytes:
    return struct.pack("<I", form_id)


def grid_label(x: int, y: int) -> bytes:
    return struct.pack("<hh", y, x)


class FormIds:
    """Hands out this plugin's form IDs in call order, starting at 0x800 in the plugin's own load order slot (the
    index after its masters). The same generation order gives the same IDs on every run."""

    def __init__(self, master_count: int, first: int = 0x800):
        self.prefix = master_count << 24
        self.next = first
        self.names = {}

    def new(self, name: str) -> int:
        if name in self.names:
            raise ValueError(f"form name {name} used twice")
        form_id = self.prefix | self.next
        self.next += 1
        self.names[name] = form_id
        return form_id

    def __getitem__(self, name: str) -> int:
        return self.names[name]


@dataclass
class Cell:
    record: Record
    persistent: list = field(default_factory=list)
    temporary: list = field(default_factory=list)
    grid: tuple = None  # (x, y) for exterior cells

    def children_bytes(self) -> bytes:
        content = b""
        if self.persistent:
            content += group_bytes(form_label(self.record.form_id), GROUP_CELL_PERSISTENT,
                                   b"".join(record_bytes(r) for r in self.persistent))
        if self.temporary:
            content += group_bytes(form_label(self.record.form_id), GROUP_CELL_TEMPORARY,
                                   b"".join(record_bytes(r) for r in self.temporary))
        if not content:
            return b""
        return group_bytes(form_label(self.record.form_id), GROUP_CELL_CHILDREN, content)


@dataclass
class World:
    record: Record
    persistent_cell: Cell
    cells: list = field(default_factory=list)


def interior_block(form_id: int):
    """An interior cell's block and sub-block: the last and the second to last decimal digit of its object index."""
    index = form_id & 0xFFFFFF
    return index % 10, (index // 10) % 10


def exterior_block(x: int, y: int):
    return (x // 32, y // 32), (x // 8, y // 8)


class PluginWriter:
    def __init__(self, masters: list, author: str, description: str):
        self.masters = masters
        self.author = author
        self.description = description
        self.ids = FormIds(len(masters))
        self.top = {t: [] for t in TOP_GROUP_ORDER}
        self.interiors = []
        self.worlds = []

    def add(self, rec: Record):
        self.top[rec.type].append(rec)
        return rec

    def count(self) -> int:
        """Records and groups, as the HEDR count holds them."""
        return self._count

    def build(self) -> bytes:
        self._count = 0
        groups = b""
        for rtype in TOP_GROUP_ORDER:
            content = b""
            if rtype == b"CELL":
                content = self._interiors()
            elif rtype == b"WRLD":
                content = self._worlds()
            else:
                for rec in self.top[rtype]:
                    content += record_bytes(rec)
                    self._count += 1
            if content:
                groups += group_bytes(rtype, GROUP_TOP, content)
                self._count += 1
        header_subs = [sub(b"HEDR", struct.pack("<fII", 1.34, self._count, self.ids.next)),
                       sub(b"CNAM", zstring(self.author)), sub(b"SNAM", zstring(self.description))]
        for master in self.masters:
            header_subs.append(sub(b"MAST", zstring(master)))
            header_subs.append(sub(b"DATA", struct.pack("<Q", 0)))
        return record_bytes(Record(b"TES4", 0, 0, header_subs)) + groups

    def _cell_bytes(self, cell: Cell) -> bytes:
        self._count += 1 + len(cell.persistent) + len(cell.temporary)
        children = cell.children_bytes()
        self._count += (1 if children else 0) + (1 if cell.persistent else 0) + (1 if cell.temporary else 0)
        return record_bytes(cell.record) + children

    def _interiors(self) -> bytes:
        blocks = {}
        for cell in self.interiors:
            b, s = interior_block(cell.record.form_id)
            blocks.setdefault(b, {}).setdefault(s, []).append(cell)
        out = b""
        for b in sorted(blocks):
            block_content = b""
            for s in sorted(blocks[b]):
                content = b"".join(self._cell_bytes(c) for c in blocks[b][s])
                block_content += group_bytes(struct.pack("<i", s), GROUP_INTERIOR_SUB_BLOCK, content)
                self._count += 1
            out += group_bytes(struct.pack("<i", b), GROUP_INTERIOR_BLOCK, block_content)
            self._count += 1
        return out

    def _worlds(self) -> bytes:
        out = b""
        for world in self.worlds:
            out += record_bytes(world.record)
            self._count += 1
            content = self._cell_bytes(world.persistent_cell)
            blocks = {}
            for cell in world.cells:
                block, sub_block = exterior_block(*cell.grid)
                blocks.setdefault(block, {}).setdefault(sub_block, []).append(cell)
            for block in sorted(blocks, key=lambda g: (g[1], g[0])):
                block_content = b""
                for sub_block in sorted(blocks[block], key=lambda g: (g[1], g[0])):
                    cells = b"".join(self._cell_bytes(c) for c in blocks[block][sub_block])
                    block_content += group_bytes(grid_label(*sub_block), GROUP_EXTERIOR_SUB_BLOCK, cells)
                    self._count += 1
                content += group_bytes(grid_label(*block), GROUP_EXTERIOR_BLOCK, block_content)
                self._count += 1
            out += group_bytes(form_label(world.record.form_id), GROUP_WORLD_CHILDREN, content)
            self._count += 1
        return out


# ---- Record builders --------------------------------------------------------------------------------------------


def obnd(bounds) -> Subrecord:
    """Object bounds in game units: (x1, y1, z1, x2, y2, z2), rounded to whole units."""
    vals = [max(-32768, min(32767, int(round(v)))) for v in bounds]
    return sub(b"OBND", struct.pack("<6h", *vals))


def modl(path: str) -> Subrecord:
    return sub(b"MODL", zstring(path))


def stat(form_id: int, edid: str, model: str, bounds) -> Record:
    return Record(b"STAT", 0, form_id, [sub(b"EDID", zstring(edid)), obnd(bounds), modl(model)])


def cont(form_id: int, edid: str, name: str, model: str, bounds) -> Record:
    """A container with no items: DATA is flags (0) and weight (0)."""
    return Record(b"CONT", 0, form_id, [sub(b"EDID", zstring(edid)), obnd(bounds), sub(b"FULL", zstring(name)),
                                        modl(model), sub(b"DATA", struct.pack("<Bf", 0, 0.0))])


def acti(form_id: int, edid: str, name: str, model: str, bounds) -> Record:
    return Record(b"ACTI", 0, form_id, [sub(b"EDID", zstring(edid)), obnd(bounds), sub(b"FULL", zstring(name)),
                                        modl(model)])


LIGHT_DYNAMIC = 0x1


def ligh(form_id: int, edid: str, radius: int, color, flags: int = LIGHT_DYNAMIC, falloff: float = 1.0,
         fade: float = 1.0) -> Record:
    """A light with no model. DATA: time (-1 = always), radius, color (r, g, b, 0), flags, falloff exponent, FOV,
    value, weight."""
    r, g, b = color
    data = struct.pack("<iI4BIffIf", -1, radius, r, g, b, 0, flags, falloff, 90.0, 0, 0.0)
    return Record(b"LIGH", 0, form_id, [sub(b"EDID", zstring(edid)), obnd((-16, -16, -16, 16, 16, 16)),
                                        sub(b"DATA", data), sub(b"FNAM", struct.pack("<f", fade))])


CELL_INTERIOR = 0x01
# XCLW of a cell without water, as vanilla interiors carry it. Without XCLW the engine puts water at height 0.
NO_WATER_HEIGHT = -2147483648.0
CELL_HAS_WATER = 0x02
CELL_BEHAVE_EXTERIOR = 0x80


def xcll(ambient, directional, fog_color=(0, 0, 0), fog_near=0.0, fog_far=100000.0, rot_xy=0, rot_z=0,
         directional_fade=1.0, clip=100000.0, fog_power=1.0) -> Subrecord:
    """Interior lighting: ambient, directional and fog colors (r, g, b, 0), fog near / far, directional rotation XY
    and Z, directional fade, fog clip distance, fog power."""
    return sub(b"XCLL", struct.pack("<4B4B4Bffiifff", *ambient, 0, *directional, 0, *fog_color, 0,
                                    fog_near, fog_far, rot_xy, rot_z, directional_fade, clip, fog_power))


def interior_cell(form_id: int, edid: str, name: str, ambient, directional, fog_far: float = 200000.0) -> Record:
    """An interior cell lit by its own XCLL alone: no lighting template (LTMP 0), nothing inherited (LNAM 0) and no
    water (no has-water flag, XCLW at the no-water height)."""
    return Record(b"CELL", 0, form_id, [
        sub(b"EDID", zstring(edid)), sub(b"FULL", zstring(name)), sub(b"DATA", bytes([CELL_INTERIOR])),
        xcll(ambient, directional, fog_far=fog_far, clip=fog_far), sub(b"LTMP", struct.pack("<I", 0)),
        sub(b"LNAM", struct.pack("<I", 0)), sub(b"XCLW", struct.pack("<f", NO_WATER_HEIGHT))])


def exterior_cell(form_id: int, edid: str, name: str, x: int, y: int) -> Record:
    """XCLC: grid X, grid Y and the land-hide flags (none). No water: no has-water flag, XCLW at the no-water
    height."""
    subs = [sub(b"EDID", zstring(edid))] if edid else []
    if name:
        subs.append(sub(b"FULL", zstring(name)))
    subs += [sub(b"DATA", bytes([0])), sub(b"XCLC", struct.pack("<iiI", x, y, 0)),
             sub(b"XCLW", struct.pack("<f", NO_WATER_HEIGHT))]
    return Record(b"CELL", 0, form_id, subs)


def world_persistent_cell(form_id: int) -> Record:
    return Record(b"CELL", FLAG_PERSISTENT, form_id, [sub(b"DATA", bytes([0]))])


WORLD_SMALL = 0x01
WORLD_NO_FAST_TRAVEL = 0x02
WORLD_NO_LOD_WATER = 0x10


def wrld(form_id: int, edid: str, name: str, climate: int, water: int, image_space: int, bounds_cells,
         flags: int, water_height: float = -2048.0) -> Record:
    """A worldspace with its own climate and no parent. NAM2 / NAM3: water and LOD water type, NAM4: LOD water
    height, DNAM: default land and water height, MNAM: no world map, ONAM: world map scale and offset, INAM: image
    space, NAM0 / NAM9: the south-west and north-east corners in game units, NNAM: no canopy shadow."""
    (x0, y0), (x1, y1) = bounds_cells
    return Record(b"WRLD", 0, form_id, [
        sub(b"EDID", zstring(edid)), sub(b"FULL", zstring(name)), sub(b"CNAM", struct.pack("<I", climate)),
        sub(b"NAM2", struct.pack("<I", water)), sub(b"NAM3", struct.pack("<I", water)),
        sub(b"NAM4", struct.pack("<f", water_height)), sub(b"DNAM", struct.pack("<ff", 0.0, water_height)),
        sub(b"MNAM", bytes(16)), sub(b"ONAM", struct.pack("<fff", 1.0, 0.0, 0.0)),
        sub(b"INAM", struct.pack("<I", image_space)), sub(b"DATA", bytes([flags])),
        sub(b"NAM0", struct.pack("<ff", x0 * 4096.0, y0 * 4096.0)),
        sub(b"NAM9", struct.pack("<ff", (x1 + 1) * 4096.0, (y1 + 1) * 4096.0)),
        sub(b"NNAM", bytes([0])),
    ])


def refr(form_id: int, base: int, pos, rot=(0.0, 0.0, 0.0), scale: float = 1.0, persistent: bool = False,
         edid: str = "") -> Record:
    """A placed reference. DATA: position (game units) and rotation (radians)."""
    subs = [sub(b"EDID", zstring(edid))] if edid else []
    subs.append(sub(b"NAME", struct.pack("<I", base)))
    if abs(scale - 1.0) > 1e-6:
        subs.append(sub(b"XSCL", struct.pack("<f", scale)))
    subs.append(sub(b"DATA", struct.pack("<6f", *pos, *rot)))
    return Record(b"REFR", FLAG_PERSISTENT if persistent else 0, form_id, subs)
