"""Self test of the test cell generator (unittest). Reads the generator's own output back; with the game folder given
(--game, or the NVRTX_GAME environment variable) it also builds the whole mod twice and compares against
FalloutNV.esm.

    python tools/test_cell/selftest.py --game "<Fallout New Vegas folder>"

Checks: generated fixed-size subrecords have the vanilla size for their record type; every NIF reads back with the
block, vertex and triangle counts written and the vanilla sizes of its fixed blocks; every NIF link points to a block
of the right type, in the game's block order; the Havok chain matches the game's fixed box chains field by field; DDS headers parse; the chart
conversion reproduces gray for neutral input; two builds are byte-identical; the script's blocks balance; the Remix
mod has one material and one ownership file per material.
"""

import collections
import json
import math
import os
import re
import shutil
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import colors  # noqa: E402
import dds_write  # noqa: E402
import nif_write  # noqa: E402
import tes4  # noqa: E402

REPO = os.path.dirname(os.path.dirname(HERE))
TMP = os.path.join(REPO, "build", "test_cell_selftest")
GAME = os.environ.get("NVRTX_GAME", "")
if __name__ == "__main__" and "--game" in sys.argv:
    _i = sys.argv.index("--game")
    GAME = sys.argv[_i + 1]
    del sys.argv[_i:_i + 2]

# Subrecords whose size is fixed for a record type (strings and lists are left out).
FIXED = {
    b"STAT": {b"OBND"}, b"CONT": {b"OBND", b"DATA"}, b"ACTI": {b"OBND"}, b"LIGH": {b"OBND", b"DATA", b"FNAM"},
    b"CELL": {b"DATA", b"XCLL", b"XCLC", b"LTMP", b"LNAM", b"XCLW"},
    b"WRLD": {b"CNAM", b"NAM2", b"NAM3", b"NAM4", b"DNAM", b"MNAM", b"ONAM", b"INAM", b"DATA", b"NAM0", b"NAM9",
              b"NNAM"},
    b"REFR": {b"NAME", b"DATA", b"XSCL"},
}
# Block sizes vanilla statics carry (NiTriShape with two properties, as ours).
VANILLA_BLOCK_SIZES = {"bhkRigidBody": 236, "bhkBoxShape": 32, "bhkCollisionObject": 10,
                       "BSShaderPPLightingProperty": 54, "NiMaterialProperty": 48, "BSXFlags": 8, "NiTriShape": 101}


# ---- A minimal NIF reader, independent of the writer ------------------------------------------------------------


def read_nif(data: bytes):
    """(kinds, block bytes, strings, roots) of a 20.2.0.7 / BS 34 file."""
    p = data.index(b"\n") + 1
    ver, endian, user, nblocks, bs = struct.unpack_from("<IBIII", data, p)
    assert (ver, endian, user, bs) == (0x14020007, 1, 11, 34), (hex(ver), endian, user, bs)
    p += 17
    for _ in range(3):
        p += 1 + data[p]
    ntypes = struct.unpack_from("<H", data, p)[0]
    p += 2
    types = []
    for _ in range(ntypes):
        n = struct.unpack_from("<I", data, p)[0]
        types.append(data[p + 4:p + 4 + n].decode())
        p += 4 + n
    idx = struct.unpack_from(f"<{nblocks}H", data, p)
    p += 2 * nblocks
    sizes = struct.unpack_from(f"<{nblocks}I", data, p)
    p += 4 * nblocks
    nstr, _ = struct.unpack_from("<II", data, p)
    p += 8
    strings = []
    for _ in range(nstr):
        n = struct.unpack_from("<I", data, p)[0]
        strings.append(data[p + 4:p + 4 + n].decode("cp1252"))
        p += 4 + n
    ngroups = struct.unpack_from("<I", data, p)[0]
    p += 4 + 4 * ngroups
    blocks = []
    for s in sizes:
        blocks.append(data[p:p + s])
        p += s
    nroots = struct.unpack_from("<I", data, p)[0]
    roots = struct.unpack_from(f"<{nroots}i", data, p + 4)
    assert p + 4 + 4 * nroots == len(data), "trailing bytes after the footer"
    return [types[i] for i in idx], blocks, strings, roots


def tri_shape_counts(block: bytes):
    """(vertices, triangles) of a NiTriShapeData block, walking every field."""
    nv = struct.unpack_from("<H", block, 4)[0]
    p = 8
    assert block[p] == 1
    p += 1 + 12 * nv
    bsf = struct.unpack_from("<H", block, p)[0]
    p += 2
    if block[p]:
        p += 1 + 12 * nv + (24 * nv if bsf & 0xF000 else 0)
    else:
        p += 1
    p += 16
    p += 1 + (16 * nv if block[p] else 0)
    p += 8 * nv * (bsf & 0x3F)
    p += 2 + 4
    nt, npts, has = struct.unpack_from("<HIB", block, p)
    p += 7
    assert has == 1 and npts == 3 * nt
    tris = struct.unpack_from(f"<{3 * nt}H", block, p)
    assert max(tris) < nv
    p += 6 * nt
    nmatch = struct.unpack_from("<H", block, p)[0]
    p += 2
    assert nmatch == 0 and p == len(block), "NiTriShapeData size does not match its fields"
    return nv, nt


class Writers(unittest.TestCase):
    def test_nif_round_trip(self):
        parts = [nif_write.Part("a", nif_write.box(10, 20, 30), "t.dds", "n.dds"),
                 nif_write.Part("b", nif_write.sphere(5, 6, 8), "t.dds", "n.dds", glow="g.dds"),
                 nif_write.Part("c", nif_write.panel(4, 4), "t.dds", "n.dds")]
        data = nif_write.write_nif(parts, (5, 10, 15))
        kinds, blocks, strings, roots = read_nif(data)
        self.assertEqual(roots, (0,))
        self.assertEqual(kinds[0], "BSFadeNode")
        shapes = [b for k, b in zip(kinds, blocks) if k == "NiTriShapeData"]
        self.assertEqual([tri_shape_counts(b) for b in shapes],
                         [(len(p.mesh.positions), len(p.mesh.triangles)) for p in parts])
        for k, b in zip(kinds, blocks):
            if k in VANILLA_BLOCK_SIZES:
                self.assertEqual(len(b), VANILLA_BLOCK_SIZES[k], k)
        self.assertEqual(kinds.count("bhkCollisionObject"), 1)
        self.assertIn("BSX", strings)
        self.assertEqual(len(blocks), 2 + 5 * len(parts) + 3)

    def test_nif_without_collision(self):
        kinds, _, strings, _ = read_nif(nif_write.write_nif([nif_write.Part("a", nif_write.panel(1, 1), "t", "n")]))
        self.assertNotIn("bhkCollisionObject", kinds)
        self.assertNotIn("BSXFlags", kinds)

    def test_dds_header_and_mips(self):
        img = dds_write.solid(64, 32, (10, 20, 30))
        data = dds_write.dds_bytes(img)
        h = dds_write.parse_header(data)
        self.assertEqual((h["magic"], h["size"], h["width"], h["height"], h["pitch"]), (b"DDS ", 124, 64, 32, 256))
        self.assertEqual((h["pf_size"], h["bits"], h["fourcc"]), (32, 32, 0))
        self.assertEqual(h["masks"], (0xFF0000, 0xFF00, 0xFF, 0xFF000000))
        self.assertEqual(h["mips"], 7)
        self.assertEqual(len(data), 128 + 4 * sum((64 >> i or 1) * (32 >> i or 1) for i in range(7)))
        # B, G, R, A order in the file.
        self.assertEqual(data[128:132], bytes([30, 20, 10, 255]))

    def test_tags_make_hashes_unique(self):
        img = dds_write.solid(16, 16, (100, 100, 100))
        hashes = {dds_write.remix_hash(dds_write.tag(img, i)) for i in range(300)}
        self.assertEqual(len(hashes), 300)

    def test_neutral_conversion_is_gray(self):
        # White and the six neutral lightness values of the chart, with a* = b* = 0, come out gray within one
        # 8-bit code (this checks the D50 -> D65 adaptation).
        for L in [100.0] + [lab[0] for name, lab in colors.CHART_24_LAB_D50[18:]]:
            c = colors.codes(colors.lab_d50_to_linear_srgb((L, 0.0, 0.0)))
            self.assertLessEqual(max(c) - min(c), 1, (L, c))
        self.assertEqual(colors.codes(colors.lab_d50_to_linear_srgb((100.0, 0.0, 0.0))), (255, 255, 255))

    def test_chart_neutrals(self):
        # The chart's own neutrals carry small a* / b* tints: within 7 codes of gray, darkening in order.
        chart = colors.chart_24()
        neutrals = [colors.codes(rgb) for _, rgb, _ in chart[18:]]
        for c in neutrals:
            self.assertLessEqual(max(c) - min(c), 7, c)
        lum = [colors.luminance(rgb) for _, rgb, _ in chart[18:]]
        self.assertEqual(lum, sorted(lum, reverse=True))
        self.assertEqual(len(chart), 24)

    def test_srgb_round_trip(self):
        for code in range(256):
            self.assertEqual(colors.linear_to_code(colors.code_to_linear(code)), code)

    def test_plugin_groups(self):
        w = tes4.PluginWriter(["FalloutNV.esm"], "a", "b")
        cform = w.ids.new("cell")
        cell = tes4.Cell(tes4.interior_cell(cform, "C", "C", (1, 1, 1), (2, 2, 2)))
        cell.persistent.append(tes4.refr(w.ids.new("r1"), 0x32, (0, 0, 0), persistent=True))
        cell.temporary.append(tes4.refr(w.ids.new("r2"), 0x32, (1, 2, 3)))
        w.interiors.append(cell)
        path = os.path.join(TMP, "groups.esp")
        os.makedirs(TMP, exist_ok=True)
        with open(path, "wb") as f:
            f.write(w.build())
        p = tes4.Plugin(path)
        self.assertEqual(struct.unpack("<fII", p.header.get(b"HEDR").data)[1:], (w.count(), w.ids.next))
        refs = [(r.form_id, path_) for r, path_ in p.records if r.type == b"REFR"]
        self.assertEqual([g[0] for g in refs[0][1]], [0, 2, 3, 6, 8])
        self.assertEqual([g[0] for g in refs[1][1]], [0, 2, 3, 6, 9])
        block, sub_block = tes4.interior_block(cform)
        self.assertEqual(refs[0][1][1][1], struct.pack("<i", block))
        self.assertEqual(refs[0][1][2][1], struct.pack("<i", sub_block))


def block_offsets(data: bytes):
    """(kinds, block bytes) of a NIF, as read_nif, for link checks."""
    kinds, blocks, _, _ = read_nif(data)
    return kinds, blocks


def av_links(block: bytes):
    """(extras, controller, properties, collision, end offset) of a NiAVObject (20.2.0.7, BS 34)."""
    p = 4
    n = struct.unpack_from("<I", block, p)[0]
    extras = list(struct.unpack_from(f"<{n}i", block, p + 4))
    p += 4 + 4 * n
    controller = struct.unpack_from("<i", block, p)[0]
    p += 4 + 4 + 12 + 36 + 4   # controller, flags, translation, rotation, scale
    n = struct.unpack_from("<I", block, p)[0]
    props = list(struct.unpack_from(f"<{n}i", block, p + 4))
    p += 4 + 4 * n
    collision = struct.unpack_from("<i", block, p)[0]
    return extras, controller, props, collision, p + 4


def collision_chain(kinds, blocks):
    """(root, collision object, body, shape) indices of the root's Havok chain, or None."""
    _, _, _, co, _ = av_links(blocks[0])
    if co < 0:
        return None
    target, flags, body = struct.unpack_from("<iHi", blocks[co], 0)
    shape = struct.unpack_from("<i", blocks[body], 0)[0]
    return 0, co, body, shape


# Fields of a fixed bhkRigidBody that carry meaning (offset, length); the rest are unused bytes the game's files fill
# with leftovers (pointers, padding) and the block index of the shape.
RIGID_BODY_FIELDS = [(4, 4), (12, 1), (16, 12), (28, 1), (30, 2), (32, 4), (36, 4), (44, 4), (48, 4), (52, 12),
                     (68, 16), (84, 32), (116, 48), (164, 12), (180, 36), (224, 12)]
BOX_SHAPE_FIELDS = [(0, 4), (4, 4)]


class CollisionLinks(unittest.TestCase):
    def test_every_link_points_to_the_right_block_type(self):
        parts = [nif_write.Part("a", nif_write.box(10, 20, 30), "t.dds", "n.dds"),
                 nif_write.Part("b", nif_write.panel(4, 4), "t.dds", "n.dds", glow="g.dds")]
        kinds, blocks = block_offsets(nif_write.write_nif(parts, (5, 10, 15)))
        extras, controller, props, co, end = av_links(blocks[0])
        self.assertEqual([kinds[e] for e in extras], ["BSXFlags"])
        self.assertEqual(struct.unpack_from("<iI", blocks[extras[0]], 0), (1, nif_write.BSX_HAVOK))
        self.assertEqual((controller, props), (-1, []))
        self.assertEqual(kinds[co], "bhkCollisionObject")
        n = struct.unpack_from("<I", blocks[0], end)[0]
        children = struct.unpack_from(f"<{n}i", blocks[0], end + 4)
        self.assertEqual([kinds[c] for c in children], ["NiTriShape"] * len(parts))
        root, co, body, shape = collision_chain(kinds, blocks)
        target, flags, _ = struct.unpack_from("<iHi", blocks[co], 0)
        self.assertEqual((target, flags), (root, 1))
        self.assertEqual((kinds[body], kinds[shape]), ("bhkRigidBody", "bhkBoxShape"))
        # The game's files always list a Havok block after the blocks it links to.
        self.assertLess(shape, body)
        self.assertLess(body, co)
        self.assertLess(co, min(children))
        for c in children:
            _, ctrl, props, coll, end = av_links(blocks[c])
            self.assertEqual((ctrl, coll), (-1, -1))
            self.assertEqual(sorted(kinds[p] for p in props), ["BSShaderPPLightingProperty", "NiMaterialProperty"])
            data, skin = struct.unpack_from("<ii", blocks[c], end)
            self.assertEqual((kinds[data], skin), ("NiTriShapeData", -1))
            shader = next(p for p in props if kinds[p] == "BSShaderPPLightingProperty")
            texset = struct.unpack_from("<i", blocks[shader], 34)[0]
            self.assertEqual(kinds[texset], "BSShaderTextureSet")


def read_bsa_files(path: str, prefix: str):
    """Yields (name, bytes) of the files under `prefix` in a version 104 BSA (zlib-compressed or not)."""
    import zlib
    with open(path, "rb") as f:
        data = f.read()
    magic, version, folder_off, flags, nfold, nfile, len_fold, len_name, _ = struct.unpack_from("<4s8I", data, 0)
    assert magic == b"BSA\0" and version == 104
    names_at = folder_off + nfold * 16 + nfold + len_fold + nfile * 16
    names = data[names_at:names_at + len_name].split(b"\0")
    p = folder_off + nfold * 16
    ni = 0
    for i in range(nfold):
        count = struct.unpack_from("<I", data, folder_off + i * 16 + 8)[0]
        n = data[p]
        folder = data[p + 1:p + n].decode("cp1252").lower()
        p += 1 + n
        for _ in range(count):
            size, off = struct.unpack_from("<II", data, p + 8)
            p += 16
            name = folder + "\\" + names[ni].decode("cp1252").lower()
            ni += 1
            if not name.startswith(prefix):
                continue
            compressed = bool(flags & 4) ^ bool(size & 0x40000000)
            raw = data[off:off + (size & 0x3FFFFFFF)]
            if flags & 0x100:
                raw = raw[1 + raw[0]:]
            yield name, zlib.decompress(raw[4:]) if compressed else raw


@unittest.skipUnless(GAME, "needs --game or NVRTX_GAME")
class VanillaCollision(unittest.TestCase):
    """The generated chain against the fixed box chains (bhkCollisionObject > bhkRigidBody > bhkBoxShape, motion
    system fixed) of the game's own meshes, field by field."""

    @classmethod
    def setUpClass(cls):
        cls.vanilla = []
        bsa = os.path.join(GAME, "Data", "Fallout - Meshes.bsa")
        for name, data in read_bsa_files(bsa, "meshes\\clutter"):
            if not name.endswith(".nif"):
                continue
            try:
                kinds, blocks = block_offsets(data)
                chain = collision_chain(kinds, blocks)
            except Exception:
                continue
            if not chain or kinds[chain[2]] != "bhkRigidBody" or kinds[chain[3]] != "bhkBoxShape":
                continue
            if blocks[chain[2]][212] != nif_write.MOTION_FIXED:
                continue
            cls.vanilla.append((name, kinds, blocks, chain))

    def test_found_vanilla_chains(self):
        self.assertGreaterEqual(len(self.vanilla), 3)

    def test_chain_matches_vanilla_field_by_field(self):
        kinds, blocks = block_offsets(nif_write.write_nif(
            [nif_write.Part("a", nif_write.box(70, 70, 70), "t.dds", "n.dds")], (35, 35, 35)))
        root, co, body, shape = collision_chain(kinds, blocks)
        for name, vk, vb, (vroot, vco, vbody, vshape) in self.vanilla:
            # Block order and link targets.
            self.assertLess(vshape, vbody, name)
            self.assertLess(vbody, vco, name)
            self.assertEqual(vk[struct.unpack_from("<i", vb[vco], 0)[0]], vk[0], name)
        self.assertEqual(kinds[struct.unpack_from("<i", blocks[co], 0)[0]], kinds[0])
        # bhkCollisionObject flags.
        self.assertIn(blocks[co][4:6], {vb[vco][4:6] for _, _, vb, (_, vco, _, _) in self.vanilla})
        # BSXFlags value.
        vbsx = {struct.unpack_from("<I", vb[vk.index("BSXFlags")], 4)[0] for _, vk, vb, _ in self.vanilla}
        self.assertIn(struct.unpack_from("<I", blocks[kinds.index("BSXFlags")], 4)[0], vbsx)
        for off, n in RIGID_BODY_FIELDS:
            values = {vb[vbody][off:off + n] for _, _, vb, (_, _, vbody, _) in self.vanilla}
            self.assertIn(blocks[body][off:off + n], values, f"bhkRigidBody bytes {off}..{off + n}")
        for off, n in BOX_SHAPE_FIELDS:
            values = {vb[vshape][off:off + n] for _, _, vb, (_, _, _, vshape) in self.vanilla}
            self.assertIn(blocks[shape][off:off + n], values, f"bhkBoxShape bytes {off}..{off + n}")


class AimReport(unittest.TestCase):
    def test_parse_and_verdicts(self):
        import aim_report
        os.makedirs(TMP, exist_ok=True)
        log = os.path.join(TMP, "remix-comp.log")
        line = ("[12:00:00.000] Scopes: aim check: WeapHuntingRifle mods 1 realistic target {t} {d:.1f} m | lens R "
                "{r:+.3f} U {u:+.3f} mrad (+0.0 / +0.0 cm) | shot R +0.500 U -1.000 mrad (+5.0 / -10.0 cm) | "
                "bar {bar:.2f} {v}\n")
        with open(log, "w") as f:
            for i in range(5):
                f.write(line.format(t="0100083C", d=100.0, r=0.1, u=-0.1, bar=0.25, v="PASS"))
            for i in range(5):
                f.write(line.format(t="0100086B", d=100.0, r=0.6, u=0.0, bar=0.5, v="FAIL"))
            f.write(line.format(t="01000893", d=50.0, r=0.0, u=0.0, bar=0.5, v="PASS"))
            f.write("[12:00:01.000] Scopes: aim check: WeapHuntingRifle mods 1 realistic target 0100083C skipped (VATS)\n")
        lanes = {"00083C": ("main 100", "main"), "00086B": ("az -10", "off-axis"), "000893": ("compass S", "compass")}
        rows = aim_report.summarize(list(aim_report.parse(log)), lanes, 5)
        verdicts = {r["target"]: r["verdict"] for r in rows}
        self.assertEqual(verdicts, {"main 100": "PASS", "az -10": "FAIL", "compass S": "4 more shot(s)"})
        main = next(r for r in rows if r["target"] == "main 100")
        self.assertAlmostEqual(main["lens_mean_mrad"], 0.141, places=3)


@unittest.skipUnless(GAME, "needs --game or NVRTX_GAME")
class Build(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import build
        cls.out = [os.path.join(TMP, "a"), os.path.join(TMP, "b")]
        for out in cls.out:
            if os.path.isdir(out):
                shutil.rmtree(out)
            build.main(["--game", GAME, "--out", out])
        cls.vanilla = tes4.Plugin(os.path.join(GAME, "Data", "FalloutNV.esm"), types=list(FIXED))
        cls.plugin = tes4.Plugin(os.path.join(cls.out[0], "NVRTXDevTestCell.esp"))
        with open(os.path.join(cls.out[0], "layout.json")) as f:
            cls.layout = json.load(f)

    def files(self, root):
        out = {}
        for d, _, names in os.walk(root):
            for n in names:
                p = os.path.join(d, n)
                with open(p, "rb") as f:
                    out[os.path.relpath(p, root)] = f.read()
        return out

    def test_two_builds_are_identical(self):
        a, b = self.files(self.out[0]), self.files(self.out[1])
        self.assertEqual(sorted(a), sorted(b))
        diff = [k for k in a if a[k] != b[k]]
        self.assertEqual(diff, [])

    def test_subrecord_sizes_match_vanilla(self):
        vanilla = collections.defaultdict(collections.Counter)
        for rec, _ in self.vanilla.records:
            for s in rec.subrecords:
                if s.type in FIXED[rec.type]:
                    vanilla[(rec.type, s.type)][len(s.data)] += 1
        seen = set()
        for rec, _ in self.plugin.records:
            for s in rec.subrecords:
                if s.type in FIXED.get(rec.type, ()):
                    key = (rec.type, s.type)
                    self.assertIn(len(s.data), vanilla[key], f"{key} size {len(s.data)} not in vanilla {vanilla[key]}")
                    seen.add(key)
        self.assertGreater(len(seen), 20)

    def test_every_nif_reads_back(self):
        root = os.path.join(self.out[0], "meshes")
        count = 0
        for d, _, names in os.walk(root):
            for n in names:
                with open(os.path.join(d, n), "rb") as f:
                    kinds, blocks, _, _ = read_nif(f.read())
                for k, b in zip(kinds, blocks):
                    if k == "NiTriShapeData":
                        nv, nt = tri_shape_counts(b)
                        self.assertGreater(nv, 0)
                        self.assertGreater(nt, 0)
                    if k in VANILLA_BLOCK_SIZES:
                        self.assertEqual(len(b), VANILLA_BLOCK_SIZES[k], (n, k))
                count += 1
        self.assertGreater(count, 100)

    def test_every_dds_parses_and_hash_matches(self):
        for name, t in self.layout["textures"].items():
            with open(os.path.join(self.out[0], t["path"].replace("\\", os.sep)), "rb") as f:
                data = f.read()
            h = dds_write.parse_header(data)
            self.assertEqual((h["magic"], h["size"], h["bits"]), (b"DDS ", 124, 32), name)
            mip0 = data[128:128 + h["width"] * h["height"] * 4]
            import xxhash
            self.assertEqual(f"{xxhash.xxh3_64_intdigest(mip0):016X}", t["hash"], name)

    def test_editor_ids(self):
        edids = [r.editor_id for r, _ in self.plugin.records if r.editor_id]
        self.assertEqual(len(edids), len(set(e.lower() for e in edids)))
        for e in edids:
            self.assertRegex(e, r"^NVRTX[A-Za-z0-9]+$")

    def test_every_model_and_texture_exists(self):
        for rec, _ in self.plugin.records:
            s = rec.get(b"MODL")
            if s:
                path = os.path.join(self.out[0], "meshes", s.data.rstrip(b"\0").decode().replace("\\", os.sep))
                self.assertTrue(os.path.isfile(path), path)

    def test_remix_mod(self):
        mods = os.path.join(self.out[0], "Root", "rtx-remix", "mods")
        with open(os.path.join(mods, "NVRTXTestCell", "mod.usda")) as f:
            text = f.read()
        names = re.findall(r'over "(mat_[0-9A-F]{16})"', text)
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(len(names), len(self.layout["materials"]))
        self.assertEqual(sorted(os.listdir(os.path.join(mods, "owners"))), sorted(names))
        try:
            from pxr import Usd
        except ImportError:
            return
        stage = Usd.Stage.Open(os.path.join(mods, "NVRTXTestCell", "mod.usda"))
        # The runtime walks /RootNode/Looks with the active-prim filter, which keeps "over" prims.
        looks = stage.GetPrimAtPath("/RootNode/Looks")
        self.assertEqual(len(list(looks.GetFilteredChildren(Usd.PrimIsActive))), len(names))

    def test_script_blocks_balance(self):
        with open(os.path.join(self.out[0], "nvse", "plugins", "scripts", "gr_NVRTXTestCell.txt"), "rb") as f:
            text = f.read().decode("cp1252")
        stack = []
        for line in text.splitlines():
            word = line.split(";")[0].strip()
            first = word.split(" ")[0].lower() if word else ""
            if first in ("if",):
                stack.append("if")
            elif first == "endif":
                self.assertEqual(stack.pop(), "if", line)
            elif first in ("while", "foreach"):
                stack.append("loop")
            elif first == "loop":
                self.assertEqual(stack.pop(), "loop", line)
            elif "begin function" in word:
                stack.append("end")
            elif first == "end":
                self.assertEqual(stack.pop(), "end", line)
        self.assertEqual(stack, [])
        self.assertNotRegex(text, r"\{(weap|scope|imod|ammo|armo|alch|misc|chip|ccrd|cmny|keym|note|book|bycrate|"
                                  r"proj|cm|impacts|m_yard|m_bench|m_compass|w_clear|plugin)\}")
        for ref in re.findall(r'GetFormFromMod "NVRTXDevTestCell.esp" "([0-9A-F]{6})"', text):
            self.assertTrue(any((r.form_id & 0xFFFFFF) == int(ref, 16) for r, _ in self.plugin.records), ref)

    def ground_top(self, x, y):
        tops = [g["top"] for g in self.layout["ground"]
                if g["rect"][0] <= x <= g["rect"][1] and g["rect"][2] <= y <= g["rect"][3]]
        return min(tops) if tops else None

    def test_ground_covers_every_target(self):
        for t in self.layout["targets"]:
            x, y, z = t["center"]
            top = self.ground_top(x, y)
            self.assertIsNotNone(top, t["name"])
            size = t["size_m"] * self.layout["units_per_m"]
            self.assertLess(top, z - size / 2 - size * 0.06, f"{t['name']}: the face or its ledge reaches the ground")

    def test_lines_of_sight_clear_the_ground(self):
        for t in self.layout["targets"]:
            o, c = t["origin"][:2] + [t["origin"][2] if len(t["origin"]) > 2 else 0.0], t["center"]
            for i in range(1, 400):
                f = i / 400
                p = [a + (b - a) * f for a, b in zip(o, c)]
                if math.hypot(p[0] - o[0], p[1] - o[1]) < 3.5 * self.layout["units_per_m"]:
                    continue   # the bench's own floor and rail
                top = self.ground_top(p[0], p[1])
                if top is not None:
                    self.assertGreater(p[2], top + 5.0, f"{t['name']}: the line of sight hits the ground at {p}")

    def test_no_water(self):
        for rec, _ in self.plugin.records:
            if rec.type == b"CELL":
                self.assertEqual(rec.get(b"DATA").data[0] & 0x02, 0, rec.editor_id)
                if not rec.flags & tes4.FLAG_PERSISTENT:
                    self.assertEqual(struct.unpack("<f", rec.get(b"XCLW").data)[0], tes4.NO_WATER_HEIGHT)
            if rec.type == b"WRLD":
                self.assertEqual(struct.unpack("<ff", rec.get(b"DNAM").data)[1], tes4.NO_WATER_HEIGHT)

    def test_layout(self):
        self.assertEqual(len([t for t in self.layout["targets"] if t["lane"] == "main"]), 10)
        for t in self.layout["targets"]:
            self.assertAlmostEqual(sum(c * c for c in t["right"]), 1.0, places=4)
            self.assertAlmostEqual(sum(a * b for a, b in zip(t["right"], t["up"])), 0.0, places=4)
        self.assertEqual(len(self.layout["containers"]), 21)


if __name__ == "__main__":
    unittest.main(verbosity=2)
