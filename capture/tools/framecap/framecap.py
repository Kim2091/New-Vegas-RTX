#!/usr/bin/env python3
"""Reads frame recordings (.framecap), which the proxy writes (docs/frame-tools.md).

    framecap.py info FILE                       what is in the file, and what the recorder could not read
    framecap.py list FILE [filters]             one line per draw
    framecap.py show FILE DRAW                  everything about one draw, with its shaders as text
    framecap.py pictures FILE FOLDER            the recorded picture of every frame, as PNG
    framecap.py textures FILE FOLDER [DRAW]     the textures (of one draw) as PNG
    framecap.py png IMAGE.fcimage OUT.png       one picture of the replayer as PNG
    framecap.py compare A B [--limit N]         how much two pictures differ; exit code 1 when more than N (default 0) steps
    framecap.py reproduced FILE FOLDER MEASURED [--frame N]
                                                which draws the replay in FOLDER does not show as the recording does
                                                (MEASURED: output of framecap_replay --measure); exit code 1 when any
    framecap.py at FOLDER X Y [--target T]      which draw shows at a pixel (FOLDER: output of framecap_replay --measure)

    --names FOLDER    the game's shader folder (Data/Shaders with .sdp packages), to print shader names
Filters for list: --target T, --vs TEXT, --ps TEXT (in the shader's name or hash), --blended, --texture ID, --frame N
"""
import argparse
import collections
import json
import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from shader_asm import Shader  # noqa: E402

UNREAD = 0xFEEDFACE
CALLS = {1: "DrawPrimitive", 2: "DrawIndexedPrimitive", 3: "DrawPrimitiveUP", 4: "DrawIndexedPrimitiveUP"}
PRIMS = {1: "points", 2: "lines", 3: "line strip", 4: "triangles", 5: "triangle strip", 6: "triangle fan"}
FORMATS = {20: "R8G8B8", 21: "A8R8G8B8", 22: "X8R8G8B8", 23: "R5G6B5", 24: "X1R5G5B5", 25: "A1R5G5B5", 26: "A4R4G4B4", 28: "A8", 32: "A8B8G8R8",
           34: "G16R16", 35: "A2R10G10B10", 36: "A16B16G16R16", 50: "L8", 51: "A8L8", 60: "V8U8", 63: "Q8W8V8U8", 75: "D24S8", 77: "D24X8", 80: "D16", 81: "L16",
           111: "R16F", 112: "G16R16F", 113: "A16B16G16R16F", 114: "R32F", 115: "G32R32F", 116: "A32B32G32R32F"}
STATUS = {0: "read", 1: "NOT READ: a default-pool texture the CPU cannot read", 2: "depth buffer, contents not recorded", 3: "NOT READ: unknown format",
          4: "NOT READ: the device refused"}
KINDS = {1: "texture", 2: "cube map", 3: "volume", 4: "surface"}
BLENDS = {1: "ZERO", 2: "ONE", 3: "SRCCOLOR", 4: "INVSRCCOLOR", 5: "SRCALPHA", 6: "INVSRCALPHA", 7: "DESTALPHA", 8: "INVDESTALPHA", 9: "DESTCOLOR", 10: "INVDESTCOLOR",
          11: "SRCALPHASAT", 14: "BLENDFACTOR", 15: "INVBLENDFACTOR"}
COMPARES = {1: "never", 2: "<", 3: "=", 4: "<=", 5: ">", 6: "!=", 7: ">=", 8: "always"}
DECL_TYPES = {0: ("FLOAT1", "<f4", 1), 1: ("FLOAT2", "<f4", 2), 2: ("FLOAT3", "<f4", 3), 3: ("FLOAT4", "<f4", 4), 4: ("D3DCOLOR", "u1", 4), 5: ("UBYTE4", "u1", 4),
              6: ("SHORT2", "<i2", 2), 7: ("SHORT4", "<i2", 4), 8: ("UBYTE4N", "u1", 4), 9: ("SHORT2N", "<i2", 2), 10: ("SHORT4N", "<i2", 4), 11: ("USHORT2N", "<u2", 2),
              12: ("USHORT4N", "<u2", 4), 15: ("FLOAT16_2", "<f2", 2), 16: ("FLOAT16_4", "<f2", 4)}
DECL_USAGES = ["POSITION", "BLENDWEIGHT", "BLENDINDICES", "NORMAL", "PSIZE", "TEXCOORD", "TANGENT", "BINORMAL", "TESSFACTOR", "POSITIONT", "COLOR", "FOG", "DEPTH", "SAMPLE"]
RS = {"ZENABLE": 7, "ZWRITE": 14, "ALPHATEST": 15, "SRCBLEND": 19, "DESTBLEND": 20, "CULL": 22, "ZFUNC": 23, "ALPHAREF": 24, "ALPHAFUNC": 25, "BLEND": 27, "FOG": 28,
      "STENCIL": 52, "TFACTOR": 60, "COLORWRITE": 168, "BLENDOP": 171, "SCISSOR": 174, "SRGBWRITE": 194}


class RecordingError(Exception):
    pass


def format_name(f):
    if f in FORMATS:
        return FORMATS[f]
    b = struct.pack("<I", f)
    return b.decode() if all(32 < c < 127 for c in b) else f"format {f}"


def surface_layout(fmt, w, h):
    """Bytes of a row of blocks and the number of rows, as framecap::surface_layout."""
    cc = struct.pack("<I", fmt)
    if cc in (b"DXT1", b"ATI1"):
        return (w + 3) // 4 * 8, (h + 3) // 4
    if cc in (b"DXT2", b"DXT3", b"DXT4", b"DXT5", b"ATI2"):
        return (w + 3) // 4 * 16, (h + 3) // 4
    size = {20: 3, 27: 1, 28: 1, 41: 1, 50: 1, 52: 1, 34: 4, 36: 8, 63: 4, 64: 4, 67: 4, 110: 8, 112: 4, 113: 8, 114: 4, 115: 8, 116: 16}.get(fmt)
    if size is None:
        size = 4 if fmt in (21, 22, 31, 32, 33, 35, 62) else 2
    return w * size, h


class Recording:
    """A recording: events in order, each (kind, record); blob(id) gives a blob's bytes."""

    def __init__(self, path):
        self.path = Path(path)
        self.f = open(path, "rb")
        head = self.f.read(16)
        if len(head) < 16 or head[:8] != b"FRAMECAP":
            raise RecordingError(f"{path} is not a frame recording")
        version, n = struct.unpack("<II", head[8:])
        if version != 1:
            raise RecordingError(f"{path} has version {version}; this reader knows 1")
        self.types = {}
        for line in self.f.read(n).decode().splitlines():
            tag, name, *fields = line.split()
            spec = [(p[0], {"u32": "<u4", "i32": "<i4", "f32": "<f4"}[p[1]], (int(p[2]),)) for p in (x.split(":") for x in fields)]
            self.types[int(tag)] = (name, np.dtype(spec))
        self.info, self.notes, self.events = {}, [], []
        self.blobs, self.kinds = [None], [0]
        self.draws, self.resources, self.contents, self.frames = [], {}, {}, []
        end = None
        size = self.path.stat().st_size
        chunks = 0
        while end is None:
            h = self.f.read(8)
            if len(h) < 8:
                raise RecordingError(f"{path} has no end: it was cut short")
            tag, n = struct.unpack("<II", h)
            at = self.f.tell()
            if at + n > size:
                raise RecordingError(f"{path} was cut short")
            if tag == 1:
                b, kind = struct.unpack("<II", self.f.read(8))
                if b != len(self.blobs):
                    raise RecordingError(f"{path}: blob {b} is out of order")
                self.blobs.append((at + 8, n - 8))
                self.kinds.append(kind)
            elif tag == 2:
                self.info = json.loads(self.f.read(n).decode("utf-8", "replace"))
            elif tag == 10:
                self.notes.append(self.f.read(n).decode("utf-8", "replace"))
            elif tag in self.types:
                name, dt = self.types[tag]
                if n != dt.itemsize:
                    raise RecordingError(f"{path}: a {name} record has {n} bytes, not {dt.itemsize}")
                r = np.frombuffer(self.f.read(n), dt)[0]
                if name == "End":
                    end = r
                    if int(r["blobs"][0]) != len(self.blobs) - 1 or int(r["draws"][0]) != len(self.draws) or int(r["chunks"][0]) != chunks:
                        raise RecordingError(f"{path}: its counts do not add up, the file is damaged")
                else:
                    self.events.append((name, r))
                    if name == "Draw":
                        self.draws.append(r)
                    elif name == "Resource":
                        self.resources[int(r["id"][0])] = r
                    elif name == "Content":
                        self.contents.setdefault(int(r["resource"][0]), []).append(r)
                    elif name == "Present":
                        self.frames.append(r)
            chunks += 1
            self.f.seek(at + n)
        self._small = {}

    def blob(self, i):
        i = int(i)
        if not 0 < i < len(self.blobs):
            raise RecordingError(f"there is no blob {i}")
        at, n = self.blobs[i]
        self.f.seek(at)
        return self.f.read(n)

    def _cached(self, i, make):
        i = int(i)
        if i not in self._small:
            self._small[i] = make(self.blob(i))
        return self._small[i]

    def shader(self, i):
        """The Shader of a blob id, or None for 0."""
        return self._cached(i, Shader) if int(i) else None

    def render_state(self, d, name):
        return int(self._cached(d["render_states"][0], lambda b: np.frombuffer(b, "<u4"))[RS[name]])

    def constants(self, d, field):
        i = int(d[field][0])
        return self._cached(i, lambda b: np.frombuffer(b, "<f4").reshape(-1, 4)) if i else np.zeros((0, 4), "<f4")

    def transforms(self, d):
        """view, projection, texture 0-7, world 0-3."""
        return self._cached(d["transforms"][0], lambda b: np.frombuffer(b, "<f4").reshape(-1, 4, 4))

    def elements(self, d):
        """The vertex declaration as (stream, offset, type, usage, index)."""
        i = int(d["decl"][0])
        if not i:
            return []
        out = []
        for stream, offset, kind, _, usage, index in struct.iter_unpack("<HHBBBB", self.blob(i)):
            if stream != 0xFF:
                out.append((stream, offset, kind, usage, index))
        return out

    def attribute(self, d, usage, index=0):
        """A vertex attribute as an array of the vertices the draw uses, or None. usage is a name such as "POSITION"."""
        for stream, offset, kind, u, i in self.elements(d):
            if DECL_USAGES[u] != usage or i != index or not int(d["stream_blob"][stream]):
                continue
            data, stride = self.blob(d["stream_blob"][stream]), int(d["stream_stride"][stream])
            _, dt, n = DECL_TYPES.get(kind, (None, None, 0))
            size = np.dtype(dt).itemsize * n if dt else 0
            if not size or not stride:
                return None
            count = (len(data) - offset - size) // stride + 1
            raw = np.frombuffer(data, "u1")
            a = np.stack([raw[offset + k:offset + k + count * stride:stride][:count] for k in range(size)], 1).tobytes()
            a = np.frombuffer(a, dt).reshape(count, n)
            if kind == 4:
                a = a[:, [2, 1, 0, 3]] / 255.0
            elif kind == 8:
                a = a / 255.0
            elif kind in (9, 10):
                a = a / 32767.0
            elif kind in (11, 12):
                a = a / 65535.0
            return a
        return None

    def content_at(self, resource, draw=None):
        """The Content record a draw saw for a resource (the last one before it), or the first one."""
        last = None
        for name, r in self.events:
            if name == "Content" and int(r["resource"][0]) == resource:
                last = r
                if draw is None:
                    return r
            if name == "Draw" and draw is not None and r is self.draws[draw]:
                return last
        return last

    def image(self, resource, draw=None):
        """Level 0 of a texture as an array of rgba bytes, or None when it has no readable picture."""
        r, c = self.resources[resource], self.content_at(resource, draw)
        if c is None or int(c["status"][0]) or int(r["kind"][0]) not in (1, 4):
            return None
        w, h, f = int(r["width"][0]), int(r["height"][0]), int(r["format"][0])
        row, rows = surface_layout(f, w, h)
        return decode(self.blob(c["blob"][0])[:row * rows], w, h, f)


SIGNED = (63,)       # Q8W8V8U8: the bytes of its pixels mean -1 to 1


def decode(data, w, h, f):
    """Pixels as rgba bytes. Float formats are clamped to 0..1."""
    cc = struct.pack("<I", f)
    if cc in (b"DXT1", b"DXT2", b"DXT3", b"DXT4", b"DXT5"):
        return _decode_dxt(data, w, h, cc)
    if cc == b"ATI2":
        a = _alpha_block(np.frombuffer(data, "u1").reshape(-1, 16)[:, :8]), _alpha_block(np.frombuffer(data, "u1").reshape(-1, 16)[:, 8:])
        px = np.full((len(a[0]), 16, 4), 255, "u1")
        px[..., 1], px[..., 0] = a[0], a[1]
        return _blocks(px, w, h)
    a = np.frombuffer(data, "u1")
    if f in (21, 22):
        a = a.reshape(h, w, 4)[..., [2, 1, 0, 3]].copy()
        if f == 22:
            a[..., 3] = 255
        return a
    if f in (32, 33, 63):
        return a.reshape(h, w, 4).copy()
    if f == 20:
        a = a.reshape(h, w, 3)[..., ::-1]
        return np.dstack([a, np.full((h, w), 255, "u1")])
    if f in (50, 28):
        v = a.reshape(h, w)
        return np.dstack([v, v, v, np.full((h, w), 255, "u1")])
    if f == 51:
        v = a.reshape(h, w, 2)
        return np.dstack([v[..., 0], v[..., 0], v[..., 0], v[..., 1]])
    if f in (23, 24, 25, 26):
        v = np.frombuffer(data, "<u2").reshape(h, w).astype("u4")
        s = {23: ((11, 31), (5, 63), (0, 31), None), 24: ((10, 31), (5, 31), (0, 31), None), 25: ((10, 31), (5, 31), (0, 31), (15, 1)), 26: ((8, 15), (4, 15), (0, 15), (12, 15))}[f]
        return np.dstack([((v >> q[0]) & q[1]) * 255 // q[1] if q else np.full((h, w), 255) for q in s]).astype("u1")
    if f == 35:
        v = np.frombuffer(data, "<u4").reshape(h, w)
        return np.dstack([(v >> 22) & 255, (v >> 12) & 255, (v >> 2) & 255, ((v >> 30) & 3) * 85]).astype("u1")
    floats = {111: ("<f2", 1), 112: ("<f2", 2), 113: ("<f2", 4), 114: ("<f4", 1), 115: ("<f4", 2), 116: ("<f4", 4)}
    if f in floats:
        dt, n = floats[f]
        v = np.nan_to_num(np.frombuffer(data, dt).reshape(h, w, n).astype("f4"))
        out = np.ones((h, w, 4), "f4")
        out[..., :n] = v
        if n == 1:
            out[..., :3] = v
        return (np.clip(out, 0, 1) * 255 + 0.5).astype("u1")
    if f in (34, 36):
        n = 2 if f == 34 else 4
        out = np.full((h, w, 4), 255, "u1")
        out[..., :n] = np.frombuffer(data, "<u2").reshape(h, w, n) >> 8
        return out
    return None


def _blocks(px, w, h):
    bw, bh = (w + 3) // 4, (h + 3) // 4
    return px.reshape(bh, bw, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)[:h, :w]


def _alpha_block(b):
    a0, a1 = b[:, 0].astype("i4"), b[:, 1].astype("i4")
    table = np.zeros((len(b), 8), "i4")
    table[:, 0], table[:, 1] = a0, a1
    eight = a0 > a1
    for i in range(1, 7):
        table[:, i + 1] = np.where(eight, ((7 - i) * a0 + i * a1) // 7, ((5 - i) * a0 + i * a1) // 5 if i < 5 else (0 if i == 5 else 255))
    bits = np.zeros(len(b), "u8")
    for i in range(6):
        bits |= b[:, 2 + i].astype("u8") << np.uint64(8 * i)
    index = np.stack([(bits >> np.uint64(3 * i)) & np.uint64(7) for i in range(16)], 1).astype("i4")
    return np.take_along_axis(table, index, 1).astype("u1")


def _decode_dxt(data, w, h, cc):
    size = 8 if cc == b"DXT1" else 16
    b = np.frombuffer(data, "u1").reshape(-1, size)
    c = b[:, -8:]
    c0, c1 = c[:, 0].astype("i4") | (c[:, 1].astype("i4") << 8), c[:, 2].astype("i4") | (c[:, 3].astype("i4") << 8)

    def rgb(v):
        return np.stack([(v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31], 1)
    p0, p1 = rgb(c0), rgb(c1)
    four = (c0 > c1)[:, None] | (cc != b"DXT1")
    table = np.zeros((len(b), 4, 4), "i4")
    table[..., 3] = 255
    table[:, 0, :3], table[:, 1, :3] = p0, p1
    table[:, 2, :3] = np.where(four, (2 * p0 + p1) // 3, (p0 + p1) // 2)
    table[:, 3, :3] = np.where(four, (p0 + 2 * p1) // 3, 0)
    table[:, 3, 3] = np.where(four[:, 0], 255, 0)
    bits = c[:, 4].astype("u4") | (c[:, 5].astype("u4") << 8) | (c[:, 6].astype("u4") << 16) | (c[:, 7].astype("u4") << 24)
    index = np.stack([(bits >> (2 * i)) & 3 for i in range(16)], 1).astype("i4")
    px = np.take_along_axis(table, index[..., None].repeat(4, 2), 1).astype("u1")
    if cc in (b"DXT4", b"DXT5"):
        px[..., 3] = _alpha_block(b[:, :8])
    elif cc != b"DXT1":
        px[..., 3] = np.stack([(b[:, i // 2] >> (4 * (i & 1)) & 15) * 17 for i in range(16)], 1)
    return _blocks(px, w, h)


# ---------------------------------------------------------------- pictures
def load_picture(path):
    """A picture as rgba bytes: an .fcimage of the replayer, or any image file."""
    data = Path(path).read_bytes()
    if data[:8] == b"FCIMAGE1":
        w, h, f = struct.unpack_from("<III", data, 8)
        px = decode(data[20:], w, h, f)
        if px is None:
            raise RecordingError(f"{path}: {format_name(f)} pictures cannot be shown")
        return px
    from PIL import Image
    return np.asarray(Image.open(path).convert("RGBA"))


def save_png(px, path):
    from PIL import Image
    Image.fromarray(px).save(path)


def difference(a, b):
    """(greatest difference of any channel, share of pixels that differ, their bounding box), colour only."""
    if a.shape != b.shape:
        raise RecordingError(f"the pictures have different sizes: {a.shape[1]}x{a.shape[0]} and {b.shape[1]}x{b.shape[0]}")
    d = np.abs(a[..., :3].astype("i4") - b[..., :3].astype("i4")).max(2)
    ys, xs = np.nonzero(d)
    return int(d.max()), float((d > 0).mean()), (int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1) if len(xs) else None


# ---------------------------------------------------------------- names
class Names:
    """Shader names by hash: from .sdp packages (Gamebryo games), or a text file of "hash name" lines."""

    def __init__(self, folder=None):
        self.table = {}
        if not folder:
            return
        import xxhash
        folder = Path(folder)
        if folder.is_file():
            for line in folder.read_text().splitlines():
                h, _, name = line.strip().partition(" ")
                self.table[h.lower()] = name
            return
        sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "fnv"))
        from shader_census import read_package
        packages = sorted(folder.glob("*.sdp"))
        if not packages:
            raise RecordingError(f"no .sdp shader packages in {folder}")
        for p in packages:
            for name, code in read_package(p):
                try:
                    n = Shader(code).length
                except ValueError:
                    n = len(code)
                self.table.setdefault(f"{xxhash.xxh3_64_intdigest(code[:n]):016x}", name)

    def of(self, rec, blob):
        """(hash as Remix's logs print it, name or "")."""
        if not int(blob):
            return "", "fixed function"
        import xxhash
        s = rec.shader(blob)
        h = f"{xxhash.xxh3_64_intdigest(s.code[:s.length]):016x}"
        return h, self.table.get(h, "")


# ---------------------------------------------------------------- text
def blend_text(rec, d):
    s = []
    if rec.render_state(d, "BLEND"):
        s.append(f"blend {BLENDS.get(rec.render_state(d, 'SRCBLEND'), '?')},{BLENDS.get(rec.render_state(d, 'DESTBLEND'), '?')}")
    if rec.render_state(d, "ALPHATEST"):
        s.append(f"alpha {COMPARES.get(rec.render_state(d, 'ALPHAFUNC'), '?')} {rec.render_state(d, 'ALPHAREF') & 255}")
    if not rec.render_state(d, "ZENABLE"):
        s.append("no depth test")
    elif not rec.render_state(d, "ZWRITE"):
        s.append("no depth write")
    if rec.render_state(d, "COLORWRITE") & 15 != 15:
        s.append(f"writes {''.join(c for i, c in enumerate('rgba') if rec.render_state(d, 'COLORWRITE') >> i & 1) or 'no colour'}")
    return ", ".join(s)


def resource_text(rec, i):
    r = rec.resources[i]
    bad = [STATUS[int(c["status"][0])] for c in rec.contents.get(i, []) if int(c["status"][0]) not in (0, 2)]
    use = int(r["usage"][0])
    extra = (" render target" if use & 1 else "") + (" depth buffer" if use & 2 else "") + (" back buffer" if int(r["flags"][0]) & 1 else "")
    return f"#{i} {int(r['width'][0])}x{int(r['height'][0])} {format_name(int(r['format'][0]))}{extra}" + \
        ("" if int(r["kind"][0]) in (1, 4) else " " + KINDS[int(r["kind"][0])]) + (f" [{bad[0]}]" if bad else "")


def draw_line(rec, names, n):
    d = rec.draws[n]
    label = []
    for k in ("vs", "ps"):
        h, name = names.of(rec, d[k][0])
        label.append(name or h[:8])
    tex = [f"s{s if s < 16 else 'v' + str(s - 17)}=#{int(t)}" for s, t in enumerate(d["texture"]) if t]
    return f"{n:5} f{int(d['frame'][0])} to #{int(d['rt'][0]):<3} {label[0]:<16} {label[1]:<16} {int(d['prim_count'][0]):7} {PRIMS[int(d['prim_type'][0])]:<14} {blend_text(rec, d):<34} {' '.join(tex)}"


def show(rec, names, n, out=print):
    d = rec.draws[n]
    out(f"draw {n}: frame {int(d['frame'][0])}, event {int(d['number'][0])} of the frame, {CALLS[int(d['call'][0])]}, {int(d['prim_count'][0])} {PRIMS[int(d['prim_type'][0])]}")
    out("targets: " + ", ".join(resource_text(rec, int(t)) for t in d["rt"] if t) + (f"; depth {resource_text(rec, int(d['ds'][0]))}" if d["ds"][0] else "; no depth buffer"))
    out(f"viewport {d['viewport'].tolist()} depth {d['depth_range'].tolist()}, scissor {d['scissor'].tolist() if rec.render_state(d, 'SCISSOR') else 'off'}")
    out("state: " + (blend_text(rec, d) or "opaque") + f", cull {rec.render_state(d, 'CULL')}, depth {COMPARES.get(rec.render_state(d, 'ZFUNC'), '?')}, fog {'on' if rec.render_state(d, 'FOG') else 'off'}")
    if int(d["call"][0]) in (2, 4):
        out(f"indices: base vertex {int(d['base_vertex'][0])}, the game says vertices {int(d['min_index'][0])}..{int(d['min_index'][0]) + int(d['num_vertices'][0]) - 1}, "
            f"the indices use {int(d['index_min'][0])}..{int(d['index_max'][0])}")
    out("vertices:")
    for stream, offset, kind, usage, index in rec.elements(d):
        a = rec.attribute(d, DECL_USAGES[usage], index)
        rng = "" if a is None or not len(a) else "  from " + np.array2string(np.nanmin(a, 0), precision=3) + " to " + np.array2string(np.nanmax(a, 0), precision=3)
        out(f"  stream {stream} +{offset:<3} {DECL_TYPES.get(kind, ('type ' + str(kind),))[0]:<9} {DECL_USAGES[usage]}{index}{rng}")
    out("textures:")
    ps = rec.shader(d["ps"][0])
    used = ps.samplers() if ps else {}
    for s, t in enumerate(d["texture"]):
        if t:
            note = f" {used[s]}" if s in used else ("" if not ps or s >= 16 else " (the pixel shader does not read it)")
            out(f"  s{s}: {resource_text(rec, int(t))}{note}")
    for s in used:
        if not d["texture"][s]:
            out(f"  s{s}: nothing bound, but the pixel shader reads it {used[s]}")
    names3 = ["view", "projection"]
    for i, label in enumerate(names3):
        out(f"{label}: " + " | ".join(" ".join(f"{v:.4g}" for v in row) for row in rec.transforms(d)[i]))
    for k, consts in (("vs", "vs_f"), ("ps", "ps_f")):
        s = rec.shader(d[k][0])
        h, name = names.of(rec, d[k][0])
        out(f"\n{'vertex' if k == 'vs' else 'pixel'} shader: {name} {h} (blob {int(d[k][0])})")
        if not s:
            continue
        values = rec.constants(d, consts)
        for rset, reg, num, label in sorted(s.constants):
            if rset == 2:
                for r in range(reg, min(reg + num, reg + 4)):
                    out(f"  c{r:<3} {label}{'[' + str(r - reg) + ']' if num > 1 else ''} = " + " ".join(f"{v:.5g}" for v in values[r]))
                if num > 4:
                    out(f"       ... {label} has {num} registers")
        out("\n".join("  " + line for line in s.text().splitlines()))


def info(rec, out=print):
    out(json.dumps(rec.info))
    size = rec.path.stat().st_size
    out(f"{len(rec.frames)} frames, {len(rec.draws)} draws, {len(rec.resources)} textures and targets, {len(rec.blobs) - 1} blobs, {size / 1048576:.1f} MB")
    kinds = {1: "vertices", 2: "indices", 3: "textures", 4: "vertex shaders", 5: "pixel shaders"}
    for k, label in kinds.items():
        sizes = [b[1] for b, q in zip(rec.blobs[1:], rec.kinds[1:]) if q == k]
        out(f"  {label}: {len(sizes)}, {sum(sizes) / 1048576:.1f} MB")
    for f in range(len(rec.frames)):
        targets = {}
        for d in rec.draws:
            if int(d["frame"][0]) == f:
                t = targets.setdefault(int(d["rt"][0]), [0, 0])
                t[0] += 1
                t[1] += int(d["prim_count"][0])
        out(f"frame {f}: " + "; ".join(f"{resource_text(rec, t)}: {n} draws, {p} primitives" for t, (n, p) in targets.items() if t))
    gaps = [f"{resource_text(rec, i)}, used by {sum(1 for d in rec.draws if i in d['texture'])} draws" for i, cs in rec.contents.items() if any(int(c["status"][0]) not in (0, 2) for c in cs)]
    out(f"could not be read: {len(gaps)}" + "".join("\n  " + g for g in gaps))
    for n in rec.notes:
        out(f"recorder's note: {n}")


def load_owners(folder, target):
    """The draw that shows at every pixel of a target, 0xffffffff for none (blended draws are not counted)."""
    data = (Path(folder) / f"owners_target{target}.fcowner").read_bytes()
    w, h = struct.unpack_from("<II", data, 8)
    if data[:8] != b"FCOWNER1" or len(data) != 16 + 4 * w * h:
        raise RecordingError(f"{folder}: the map of draws for target {target} is not whole")
    return np.frombuffer(data, "<u4", offset=16).reshape(h, w)


def scene_owners(rec, folder, target):
    """The map of draws of the target the scene was drawn into: games draw into one and copy it to the screen at the end.
    Returns the map, its target, and the draws that copy."""
    copies = []
    while True:
        owner = load_owners(folder, target)
        ids, count = np.unique(owner, return_counts=True)
        top = int(ids[count.argmax()])
        if top == 0xFFFFFFFF or count.max() < 0.9 * owner.size or len(copies) == 4:
            return owner, target, copies
        size = (int(rec.resources[target]["width"][0]), int(rec.resources[target]["height"][0]))
        used = rec.shader(rec.draws[top]["ps"][0]).samplers() if int(rec.draws[top]["ps"][0]) else range(8)
        from_ = [int(t) for i, t in enumerate(rec.draws[top]["texture"]) if int(t) and int(t) != target and i in used and int(rec.resources[int(t)]["usage"][0]) & 1
                 and (int(rec.resources[int(t)]["width"][0]), int(rec.resources[int(t)]["height"][0])) == size and (Path(folder) / f"owners_target{int(t)}.fcowner").exists()]
        if len(from_) != 1:
            return owner, target, copies
        copies.append(top)
        target = from_[0]


def regions(mask):
    """The connected groups of set cells, largest first."""
    left, out = {(int(y), int(x)) for y, x in zip(*np.nonzero(mask))}, []
    while left:
        todo = [left.pop()]
        group = []
        while todo:
            y, x = todo.pop()
            group.append((y, x))
            for q in [(y + i, x + k) for i in (-1, 0, 1) for k in (-1, 0, 1)]:
                if q in left:
                    left.remove(q)
                    todo.append(q)
        out.append(group)
    return sorted(out, key=len, reverse=True)


BLOCK, OFF, FEW = 8, 8, 64    # pixels, steps of 255, pixels


def reproduced(rec, names, replayed, measured, frame=None, out=print):
    """Compares the recorded picture with the replayed one, draw by draw. Returns the draws that differ.

    Averages of 8 x 8 pixels are compared: two drivers never agree on single pixels of a fine texture, but a surface that is
    missing, moved or has another texture changes the average."""
    shots = [r for r in rec.frames if frame is None or int(r["frame"][0]) == frame]
    if not shots:
        raise RecordingError(f"no frame {frame} in the recording")
    r = shots[-1]
    n, last = int(r["frame"][0]), int(rec.frames[-1]["frame"][0])
    if n != last:
        raise RecordingError(f"the map of draws ends with frame {last}, so only that frame can be judged draw by draw")
    if int(r["status"][0]):
        raise RecordingError(f"frame {n} has no recorded picture: {STATUS[int(r['status'][0])]}")
    target = int(r["resource"][0])
    s = rec.resources[target]
    a = decode(rec.blob(r["blob"][0]), int(s["width"][0]), int(s["height"][0]), int(s["format"][0]))[..., :3].astype(float)
    b = load_picture(Path(replayed) / f"frame{n}.fcimage")[..., :3].astype(float)
    owner, target, copies = scene_owners(rec, measured, target)
    if copies:
        out(f"draw {', '.join(map(str, copies))} copies the picture from target {target}, so the draws into that one are judged")
    if a.shape != b.shape or owner.shape != a.shape[:2]:
        raise RecordingError(f"sizes differ: recorded {a.shape[1]} x {a.shape[0]}, replayed {b.shape[1]} x {b.shape[0]}, map {owner.shape[1]} x {owner.shape[0]}")
    lines = [json.loads(x) for x in open(Path(measured) / "measure.jsonl")]
    boxes = {m["draw"]: m for m in lines}
    mine = [i for i, d in enumerate(rec.draws) if int(d["frame"][0]) == n and int(d["rt"][0]) == target]
    missing = [i for i in mine if i not in boxes]
    if missing and max(missing) > max(boxes, default=-1):
        raise RecordingError(f"{measured}: the measurement stops at draw {max(boxes, default=-1)}, the frame goes on to {max(mine)}")

    h, w = a.shape[0] // BLOCK * BLOCK, a.shape[1] // BLOCK * BLOCK
    diff = b - a
    blocks = np.abs(diff[:h, :w].reshape(h // BLOCK, BLOCK, w // BLOCK, BLOCK, 3).mean((1, 3))).max(-1)
    off = blocks > OFF
    out(f"frame {n}: {off.mean() * 100:.2f} % of the picture is off by more than {OFF} steps of 255 (averages of {BLOCK} x {BLOCK} pixels), greatest {blocks.max():.1f}")

    flat = owner.ravel()
    ids, where, count = np.unique(flat, return_inverse=True, return_counts=True)
    mean = np.stack([np.bincount(where, diff[..., k].ravel()) / count for k in range(3)], 1)
    wrong = np.zeros(owner.shape, bool)
    wrong[:h, :w] = np.repeat(np.repeat(off, BLOCK, 0), BLOCK, 1)
    share = np.bincount(where, wrong.ravel()) / count
    bad, good, few = [], 0, []
    for i, c, m, sh in zip(ids.tolist(), count.tolist(), mean, share):
        if i == 0xFFFFFFFF:
            if c >= FEW and (np.abs(m).max() > OFF or sh > 0.5):
                out(f"  where no opaque draw shows ({c} pixels): {', '.join(f'{x:+.1f}' for x in m)} on average, {sh * 100:.0f} % of it off")
                bad.append(i)
        elif np.abs(m).max() > OFF or sh > 0.5 and c >= FEW:
            (bad.append((i, c, m, sh)) if c >= FEW else None)
            few += [i] * (c < FEW)
        else:
            good += 1
    named = [x for x in bad if isinstance(x, tuple)]
    seen = sum(1 for i in mine if boxes.get(i, {}).get("blended") and boxes[i].get("covered"))
    out(f"  {good} opaque draws that show are as recorded, {len(named)} are not, {len(few)} differ but show on fewer than {FEW} pixels" + (f": {few}" if few else ""))
    for i, c, m, sh in sorted(named, key=lambda x: -x[1]):
        cut = ", cut out by its alpha" if rec.render_state(rec.draws[i], "ALPHATEST") else ""
        out(f"    draw {i}: {c} pixels, {', '.join(f'{x:+.1f}' for x in m)} on average, {sh * 100:.0f} % of it off{cut}   {' / '.join(name or hash or 'fixed function' for hash, name in (names.of(rec, rec.draws[i][k][0]) for k in ('vs', 'ps')))}")
    suspects = set()
    groups = regions(off)
    for g in groups:
        y0, x0, y1, x1 = min(p[0] for p in g) * BLOCK, min(p[1] for p in g) * BLOCK, (max(p[0] for p in g) + 1) * BLOCK, (max(p[1] for p in g) + 1) * BLOCK
        here = collections.Counter()
        for y, x in g:
            here.update(owner[y * BLOCK:(y + 1) * BLOCK, x * BLOCK:(x + 1) * BLOCK].ravel().tolist())
        over = [i for i in mine if boxes.get(i, {}).get("blended") and boxes[i].get("covered") and boxes[i]["box"][0] < x1 and boxes[i]["box"][2] > x0 and boxes[i]["box"][1] < y1 and boxes[i]["box"][3] > y0]
        suspects.update(over)
        if len(g) >= 4:
            signed = np.mean([diff[y * BLOCK:(y + 1) * BLOCK, x * BLOCK:(x + 1) * BLOCK].mean((0, 1)) for y, x in g], 0)
            top = ", ".join(("none" if i == 0xFFFFFFFF else str(i)) + f" {c * 100 // (len(g) * BLOCK * BLOCK)} %" for i, c in here.most_common(3))
            out(f"  patch of {len(g)} blocks at {x0},{y0} to {x1},{y1}: {', '.join(f'{x:+.1f}' for x in signed)}; opaque draws there: {top}; {len(over)} blended draws over it")
    out(f"  {len(groups)} patches differ; {seen} blended draws show, {seen - len(suspects)} of them nowhere near one")
    hidden = [i for i in mine if i in boxes and not boxes[i].get("covered")]
    out(f"  {len(hidden)} draws put nothing on the picture in the replay (hidden, off the screen, or not reproduced; the last would leave a patch)")
    return bad


# What follows each command: what it needs, then what it may have. Capital N, X and Y are whole numbers.
ARGUMENTS = {"info": ("FILE", ""), "list": ("FILE", ""), "show": ("FILE N", ""), "pictures": ("FILE FOLDER", ""), "textures": ("FILE FOLDER", "N"),
             "png": ("IMAGE OUT", ""), "compare": ("A B", ""), "reproduced": ("FILE FOLDER MEASURED", ""), "at": ("FOLDER X Y", "")}


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("command", choices=["info", "list", "show", "pictures", "textures", "png", "compare", "reproduced", "at"])
    p.add_argument("args", nargs="+")
    p.add_argument("--names")
    p.add_argument("--target", type=int)
    p.add_argument("--texture", type=int)
    p.add_argument("--frame", type=int)
    p.add_argument("--vs")
    p.add_argument("--ps")
    p.add_argument("--blended", action="store_true")
    p.add_argument("--limit", type=int, default=0)
    a = p.parse_args(argv)
    need, may = (x.split() for x in ARGUMENTS[a.command])
    if not len(need) <= len(a.args) <= len(need) + len(may):
        p.error(f"{a.command} takes {' '.join(need + ['[' + x + ']' for x in may])}, each as an argument of its own; got {len(a.args)}: {a.args}")
    for name, value in zip(need + may, a.args):
        if name in ("N", "X", "Y") and not value.isdecimal():
            p.error(f"{a.command}: {name} is a whole number, not {value!r}")
    if a.command == "png":
        save_png(load_picture(a.args[0]), a.args[1])
        return 0
    if a.command == "compare":
        most, share, box = difference(load_picture(a.args[0]), load_picture(a.args[1]))
        print("identical" if most == 0 else f"greatest difference {most} of 255, {share * 100:.3f} % of the pixels differ, within {box}")
        return 1 if most > a.limit else 0
    if a.command == "at":
        found = False
        for path in sorted(Path(a.args[0]).glob("owners_target*.fcowner")):
            target = path.stem.replace("owners_target", "")
            if a.target is not None and target.split("_")[0] != str(a.target):
                continue
            data = path.read_bytes()
            w, h = struct.unpack_from("<II", data, 8)
            x, y = int(a.args[1]), int(a.args[2])
            if x < w and y < h:
                v = struct.unpack_from("<I", data, 16 + 4 * (y * w + x))[0]
                print(f"target #{target}: " + ("no draw" if v == 0xFFFFFFFF else f"draw {v}") + " (blended draws on top of it are not counted; framecap_replay --pixel lists all)")
                found = True
        if not found:
            print(f"framecap: {a.args[0]} has no map of draws with a pixel {a.args[1]} {a.args[2]} (framecap_replay --measure writes them)", file=sys.stderr)
        return 0 if found else 1
    rec = Recording(a.args[0])
    names = Names(a.names)
    if a.command == "reproduced":
        return 1 if reproduced(rec, names, a.args[1], a.args[2], a.frame) else 0
    if a.command == "info":
        info(rec)
    elif a.command == "list":
        for n, d in enumerate(rec.draws):
            if a.target is not None and int(d["rt"][0]) != a.target or a.frame is not None and int(d["frame"][0]) != a.frame:
                continue
            if a.texture is not None and a.texture not in d["texture"] or a.blended and not rec.render_state(d, "BLEND"):
                continue
            if any(t and t.lower() not in " ".join(names.of(rec, d[k][0])).lower() for k, t in (("vs", a.vs), ("ps", a.ps))):
                continue
            print(draw_line(rec, names, n))
    elif a.command == "show":
        if int(a.args[1]) >= len(rec.draws):
            raise RecordingError(f"the file has draws 0 to {len(rec.draws) - 1}")
        show(rec, names, int(a.args[1]))
    elif a.command == "pictures":
        out = Path(a.args[1])
        out.mkdir(parents=True, exist_ok=True)
        for r in rec.frames:
            if int(r["status"][0]):
                print(f"frame {int(r['frame'][0])}: {STATUS[int(r['status'][0])]}")
                continue
            s = rec.resources[int(r["resource"][0])]
            save_png(decode(rec.blob(r["blob"][0]), int(s["width"][0]), int(s["height"][0]), int(s["format"][0])), out / f"frame{int(r['frame'][0])}.png")
            print(out / f"frame{int(r['frame'][0])}.png")
    elif a.command == "textures":
        out = Path(a.args[1])
        out.mkdir(parents=True, exist_ok=True)
        draw = int(a.args[2]) if len(a.args) > 2 else None
        for i in sorted(rec.resources) if draw is None else sorted({int(t) for t in rec.draws[draw]["texture"] if t}):
            px = rec.image(i, draw)
            if px is None:
                print(f"{resource_text(rec, i)}: no picture")
            else:
                save_png(px, out / f"texture{i}.png")
                print(f"{out / f'texture{i}.png'}  {resource_text(rec, i)}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RecordingError, OSError) as e:
        sys.exit(f"framecap: {e}")
    except BrokenPipeError:
        sys.exit(0)
