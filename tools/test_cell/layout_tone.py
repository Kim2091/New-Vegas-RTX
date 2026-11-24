"""The tone yard: its own worldspace NVRTXTestYardWorld (vanilla climate and weather by EditorID) with one named cell
NVRTXTestYard at grid (0, 0), floored with 18% gray slabs.

Contents: a sunlit wall facing south and the same patches on a wall facing north (skylight only), an emissive wall
under a canopy (1-stop steps over 12 stops, white, R, G, B), sample plinths (roughness and metal ladders, colored
metals, clear and tinted glass, a mirror, gray and white spheres), a closed dark room with a two-turn light-trap
corridor holding the gray ramp, the 24-patch chart and a switchable light box, and pads.

Every face that must look one way uses a rotation of 0 or 180 degrees; pads and buttons are boxes textured on every
side.
"""

import math

import colors
import dds_write
import glyphs
import nif_write
import tes4
from build import YARD_CELL, YARD_WORLD, m
from layout_range import add_pad

PATCH = m(1.0)
PATCH_PITCH = PATCH + 5.0
LABEL_H = m(0.3)
ROW_PITCH = PATCH + LABEL_H + 9.0
PATCHES_PER_ROW = 17
EMISSIVE_STOPS = 13  # 0 .. 12 EV, 1-stop steps
EMISSIVE_BASE = 1.0 / 64.0  # the emissive intensity at 0 EV in the Remix mod
EMISSIVE_COLORS = [("white", (1.0, 1.0, 1.0)), ("red", (1.0, 0.0, 0.0)), ("green", (0.0, 1.0, 0.0)),
                   ("blue", (0.0, 0.0, 1.0))]
ROUGHNESS_LADDER = [0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0]
METAL_LADDER = [0.0, 0.25, 0.5, 0.75, 1.0]
METAL_ROUGHNESS = 0.3
# Colored metals: albedo as linear sRGB (common reference values for the metals' F0).
COLORED_METALS = [("gold", (1.0, 0.766, 0.336)), ("copper", (0.955, 0.638, 0.538)),
                  ("aluminum", (0.913, 0.922, 0.924)), ("iron", (0.562, 0.565, 0.578))]
GLASS = [("clear glass", (1.0, 1.0, 1.0)), ("green glass", (0.55, 0.85, 0.6)), ("amber glass", (0.95, 0.65, 0.25))]
LIGHT_BOX = [("White", (255, 255, 255)), ("Warm", (255, 180, 110)), ("Cool", (170, 200, 255)),
             ("Saturated", (255, 30, 30))]
YARD_PADS = [("PadToRange", "TO RANGE", "to_range"), ("PadNoon", "NOON", "noon"), ("PadSunset", "SUNSET", "sunset"),
             ("PadMidnight", "MIDNIGHT", "midnight"), ("PadClear", "CLEAR WEATHER", "clear"),
             ("PadFreeze", "FREEZE TIME", "freeze")]
SPHERE_R = m(0.25)


def patch_sets():
    """The wall's patch list: (set, name, linear RGB)."""
    out = []
    for name, rgb in colors.PRIMARIES + colors.SECONDARIES + colors.WHITE_BLACK:
        out.append(("basic", name, rgb))
    out += [("gray", n, rgb) for n, rgb in colors.gray_ramp()]
    out += [("chart", n, rgb) for n, rgb, _ in colors.chart_24()]
    out += [("skin", n, rgb) for n, rgb in colors.code_table(colors.SKIN_CODES)]
    out += [("foliage", n, rgb) for n, rgb in colors.code_table(colors.FOLIAGE_CODES)]
    for sat in (1.0, 0.6, 0.3):
        out += [("hue", n, rgb) for n, rgb in colors.hue_ramp(sat)]
    out += [("near white", n, rgb) for n, rgb in colors.near_white_ramp()]
    out += [("near black", n, rgb) for n, rgb in colors.near_black_ramp()]
    return out


def slug(text: str) -> str:
    return "".join(c if c.isalnum() else "_" for c in text.lower()).strip("_")


class Yard:
    def __init__(self, ctx):
        self.ctx = ctx
        ids = ctx.ids
        world_form = ids.new("WRLD:" + YARD_WORLD)
        pcell = tes4.Cell(tes4.world_persistent_cell(ids.new("CELL:yard persistent")))
        climate = ctx.vanilla["Climate"][0]
        water = ctx.vanilla["Water"][0]
        imgs = ctx.vanilla["ImageSpace"][0]
        wrec = tes4.wrld(world_form, YARD_WORLD, "NVRTX Test Yard", climate, water, imgs, ((-1, -1), (1, 1)),
                         tes4.WORLD_SMALL | tes4.WORLD_NO_FAST_TRAVEL | tes4.WORLD_NO_LOD_WATER, tes4.NO_WATER_HEIGHT)
        self.world = tes4.World(wrec, pcell)
        ctx.writer.worlds.append(self.world)
        cform = ids.new("CELL:" + YARD_CELL)
        self.cell = tes4.Cell(tes4.exterior_cell(cform, YARD_CELL, "NVRTX Test Yard", 0, 0), grid=(0, 0))
        self.world.cells.append(self.cell)
        ctx.layout["cells"][YARD_CELL] = {"form": f"{cform & 0xFFFFFF:06X}", "kind": "exterior",
                                          "world": f"{world_form & 0xFFFFFF:06X}", "world_edid": YARD_WORLD}

    def place(self, base, pos, rot=(0.0, 0.0, 0.0), name="", disabled=False):
        """Named (script-addressed) references go to the world's persistent cell, the rest to the yard cell."""
        cell = self.world.persistent_cell if name else self.cell
        return self.ctx.place(cell, base, pos, rot, name=name, disabled=disabled)


def patch_static(ctx, set_name, name, rgb):
    """A 1 m patch panel with its own flat texture; also records its Remix material (roughness 1, metallic 0)."""
    key = "patch_" + slug(set_name + " " + name)
    if key in ctx.statics:
        return ctx.statics[key]
    tex = ctx.texture(key, dds_write.solid(64, 64, colors.codes(rgb)))
    form = ctx.static(key, [ctx.part(key, nif_write.panel(PATCH, PATCH), tex)], (PATCH, 2.0, PATCH), collision=False)
    lin = colors.code_linear(rgb)
    ctx.layout["patches"].append({"set": set_name, "name": name, "texture": tex, "hash": ctx.texture_hash(key),
                                  "linear": [round(c, 4) for c in lin], "srgb": list(colors.codes(rgb))})
    ctx.layout["materials"].append({"hash": ctx.texture_hash(key), "kind": "diffuse", "name": key,
                                    "linear": [round(c, 6) for c in lin], "roughness": 1.0, "metallic": 0.0})
    return form


def patch_wall(ctx, yard, center_x, wall_y, facing_north, patches, per_row=PATCHES_PER_ROW):
    """A wall of patches in rows of `per_row`, each patch with its label under it. `wall_y` is the wall's face
    plane."""
    place = yard.place
    rot = (0.0, 0.0, math.pi if facing_north else 0.0)
    out = 1.0 if facing_north else -1.0
    rows = math.ceil(len(patches) / per_row)
    top = m(0.5) + rows * ROW_PITCH
    for i, (set_name, name, rgb) in enumerate(patches):
        r, c = divmod(i, per_row)
        col = c - (per_row - 1) / 2
        x = center_x + (col if not facing_north else -col) * PATCH_PITCH
        z = top - r * ROW_PITCH - PATCH / 2
        place(patch_static(ctx, set_name, name, rgb), (x, wall_y + out * 1.0, z), rot)
        key = "patch_" + slug(set_name + " " + name)
        lab = ctx.label(key, colors.label_text(name, rgb), 1.0, 0.3)
        place(lab, (x, wall_y + out * 1.0, z - PATCH / 2 - LABEL_H / 2 - 2.0), rot)
    return top + m(0.5)


def sample_static(ctx, key, rgb, kind, **material):
    """A sphere with its own texture (so its Remix material is its own)."""
    tex = ctx.texture(key, dds_write.solid(16, 16, colors.codes(rgb)))
    gloss = 0.0
    if "roughness" in material and kind != "glass":
        # The gloss the wrapper turns back into this roughness (r = (2 / (g + 2))^(1/4)).
        r = max(material["roughness"], 0.05)
        gloss = max(2.0 / r ** 4 - 2.0, 0.0)
    form = ctx.static(key, [ctx.part(key, nif_write.sphere(SPHERE_R), tex, gloss=gloss)],
                      (2 * SPHERE_R, 2 * SPHERE_R, 2 * SPHERE_R))
    entry = {"hash": ctx.texture_hash(key), "kind": kind, "name": key, "albedo": [round(c, 4) for c in rgb]}
    entry.update(material)
    ctx.layout["materials"].append(entry)
    return form


def build(ctx):
    yard = Yard(ctx)
    layout = ctx.layout
    floor_codes = colors.codes((0.18,) * 3)
    tile = ctx.statics.get("floor_tile") or ctx.solid_box("floor_tile", (2048.0, 2048.0, 32.0), floor_codes)
    for x in (1024.0, 3072.0):
        for y in (1024.0, 3072.0):
            yard.place(tile, (x, y, -16.0))
    wall_codes = colors.codes((0.18,) * 3)

    patches = patch_sets()
    wall_len = PATCHES_PER_ROW * PATCH_PITCH + m(1)
    wall_h = m(0.5) + math.ceil(len(patches) / PATCHES_PER_ROW) * ROW_PITCH + m(0.5)
    wall = ctx.solid_box("yard_patch_wall", (wall_len, 40.0, wall_h), wall_codes)
    # Sunlit wall facing south: its south face at y = 3500.
    yard.place(wall, (2048.0, 3520.0, wall_h / 2))
    patch_wall(ctx, yard, 2048.0, 3500.0, False, patches)
    # The same set facing north (skylight only): the north face at y = 620.
    yard.place(wall, (2048.0, 600.0, wall_h / 2))
    patch_wall(ctx, yard, 2048.0, 620.0, True, patches)

    # Emissive wall facing north under a canopy: rows white, red, green, blue; columns 0 .. 12 EV.
    em_pitch = m(0.6)
    em_size = m(0.5)
    em_center_x = 3200.0
    em_wall_y = 1300.0
    em_w = EMISSIVE_STOPS * em_pitch + m(2.0)
    em_h = len(EMISSIVE_COLORS) * em_pitch + m(2.0)
    em_wall = ctx.solid_box("yard_emissive_wall", (em_w, 40.0, em_h), (20, 20, 20))
    yard.place(em_wall, (em_center_x, em_wall_y - 20.0, em_h / 2))
    canopy = ctx.solid_box("yard_canopy", (em_w + m(1), m(6), 20.0), wall_codes)
    yard.place(canopy, (em_center_x, em_wall_y + m(3), em_h + 10.0))
    black = dds_write.solid(16, 16, (0, 0, 0))
    for ri, (cname, crgb) in enumerate(EMISSIVE_COLORS):
        z = em_h - m(1.0) - ri * em_pitch - em_pitch / 2
        for stop in range(EMISSIVE_STOPS):
            key = f"emissive_{cname}_{stop:02d}"
            tex = ctx.texture(key, black)
            glow = ctx.texture(f"emissive_{cname}_g", dds_write.solid(16, 16, colors.codes(crgb)), tagged=False)
            # The game's own glow is 8-bit: the material emissive color steps by 2^(stop - 12).
            g = min(1.0, 2.0 ** (stop - (EMISSIVE_STOPS - 1)))
            form = ctx.static(key, [ctx.part(key, nif_write.panel(em_size, em_size), tex, glow=glow,
                                             emissive=(g, g, g))], (em_size, 2.0, em_size), collision=False)
            x = em_center_x - (stop - (EMISSIVE_STOPS - 1) / 2) * em_pitch
            yard.place(form, (x, em_wall_y + 1.0, z), (0.0, 0.0, math.pi))
            layout["materials"].append({"hash": ctx.texture_hash(key), "kind": "emissive", "name": key,
                                        "color": list(crgb), "stop": stop,
                                        "emissive_intensity": EMISSIVE_BASE * 2.0 ** stop})
        lab = ctx.label("emissive_row_" + cname, cname.upper(), 0.9, 0.3)
        yard.place(lab, (em_center_x + (EMISSIVE_STOPS / 2 + 0.6) * em_pitch, em_wall_y + 1.0, z),
                   (0.0, 0.0, math.pi))
    for stop in range(EMISSIVE_STOPS):
        x = em_center_x - (stop - (EMISSIVE_STOPS - 1) / 2) * em_pitch
        lab = ctx.label(f"emissive_stop_{stop:02d}", colors.stops_label(stop), 0.5, 0.2)
        yard.place(lab, (x, em_wall_y + 1.0, em_h - m(1.0) - len(EMISSIVE_COLORS) * em_pitch - m(0.15)),
                   (0.0, 0.0, math.pi))

    # Sample plinths in a row; each sphere's label on its plinth's south face.
    samples = []
    for r in ROUGHNESS_LADDER:
        samples.append((f"rough {r:.1f}", (0.5, 0.5, 0.5), "rough", {"roughness": r, "metallic": 0.0}))
    for mt in METAL_LADDER:
        samples.append((f"metal {mt:.2f}", (0.9, 0.9, 0.9), "metal", {"roughness": METAL_ROUGHNESS, "metallic": mt}))
    for name, rgb in COLORED_METALS:
        samples.append((name, rgb, "metal", {"roughness": METAL_ROUGHNESS, "metallic": 1.0}))
    for name, rgb in GLASS:
        samples.append((name, rgb, "glass", {"transmittance": list(rgb), "ior": 1.5}))
    samples.append(("gray 18%", (0.18, 0.18, 0.18), "rough", {"roughness": 1.0, "metallic": 0.0}))
    samples.append(("white 90%", (0.9, 0.9, 0.9), "rough", {"roughness": 1.0, "metallic": 0.0}))
    plinth_h = m(1.0)
    plinth = ctx.solid_box("yard_plinth", (m(0.6), m(0.6), plinth_h), wall_codes)
    pitch = m(1.4)
    x0 = 2048.0 - (len(samples) - 1) / 2 * pitch
    for i, (name, rgb, kind, mat) in enumerate(samples):
        key = "sample_" + slug(name)
        x = x0 + i * pitch
        y = 2600.0
        yard.place(plinth, (x, y, plinth_h / 2))
        yard.place(sample_static(ctx, key, rgb, kind, **mat), (x, y, plinth_h + SPHERE_R))
        lab = ctx.label(key, name.upper(), 0.6, 0.2)
        yard.place(lab, (x, y - m(0.3) - 1.0, plinth_h - m(0.15)))
    mirror_tex = ctx.texture("sample_mirror", dds_write.solid(16, 16, (230, 230, 230)))
    mirror = ctx.static("sample_mirror", [ctx.part("sample_mirror", nif_write.panel(m(1.5), m(1.5)), mirror_tex,
                                                   gloss=2000.0)], (m(1.5), 2.0, m(1.5)), collision=False)
    mirror_x = x0 + len(samples) * pitch + m(0.5)
    yard.place(ctx.solid_box("yard_mirror_back", (m(1.7), 20.0, m(2.6)), wall_codes), (mirror_x, 2610.0, m(1.3)))
    yard.place(mirror, (mirror_x, 2599.0, m(1.7)))
    layout["materials"].append({"hash": ctx.texture_hash("sample_mirror"), "kind": "metal", "name": "sample_mirror",
                                "albedo": [0.8, 0.8, 0.8], "roughness": 0.0, "metallic": 1.0})

    build_dark_room(ctx, yard, wall_codes)

    # Spawn marker, COC marker and pads near the yard's middle.
    heading = ctx.vanilla["XMarkerHeading"][0]
    spawn = (2048.0, 1900.0, 0.0)
    marker = yard.place(heading, spawn, name="YardMarker")
    layout["markers"]["Yard"] = {"ref": f"{marker & 0xFFFFFF:06X}", "pos": list(spawn)}
    yard.place(ctx.vanilla["COCMarkerHeading"][0], (2048.0, 1800.0, 0.0), name="YardCOC")
    for i, (key, text, action) in enumerate(YARD_PADS):
        add_pad(ctx, yard.world.persistent_cell, key, text, action,
                (2048.0 + (i - (len(YARD_PADS) - 1) / 2) * m(1.2), 1700.0, m(0.4)))


def build_dark_room(ctx, yard, wall_codes):
    """A closed room (x 300..1100, y 900..1700, 400 high) entered from the south through a corridor on its east
    side that turns west into the room: no direct line from the sky to the inside."""
    t = 30.0
    h = 500.0
    x0, x1, y0, y1 = 300.0, 1100.0, 900.0, 1700.0
    door_y0, door_y1 = 1550.0, 1650.0
    baffle_x = 1260.0
    corridor_y0, corridor_y1 = 1450.0, 1760.0

    def wall(name, cx, cy, sx, sy, sz, cz=None):
        form = ctx.solid_box(name, (sx, sy, sz), wall_codes)
        yard.place(form, (cx, cy, sz / 2 if cz is None else cz))

    wall("dark_wall_ns", (x0 + x1) / 2, y0 - t / 2, x1 - x0 + 2 * t, t, h)  # south
    wall("dark_wall_ns", (x0 + x1) / 2, y1 + t / 2, x1 - x0 + 2 * t, t, h)  # north
    wall("dark_wall_w", x0 - t / 2, (y0 + y1) / 2, t, y1 - y0, h)  # west
    wall("dark_wall_e_south", x1 + t / 2, (y0 + door_y0) / 2, t, door_y0 - y0, h)
    wall("dark_wall_e_north", x1 + t / 2, (door_y1 + y1) / 2, t, y1 - door_y1, h)
    wall("dark_roof", (x0 + baffle_x) / 2 + t / 2, (y0 + corridor_y1) / 2, baffle_x - x0 + 3 * t,
         corridor_y1 - y0 + 2 * t, t, h + t / 2)
    wall("dark_baffle", baffle_x + t / 2, (corridor_y0 + corridor_y1) / 2, t, corridor_y1 - corridor_y0, h)
    wall("dark_cap", (x1 + baffle_x) / 2 + t / 2, corridor_y1 + t / 2, baffle_x - x1 + t, t, h)

    # Inside: the gray ramp and the chart on the north wall's inner face (facing south).
    inner = [("gray", n, rgb) for n, rgb in colors.gray_ramp()] + \
            [("chart", n, rgb) for n, rgb, _ in colors.chart_24()]
    # The room is 800 units wide: ten 1 m patches per row fit.
    patch_wall(ctx, yard, (x0 + x1) / 2, y1, False, inner, per_row=10)

    # The light box: four lights under the roof, off at load, and their buttons on the west wall.
    for i, (name, rgb) in enumerate(LIGHT_BOX):
        light = ctx.ids.new("LIGH:LightBox" + name)
        ctx.writer.add(tes4.ligh(light, "NVRTXLightBox" + name, int(m(9)), rgb))
        ref = yard.place(light, (x0 + 150.0 + i * 170.0, (y0 + y1) / 2, h - 40.0), name="LightBox" + name,
                         disabled=True)
        ctx.layout["lights"].append({"key": "LightBox" + name, "ref": f"{ref & 0xFFFFFF:06X}", "color": list(rgb)})
        add_pad(ctx, yard.world.persistent_cell, "PadLight" + name, name.upper() + " LIGHT", "light:LightBox" + name,
                (x0 + m(0.6), y0 + 150.0 + i * m(1.2), m(1.2)))
