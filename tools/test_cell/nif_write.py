"""Writes Fallout: New Vegas NIF files (Gamebryo 20.2.0.7, user version 11, BS version 34) for the test cell.

Each file is a BSFadeNode root over one or more NiTriShape parts (positions, normals, tangents and bitangents inline,
one UV set, no vertex colors), each with a NiMaterialProperty, a BSShaderPPLightingProperty and a BSShaderTextureSet
(diffuse, normal, optional glow). An optional static box collision hangs on the root: bhkCollisionObject >
bhkRigidBody > bhkBoxShape, with a BSXFlags (havok) extra data, in the game's block order (shape, body, collision
object). Block layouts were measured against the game's own files by size and field values; nothing is taken from
nif.xml.

Primitives: box, single-sided panel and UV sphere, all centered on their origin.
"""

import math
import struct
from dataclasses import dataclass, field

NIF_VERSION = 0x14020007
USER_VERSION = 11
BS_VERSION = 34
HEADER_LINE = b"Gamebryo File Format, Version 20.2.0.7\n"
AV_FLAGS = 0x0008000E  # NiAVObject flags most vanilla statics carry
HAVOK_SCALE = 7.0  # game units per Havok unit
BSX_HAVOK = 0x2
CONSISTENCY_STATIC = 0x4000
BS_VECTOR_FLAGS = 0x1001  # one UV set, tangents and bitangents present
SHADER_TYPE_DEFAULT = 1
SHADER_FLAGS1 = 0x82000000  # shadow map and z-buffer test, as vanilla statics
SHADER_FLAG1_SPECULAR = 0x1
SHADER_FLAGS2 = 0x1  # z-buffer write
CLAMP_WRAP_S_WRAP_T = 3
HAVOK_LAYER_STATIC = 1
HAVOK_MATERIAL_STONE = 0
MOTION_FIXED = 7
DEACTIVATOR_SPATIAL = 2
SOLVER_DEACTIVATION_OFF = 1
QUALITY_FIXED = 1
BOX_RADIUS = 0.1  # Havok units, as vanilla boxes


@dataclass
class Mesh:
    """Triangle geometry: per-vertex position, normal, tangent, bitangent and UV; triangles as index triples."""
    positions: list = field(default_factory=list)
    normals: list = field(default_factory=list)
    tangents: list = field(default_factory=list)
    bitangents: list = field(default_factory=list)
    uvs: list = field(default_factory=list)
    triangles: list = field(default_factory=list)

    def add_quad(self, corners, normal, tangent, bitangent, uv_corners):
        """Two triangles over four corners in counter-clockwise order seen from the normal's side."""
        base = len(self.positions)
        for c, uv in zip(corners, uv_corners):
            self.positions.append(tuple(c))
            self.normals.append(tuple(normal))
            self.tangents.append(tuple(tangent))
            self.bitangents.append(tuple(bitangent))
            self.uvs.append(tuple(uv))
        self.triangles += [(base, base + 1, base + 2), (base, base + 2, base + 3)]


@dataclass
class Part:
    """One NiTriShape: its geometry and material."""
    name: str
    mesh: Mesh
    diffuse: str
    normal: str
    glow: str = ""
    glossiness: float = 10.0
    specular: tuple = (0.0, 0.0, 0.0)
    emissive: tuple = (0.0, 0.0, 0.0)
    specular_on: bool = False


# ---- Primitives -------------------------------------------------------------------------------------------------


def box(sx: float, sy: float, sz: float) -> Mesh:
    """A box of these full sizes, each face mapped to the whole texture."""
    hx, hy, hz = sx / 2, sy / 2, sz / 2
    m = Mesh()
    uv = [(0, 1), (1, 1), (1, 0), (0, 0)]
    faces = [
        ((0, -1, 0), (1, 0, 0), [(-hx, -hy, -hz), (hx, -hy, -hz), (hx, -hy, hz), (-hx, -hy, hz)]),
        ((0, 1, 0), (-1, 0, 0), [(hx, hy, -hz), (-hx, hy, -hz), (-hx, hy, hz), (hx, hy, hz)]),
        ((1, 0, 0), (0, 1, 0), [(hx, -hy, -hz), (hx, hy, -hz), (hx, hy, hz), (hx, -hy, hz)]),
        ((-1, 0, 0), (0, -1, 0), [(-hx, hy, -hz), (-hx, -hy, -hz), (-hx, -hy, hz), (-hx, hy, hz)]),
        ((0, 0, 1), (1, 0, 0), [(-hx, -hy, hz), (hx, -hy, hz), (hx, hy, hz), (-hx, hy, hz)]),
        ((0, 0, -1), (1, 0, 0), [(-hx, hy, -hz), (hx, hy, -hz), (hx, -hy, -hz), (-hx, -hy, -hz)]),
    ]
    for n, t, corners in faces:
        b = cross(n, t)
        m.add_quad(corners, n, t, neg(b), uv)
    return m


def panel(w: float, h: float) -> Mesh:
    """A single-sided quad in the XZ plane facing -Y: U runs along +X, V down along -Z (V 0 at the top edge)."""
    hw, hh = w / 2, h / 2
    m = Mesh()
    m.add_quad([(-hw, 0, -hh), (hw, 0, -hh), (hw, 0, hh), (-hw, 0, hh)], (0, -1, 0), (1, 0, 0), (0, 0, -1),
               [(0, 1), (1, 1), (1, 0), (0, 0)])
    return m


def floor_panel(w: float, d: float) -> Mesh:
    """A single-sided quad in the XY plane facing +Z; U along +X, V along -Y."""
    hw, hd = w / 2, d / 2
    m = Mesh()
    m.add_quad([(-hw, -hd, 0), (hw, -hd, 0), (hw, hd, 0), (-hw, hd, 0)], (0, 0, 1), (1, 0, 0), (0, -1, 0),
               [(0, 1), (1, 1), (1, 0), (0, 0)])
    return m


def sphere(radius: float, rings: int = 16, segments: int = 32) -> Mesh:
    """A UV sphere: U around Z, V from the top pole down."""
    m = Mesh()
    for r in range(rings + 1):
        theta = math.pi * r / rings
        for s in range(segments + 1):
            phi = 2 * math.pi * s / segments
            n = (math.sin(theta) * math.cos(phi), math.sin(theta) * math.sin(phi), math.cos(theta))
            t = (-math.sin(phi), math.cos(phi), 0.0)
            m.positions.append(tuple(radius * c for c in n))
            m.normals.append(n)
            m.tangents.append(t)
            m.bitangents.append(neg(cross(n, t)))
            m.uvs.append((s / segments, r / rings))
    row = segments + 1
    for r in range(rings):
        for s in range(segments):
            a, b = r * row + s, r * row + s + 1
            c, d = a + row, b + row
            if r > 0:
                m.triangles.append((a, c, b))
            if r < rings - 1:
                m.triangles.append((b, c, d))
    return m


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def neg(a):
    return tuple(-c for c in a)


# ---- Writer -----------------------------------------------------------------------------------------------------


class _Blocks:
    def __init__(self):
        self.kinds = []
        self.data = []

    def add(self, kind: str, data: bytes = b"") -> int:
        self.kinds.append(kind)
        self.data.append(data)
        return len(self.kinds) - 1

    def set(self, index: int, data: bytes):
        self.data[index] = data


def _sized(s: str) -> bytes:
    b = s.encode("cp1252")
    return struct.pack("<I", len(b)) + b


def _short(s: str) -> bytes:
    b = s.encode("cp1252") + b"\0"
    return bytes([len(b)]) + b


IDENTITY = (1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0)


def _object_net(name: int, extras=(), controller: int = -1) -> bytes:
    return struct.pack("<iI", name, len(extras)) + b"".join(struct.pack("<i", e) for e in extras) + \
        struct.pack("<i", controller)


def _av_object(name: int, extras, props, collision: int) -> bytes:
    return _object_net(name, extras) + struct.pack("<I3f9ff", AV_FLAGS, 0.0, 0.0, 0.0, *IDENTITY, 1.0) + \
        struct.pack("<I", len(props)) + b"".join(struct.pack("<i", p) for p in props) + struct.pack("<i", collision)


def _tri_shape_data(mesh: Mesh) -> bytes:
    nv = len(mesh.positions)
    if nv > 0xFFFF or len(mesh.triangles) > 0xFFFF:
        raise ValueError("mesh too large for one NiTriShapeData")
    out = bytearray(struct.pack("<iHBBB", 0, nv, 0, 0, 1))
    for p in mesh.positions:
        out += struct.pack("<3f", *p)
    out += struct.pack("<HB", BS_VECTOR_FLAGS, 1)
    for n in mesh.normals:
        out += struct.pack("<3f", *n)
    for t in mesh.tangents:
        out += struct.pack("<3f", *t)
    for b in mesh.bitangents:
        out += struct.pack("<3f", *b)
    lo = [min(p[i] for p in mesh.positions) for i in range(3)]
    hi = [max(p[i] for p in mesh.positions) for i in range(3)]
    center = [(a + b) / 2 for a, b in zip(lo, hi)]
    radius = max(math.dist(center, p) for p in mesh.positions)
    out += struct.pack("<4f", *center, radius)
    out += struct.pack("<B", 0)  # no vertex colors
    for u, v in mesh.uvs:
        out += struct.pack("<2f", u, v)
    out += struct.pack("<Hi", CONSISTENCY_STATIC, -1)
    nt = len(mesh.triangles)
    out += struct.pack("<HIB", nt, nt * 3, 1)
    for t in mesh.triangles:
        out += struct.pack("<3H", *t)
    out += struct.pack("<H", 0)  # no match groups
    return bytes(out)


def _rigid_body(shape: int) -> bytes:
    """A fixed (static layer) body at the root's origin, with the values vanilla static bodies carry."""
    filt = struct.pack("<BBH", HAVOK_LAYER_STATIC, 0, 0)
    out = bytearray()
    out += struct.pack("<i", shape) + filt
    out += struct.pack("<IB3x", 0, 1)  # unused, broadphase type (AABB), unused
    out += struct.pack("<III", 0, 0, 0x80000000)  # cinfo property: data, size, capacity and flags
    out += struct.pack("<BBH", 1, 0, 0xFFFF)  # collision response, unused, process contact callback delay
    out += struct.pack("<I", 0x80000000)  # unknown, as vanilla fixed bodies
    out += filt  # havok filter copy
    out += struct.pack("<I", 0)  # unused
    out += struct.pack("<BBH", 1, 0, 0xFFFF)
    out += struct.pack("<I", 2)  # unknown, as vanilla fixed bodies
    out += struct.pack("<4f", 0.0, 0.0, 0.0, 0.0)  # translation
    out += struct.pack("<4f", 0.0, 0.0, 0.0, 1.0)  # rotation quaternion (x, y, z, w)
    out += struct.pack("<4f", 0.0, 0.0, 0.0, 0.0)  # linear velocity
    out += struct.pack("<4f", 0.0, 0.0, 0.0, 0.0)  # angular velocity
    out += bytes(48)  # inertia tensor
    out += struct.pack("<4f", 0.0, 0.0, 0.0, 0.0)  # center of mass
    out += struct.pack("<f", 0.0)  # mass
    out += struct.pack("<7f", 0.1, 0.05, 0.5, 0.4, 1068.0, 31.57, 0.15)  # damping, friction, restitution, limits
    out += struct.pack("<4B", MOTION_FIXED, DEACTIVATOR_SPATIAL, SOLVER_DEACTIVATION_OFF, QUALITY_FIXED)
    out += struct.pack("<III", 0, 0, 3)  # unknown, as vanilla fixed bodies
    out += struct.pack("<II", 0, 0)  # constraints, body flags
    return bytes(out)


def _box_shape(half_extents) -> bytes:
    dims = [max(h / HAVOK_SCALE - BOX_RADIUS, 0.005) for h in half_extents]
    return struct.pack("<If8x4f", HAVOK_MATERIAL_STONE, BOX_RADIUS, *dims, 0.0)


def write_nif(parts: list, collision_half_extents=None) -> bytes:
    """A NIF of these parts under a BSFadeNode root; with `collision_half_extents` (game units) a static box
    collision centered on the origin.

    Block order follows the game's own files: the root, BSXFlags, then the Havok chain with every block after the
    ones it links to (bhkBoxShape, bhkRigidBody, bhkCollisionObject), then the shapes. The engine sets up Havok
    objects in file order, so a body before its shape reads a null shape."""
    blocks = _Blocks()
    strings = ["Scene Root"]
    root = blocks.add("BSFadeNode")
    bsx = blocks.add("BSXFlags", struct.pack("<iI", 1, BSX_HAVOK)) if collision_half_extents else -1
    collision = -1
    if collision_half_extents:
        strings.append("BSX")
        box_shape = blocks.add("bhkBoxShape", _box_shape(collision_half_extents))
        body = blocks.add("bhkRigidBody", _rigid_body(box_shape))
        collision = blocks.add("bhkCollisionObject", struct.pack("<iHi", root, 1, body))
    shapes = []
    for part in parts:
        strings.append(part.name)
        name = len(strings) - 1
        shape = blocks.add("NiTriShape")
        mat = blocks.add("NiMaterialProperty", _object_net(-1) + struct.pack(
            "<3f3ffff", *part.specular, *part.emissive, part.glossiness, 1.0, 1.0))
        shader = blocks.add("BSShaderPPLightingProperty")
        texset = blocks.add("BSShaderTextureSet", struct.pack("<i", 6) + b"".join(
            _sized(t) for t in (part.diffuse, part.normal, part.glow, "", "", "")))
        flags1 = SHADER_FLAGS1 | (SHADER_FLAG1_SPECULAR if part.specular_on else 0)
        blocks.set(shader, _object_net(-1) + struct.pack("<HIIIfIiffff", 1, SHADER_TYPE_DEFAULT, flags1, SHADER_FLAGS2,
                                                         1.0, CLAMP_WRAP_S_WRAP_T, texset, 0.0, 0, 4.0, 1.0))
        data = blocks.add("NiTriShapeData", _tri_shape_data(part.mesh))
        blocks.set(shape, _av_object(name, (), (mat, shader), -1) + struct.pack("<iiIiB", data, -1, 0, 0, 0))
        shapes.append(shape)
    extras = (bsx,) if bsx >= 0 else ()
    blocks.set(root, _av_object(0, extras, (), collision) + struct.pack("<I", len(shapes)) +
               b"".join(struct.pack("<i", s) for s in shapes) + struct.pack("<I", 0))

    types = []
    for k in blocks.kinds:
        if k not in types:
            types.append(k)
    out = bytearray(HEADER_LINE)
    out += struct.pack("<IBII", NIF_VERSION, 1, USER_VERSION, len(blocks.kinds))
    out += struct.pack("<I", BS_VERSION) + _short("NVRTX") + _short("") + _short("")
    out += struct.pack("<H", len(types)) + b"".join(_sized(t) for t in types)
    out += b"".join(struct.pack("<H", types.index(k)) for k in blocks.kinds)
    out += b"".join(struct.pack("<I", len(d)) for d in blocks.data)
    out += struct.pack("<II", len(strings), max(len(s) for s in strings))
    out += b"".join(_sized(s) for s in strings)
    out += struct.pack("<I", 0)  # groups
    out += b"".join(blocks.data)
    out += struct.pack("<Ii", 1, root)  # roots
    return bytes(out)
