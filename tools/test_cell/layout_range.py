"""The range interior NVRTXTestRange: item hall, bench, main lane, off-axis set, compass set and pads.

Axes: +Y is the main lane (north), +X east, +Z up; 70 game units per meter. The bench stand point is the origin.
Only rotations of 0 and 180 degrees are used where a face must look one way, except target faces, which turn by
their azimuth (the engine's Z rotation is the heading, clockwise seen from above) and are double-sided boxes.
"""

import math

import numpy as np

import colors
import dds_write
import glyphs
import nif_write
import tes4
from build import RANGE_CELL, m

MAIN_DISTANCES_M = [5, 10, 25, 50, 100, 150, 200, 300, 500, 1000]
OFF_AXIS_DISTANCE_M = 100
OFF_AXIS_DEGREES = [-10, -5, 5, 10]
COMPASS_DISTANCE_M = 50
COMPASS_BENCH = (m(120), -m(60), 0.0)
COMPASS_HEADINGS = [("S", 180.0), ("E", 90.0), ("W", 270.0), ("NE", 45.0)]
TARGET_SIZE_MRAD = 20.0
# The aim check's pass bar per lane: the mean of 5 impacts within this angle of the lens axis.
BAR_MRAD = {"main": 0.25, "off-axis": 0.5, "compass": 0.5}
TARGET_HEIGHT = m(1.5)  # target centers above the floor
FACE_TEXTURE = 1024
FLOOR_GRAY = 0.18
GROUND_GRAY = 0.18

# The item hall's containers: (key, label). The script fills each from the loaded forms.
CATEGORIES = [
    ("Pistols", "PISTOLS"), ("Rifles", "RIFLES"), ("Automatic", "AUTOMATIC"), ("Shotguns", "SHOTGUNS"),
    ("EnergyPistols", "ENERGY PISTOLS"), ("EnergyRifles", "ENERGY RIFLES"), ("Heavy", "HEAVY / LAUNCHERS"),
    ("Explosives", "EXPLOSIVES / THROWN"), ("Melee", "MELEE"), ("Unarmed", "UNARMED"), ("Scoped", "SCOPED WEAPONS"),
    ("WeaponMods", "WEAPON MODS"), ("Ammo", "AMMO"), ("Armor", "ARMOR"), ("Headgear", "HEADGEAR"),
    ("Chems", "CHEMS / MEDICINE"), ("Food", "FOOD / DRINK"), ("Misc", "MISC"), ("Papers", "KEYS / NOTES / BOOKS"),
    ("Currency", "CURRENCY / CARDS"), ("ByPlugin", "BY PLUGIN"),
]

# Pads: (key, label, action) near the main bench, and the compass bench's own.
PADS = [
    ("PadToYard", "TO TONE YARD", "to_yard"), ("PadToCompass", "TO COMPASS BENCH", "to_compass"),
    ("PadToBench", "SNAP TO BENCH", "to_bench"), ("PadPrecision", "PRECISION MODE", "precision"),
    ("PadResetLog", "CLEAR IMPACT LOG", "reset_log"), ("PadAmmo", "AMMO FOR HELD WEAPON", "ammo"),
    ("PadModsOn", "INSTALL WEAPON MODS", "mods_on"), ("PadModsOff", "REMOVE WEAPON MODS", "mods_off"),
]


def target_face_image() -> np.ndarray:
    """A 20 x 20 mrad face: light gray, a line every 1 mrad, heavier every 5, rings at 1, 2, 5 and 10 mrad, a
    0.2 mrad center dot and a border."""
    n = FACE_TEXTURE
    px = n / TARGET_SIZE_MRAD
    img = dds_write.solid(n, n, (205, 205, 205))
    yy, xx = np.mgrid[0:n, 0:n]
    cx = cy = (n - 1) / 2
    u = (xx - cx) / px
    v = (yy - cy) / px

    def lines(coord, step, width):
        d = np.abs(coord / step - np.round(coord / step)) * step * px
        return d <= width / 2

    thin = lines(u, 1.0, 1.5) | lines(v, 1.0, 1.5)
    heavy = lines(u, 5.0, 4.0) | lines(v, 5.0, 4.0)
    r = np.hypot(u, v) * px
    rings = np.zeros_like(thin)
    for ring in (1.0, 2.0, 5.0, 10.0):
        rings |= np.abs(r - ring * px) <= 1.5
    dot = r <= 0.1 * px
    border = (xx < 6) | (yy < 6) | (xx >= n - 6) | (yy >= n - 6)
    img[thin, 0:3] = (120, 120, 120)
    img[heavy, 0:3] = (20, 20, 20)
    img[rings, 0:3] = (200, 30, 30)
    img[dot | border, 0:3] = (0, 0, 0)
    return img


def target_glow_image(face: np.ndarray) -> np.ndarray:
    """The glow map: the face's lines and rings bright on black, so they read at any distance."""
    lum = face[:, :, 0:3].astype(np.int32).sum(axis=2)
    img = dds_write.solid(face.shape[1], face.shape[0], (0, 0, 0))
    marks = lum < 3 * 180
    img[marks, 0:3] = (255, 255, 255)
    return img


def bench_plate_image() -> np.ndarray:
    """The bench plate: two foot outlines and a heading arrow toward the top edge (+Y)."""
    n = 512
    img = dds_write.solid(n, n, (60, 60, 64))
    for x0 in (150, 290):
        img[300:460, x0:x0 + 70, 0:3] = (200, 200, 60)
        img[310:450, x0 + 8:x0 + 62, 0:3] = (60, 60, 64)
    img[90:280, 246:266, 0:3] = (230, 230, 230)
    for i in range(70):
        img[40 + i, 256 - i:256 + i, 0:3] = (230, 230, 230)
    glyphs.draw_text(img, "FACE +Y", 170, 6, 4, (230, 230, 230))
    return img


def main_target_height(distance_m: float) -> float:
    """A main lane target's center height: 1.5 m, or higher where the face and its ledge would reach the ground."""
    size = m(distance_m * TARGET_SIZE_MRAD / 1000.0)
    return max(TARGET_HEIGHT, size / 2 + size * 0.08 + 20.0)


def los_frame(origin, center):
    """Unit right / up / back vectors of the plane facing the shooter at `origin` (horizontal right)."""
    d = [c - o for c, o in zip(center, origin)]
    dist = math.sqrt(sum(c * c for c in d))
    f = [c / dist for c in d]
    right = [f[1], -f[0], 0.0]
    rl = math.hypot(right[0], right[1])
    right = [right[0] / rl, right[1] / rl, 0.0]
    up = [right[1] * f[2] - right[2] * f[1], right[2] * f[0] - right[0] * f[2], right[0] * f[1] - right[1] * f[0]]
    return right, up, [-c for c in f], dist


def build(ctx):
    cell = ctx.interior(RANGE_CELL, "NVRTX Test Range", (90, 90, 90), (110, 105, 100))
    layout = ctx.layout
    floor_codes = colors.codes((FLOOR_GRAY,) * 3)

    # Floors: under the item hall and the bench, ending 3 m in front of the stand point (with a low rail) so the
    # lines of sight to the sunk targets clear it, and under the compass bench.
    tile = ctx.solid_box("floor_tile", (2048.0, 2048.0, 32.0), floor_codes)
    for x in (-1024.0, 1024.0):
        for y in (-3072.0, -1024.0):
            ctx.place(cell, tile, (x, y, -16.0))
    front = ctx.solid_box("floor_front", (4096.0, m(3), 32.0), floor_codes)
    ctx.place(cell, front, (0.0, m(1.5), -16.0))
    rail = ctx.solid_box("floor_rail", (4096.0, m(0.1), m(0.25)), (90, 80, 40))
    ctx.place(cell, rail, (0.0, m(3) - m(0.05), m(0.125)))
    ctx.place(cell, tile, (COMPASS_BENCH[0], COMPASS_BENCH[1], -16.0))

    # Bench: the plate, the stand point marker, standing and crouching rests, lights.
    plate_tex = ctx.texture("bench_plate", bench_plate_image())
    plate = ctx.static("bench_plate", [ctx.part("bench_plate", nif_write.floor_panel(m(1.2), m(1.2)), plate_tex)],
                       (m(1.2), m(1.2), 1.0), collision=False)
    heading = ctx.vanilla["XMarkerHeading"][0]
    for key, origin in (("Bench", (0.0, 0.0, 0.0)), ("CompassBench", COMPASS_BENCH)):
        ctx.place(cell, plate, (origin[0], origin[1], 0.5))
        marker = ctx.place(cell, heading, origin, name=key + "Marker")
        layout["markers"][key] = {"ref": f"{marker & 0xFFFFFF:06X}", "pos": list(origin)}
    rest_codes = (110, 90, 70)
    stand_rest = ctx.solid_box("rest_standing", (m(0.3), m(0.3), m(1.3)), rest_codes)
    crouch_rest = ctx.solid_box("rest_crouching", (m(0.3), m(0.3), m(0.8)), rest_codes)
    ctx.place(cell, stand_rest, (m(0.45), m(0.6), m(0.65)))
    ctx.place(cell, crouch_rest, (-m(0.45), m(0.6), m(0.4)))
    coc = ctx.vanilla["COCMarkerHeading"][0]
    ctx.place(cell, coc, (0.0, -m(1.5), 0.0), name="RangeCOC")

    lamp = ctx.ids.new("LIGH:RangeLamp")
    ctx.writer.add(tes4.ligh(lamp, "NVRTXRangeLamp", int(m(12)), (255, 246, 232)))
    for pos in ((0.0, -m(3), m(4)), (0.0, -m(14), m(4)), (-m(8), -m(20), m(4)), (m(8), -m(20), m(4)),
                (COMPASS_BENCH[0], COMPASS_BENCH[1], m(4))):
        ctx.place(cell, lamp, pos)

    # Targets: one shared face texture and glow map; a mesh, label and light per size.
    face = target_face_image()
    face_tex = ctx.texture("target_face", face)
    glow_tex = ctx.texture("target_face_g", target_glow_image(face), tagged=False)
    ledge_codes = (70, 70, 70)

    def target(name, lane, origin, center, distance_m, rot_z):
        size = m(distance_m * TARGET_SIZE_MRAD / 1000.0)
        key = f"target_{int(distance_m)}m"
        thick = max(2.0, size * 0.01)
        base = ctx.static(key, [ctx.part(key, nif_write.box(size, thick, size), face_tex, glow=glow_tex,
                                         emissive=(0.15, 0.15, 0.15))], (size, thick, size))
        rot = (0.0, 0.0, math.radians(rot_z))
        ref = ctx.place(cell, base, center, rot, name="Target_" + name)
        cm = distance_m / 10.0
        sq = f"{cm:g} CM"
        title = f"{distance_m:g} M" if lane == "main" else f"{distance_m:g} M  {name.upper()}"
        lab = ctx.label(f"target_{name}", f"{title}\n1 SQ = {sq}", size / 70.0, size / 70.0 / 4.0)
        up_off = size / 2 + size / 8 + size * 0.02
        ctx.place(cell, lab, (center[0], center[1], center[2] + up_off), rot)
        ledge = ctx.solid_box(f"ledge_{int(distance_m)}m", (size * 1.1, size * 0.3, size * 0.04), ledge_codes)
        ctx.place(cell, ledge, (center[0], center[1], center[2] - size / 2 - size * 0.04), rot)
        lkey = f"LIGH:target{int(distance_m)}"
        if lkey not in ctx.ids.names:
            ctx.writer.add(tes4.ligh(ctx.ids.new(lkey), f"NVRTXTargetLight{int(distance_m)}", int(size * 3.0),
                                     (255, 250, 240)))
        back = [c - o for c, o in zip(origin, center)]
        bl = math.sqrt(sum(c * c for c in back))
        lpos = (center[0] + back[0] / bl * size, center[1] + back[1] / bl * size, center[2] + size)
        ctx.place(cell, ctx.ids[lkey], lpos)
        right, up, normal, dist = los_frame(origin, center)
        layout["targets"].append({
            "name": name, "lane": lane, "ref": f"{ref & 0xFFFFFF:06X}", "distance_m": round(dist / 70.0, 3),
            "nominal_m": distance_m, "center": [round(c, 3) for c in center], "right": [round(c, 6) for c in right],
            "up": [round(c, 6) for c in up], "normal": [round(c, 6) for c in normal], "size_m": round(size / 70.0, 4),
            "origin": list(origin), "rot_z_deg": rot_z, "bar_mrad": BAR_MRAD[lane]})

    for d in MAIN_DISTANCES_M:
        target(f"main {d}", "main", (0.0, 0.0, TARGET_HEIGHT), (0.0, m(d), main_target_height(d)), d, 0.0)
    d = m(OFF_AXIS_DISTANCE_M)
    for deg in OFF_AXIS_DEGREES:
        a = math.radians(deg)
        target(f"az {deg:+d}", "off-axis", (0.0, 0.0, TARGET_HEIGHT),
               (d * math.sin(a), d * math.cos(a), TARGET_HEIGHT), OFF_AXIS_DISTANCE_M, float(deg))
    for deg in OFF_AXIS_DEGREES:
        a = math.radians(deg)
        target(f"el {deg:+d}", "off-axis", (0.0, 0.0, TARGET_HEIGHT),
               (0.0, d * math.cos(a), TARGET_HEIGHT + d * math.sin(a)), OFF_AXIS_DISTANCE_M, 0.0)
    cd = m(COMPASS_DISTANCE_M)
    corigin = (COMPASS_BENCH[0], COMPASS_BENCH[1], TARGET_HEIGHT)
    for label, hdg in COMPASS_HEADINGS:
        a = math.radians(hdg)
        target(f"compass {label}", "compass", corigin,
               (corigin[0] + cd * math.sin(a), corigin[1] + cd * math.cos(a), TARGET_HEIGHT), COMPASS_DISTANCE_M, hdg)

    build_ground(ctx, cell)

    # Item hall: two rows of crates facing +Y behind the firing line, each under its label.
    crate_size = (m(1.0), m(0.6), m(0.8))
    rows = [CATEGORIES[:11], CATEGORIES[11:]]
    for ri, (row, y) in enumerate(zip(rows, (-m(14), -m(24)))):
        for ci, (key, text) in enumerate(row):
            x = (ci - (len(row) - 1) / 2) * m(1.6)
            tex = ctx.texture(f"crate_{key}", glyphs.label_image(text, 256, 256, (240, 220, 160), (70, 55, 40)))
            model = ctx.mesh(f"crate_{key}", [ctx.part(f"crate_{key}", nif_write.box(*crate_size), tex)],
                             tuple(s / 2 for s in crate_size))
            form = ctx.ids.new("CONT:" + key)
            half = tuple(s / 2 for s in crate_size)
            ctx.writer.add(tes4.cont(form, "NVRTXCrate" + key, "Test: " + text.title(), model,
                                     (-half[0], -half[1], -half[2], half[0], half[1], half[2])))
            ref = ctx.place(cell, form, (x, y, crate_size[2] / 2), (0.0, 0.0, math.pi), name="Crate" + key)
            lab = ctx.label(f"crate_{key}", text, 1.4, 0.35)
            ctx.place(cell, lab, (x, y + crate_size[1] / 2, crate_size[2] + m(0.4)), (0.0, 0.0, math.pi))
            layout["containers"].append({"key": key, "label": text, "ref": f"{ref & 0xFFFFFF:06X}",
                                         "base": f"{form & 0xFFFFFF:06X}"})
            if key == "ByPlugin":
                # The plugin list comes from a pad beside the crate: activating the crate opens it at once.
                add_pad(ctx, cell, "PadPickPlugin", "CHOOSE PLUGIN", "pick_plugin", (x + m(1.0), y + m(1.2), m(0.4)))

    # Pads: boxes with their text on every face, in a row behind the bench.
    pads = PADS + [("PadCompassToBench", "TO MAIN BENCH", "to_bench")]
    for i, (key, text, action) in enumerate(pads):
        if key == "PadCompassToBench":
            pos = (COMPASS_BENCH[0], COMPASS_BENCH[1] - m(2.5), m(0.4))
        else:
            pos = ((i - (len(PADS) - 1) / 2) * m(1.2), -m(4), m(0.4))
        add_pad(ctx, cell, key, text, action, pos)


def add_pad(ctx, cell, key, text, action, pos):
    """An activator box (0.8 m, waist high) with its text on every face."""
    size = (m(0.8), m(0.8), m(0.8))
    tex = ctx.texture(f"pad_{key}", glyphs.label_image(text, 256, 256, (255, 255, 255), (30, 70, 120)))
    model = ctx.mesh(f"pad_{key}", [ctx.part(f"pad_{key}", nif_write.box(*size), tex)], tuple(s / 2 for s in size))
    form = ctx.ids.new("ACTI:" + key)
    half = tuple(s / 2 for s in size)
    ctx.writer.add(tes4.acti(form, "NVRTX" + key, text.title(), model,
                             (-half[0], -half[1], -half[2], half[0], half[1], half[2])))
    ref = ctx.place(cell, form, pos, name=key)
    ctx.layout["pads"].append({"key": key, "label": text, "action": action, "ref": f"{ref & 0xFFFFFF:06X}"})
    return ref


# The ground under the whole range: 18% gray slabs with collision, their top just under the floors' (so the floors
# win where both are), from behind the item hall to past the 1000 m target and over the compass bench's area. The
# low off-axis targets sit in a trench along the main lane, deep enough that every line of sight to them stays above
# its floor. Units are game units; rects are (x0, x1, y0, y1).
GROUND_TOP = -2.0
GROUND_RECT = (-4096.0, 12288.0, -8192.0, 73728.0)
TRENCH = (-350.0, 350.0, 420.0, 7210.0)
TRENCH_TOP = -1300.0
GROUND_TILE = 4096.0
SLAB = 32.0
MARKER_EVERY_M = 100
MARKER_HALF_WIDTH = 2000.0


def ground_rects():
    """(rect, top) of every piece of ground: the big rect minus the trench, and the trench's floor."""
    gx0, gx1, gy0, gy1 = GROUND_RECT
    tx0, tx1, ty0, ty1 = TRENCH
    return [((gx0, tx0, gy0, gy1), GROUND_TOP), ((tx1, gx1, gy0, gy1), GROUND_TOP),
            ((tx0, tx1, gy0, ty0), GROUND_TOP), ((tx0, tx1, ty1, gy1), GROUND_TOP), (TRENCH, TRENCH_TOP)]


def build_ground(ctx, cell):
    codes = colors.codes((GROUND_GRAY,) * 3)
    for (x0, x1, y0, y1), top in ground_rects():
        nx = max(1, math.ceil((x1 - x0) / GROUND_TILE))
        ny = max(1, math.ceil((y1 - y0) / GROUND_TILE))
        w, d = (x1 - x0) / nx, (y1 - y0) / ny
        slab = ctx.solid_box(f"ground_{int(round(w))}x{int(round(d))}", (w, d, SLAB), codes)
        for i in range(nx):
            for j in range(ny):
                ctx.place(cell, slab, (x0 + (i + 0.5) * w, y0 + (j + 0.5) * d, top - SLAB / 2))
        ctx.layout["ground"].append({"rect": [x0, x1, y0, y1], "top": top})
    # The trench's walls and ends.
    tx0, tx1, ty0, ty1 = TRENCH
    depth = GROUND_TOP - TRENCH_TOP
    half = (ty1 - ty0) / 2
    side = ctx.solid_box("trench_side", (20.0, half, depth), codes)
    for x in (tx0 - 10.0, tx1 + 10.0):
        for y in (ty0 + half / 2, ty0 + 1.5 * half):
            ctx.place(cell, side, (x, y, TRENCH_TOP + depth / 2))
    end = ctx.solid_box("trench_end", (tx1 - tx0 + 40.0, 20.0, depth), codes)
    for y in (ty0 - 10.0, ty1 + 10.0):
        ctx.place(cell, end, (0.0, y, TRENCH_TOP + depth / 2))
    # Range markers every 100 m: a lighter stripe across the lane (split around the trench) and a flat label.
    stripe_codes = colors.codes((0.36,) * 3)
    for k in range(1, 1000 // MARKER_EVERY_M + 1):
        y = m(k * MARKER_EVERY_M)
        pieces = [(-MARKER_HALF_WIDTH, MARKER_HALF_WIDTH)]
        if TRENCH[2] <= y <= TRENCH[3]:
            pieces = [(-MARKER_HALF_WIDTH, TRENCH[0] - 20.0), (TRENCH[1] + 20.0, MARKER_HALF_WIDTH)]
        for a, b in pieces:
            key = f"marker_stripe_{int(b - a)}"
            tex = ctx.texture("tex_" + key, dds_write.solid(16, 16, stripe_codes))
            stripe = ctx.static(key, [ctx.part(key, nif_write.floor_panel(b - a, m(0.5)), tex)], (b - a, m(0.5), 1.0),
                                collision=False)
            ctx.place(cell, stripe, ((a + b) / 2, y, GROUND_TOP + 0.5))
        text = f"{k * MARKER_EVERY_M} M"
        key = f"marker_label_{k * MARKER_EVERY_M}"
        tex = ctx.texture(key, glyphs.label_image(text, 256, 128, (230, 230, 230), (60, 60, 60)))
        label = ctx.static(key, [ctx.part(key, nif_write.floor_panel(m(4), m(2)), tex)], (m(4), m(2), 1.0),
                           collision=False)
        for x in (-m(12), m(12)):
            ctx.place(cell, label, (x, y - m(2), GROUND_TOP + 0.5))


def ground_top_at(x: float, y: float):
    """The ground's top at (x, y), or None outside the ground."""
    for (x0, x1, y0, y1), top in ground_rects():
        if x0 <= x <= x1 and y0 <= y <= y1:
            if (x0, x1, y0, y1) == TRENCH:
                return top
            if not (TRENCH[0] < x < TRENCH[1] and TRENCH[2] < y < TRENCH[3]):
                return top
    return None
