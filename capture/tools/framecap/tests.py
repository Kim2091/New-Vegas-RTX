#!/usr/bin/env python3
"""Tests the frame tools with the test program's scene, whose truth is known (src/testhost). No game and no graphics card needed.

    tests.py [--bridge FOLDER | --answers FOLDER] [--keep]

Records the scene through the proxy, replays the file, and compares: the program's own picture, the recorded one and the
replayed one must be the same. Then checks the measurements against the truth, and that broken input is refused.
--bridge: a folder with d3d9_remix.dll and .trex/NvRemixBridge.exe, to test through the Remix bridge as well.
"""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import check as check_tool  # noqa: E402
import framecap  # noqa: E402
import shader_probe  # noqa: E402
from shader_asm import Shader  # noqa: E402

BUILD = ROOT / "build/release"
FRAMES, RECORD_AT = 14, 5
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(("ok    " if ok else "FAIL  ") + name + (f": {detail}" if detail else ""), flush=True)


def run(exe, *args, timeout=300):
    r = subprocess.run([str(HERE / "offscreen.sh"), str(exe), *map(str, args)], capture_output=True, text=True, timeout=timeout)
    return r.returncode, r.stdout + r.stderr


def win(p):
    return "Z:" + str(p)


def put_bridge(host, bridge, name):
    (host / ".trex").mkdir()
    shutil.copy(bridge / "d3d9_remix.dll", host / name)
    shutil.copy(bridge / ".trex/NvRemixBridge.exe", host / ".trex")
    # Plain 64-bit DXVK takes the runtime's place, which has no Remix API.
    dxvk = Path(os.environ.get("FRAMECAP_DXVK64", Path.home() / ".local/share/Steam/steamapps/common/Proton - Experimental/files/lib/wine/dxvk/x86_64-windows/d3d9.dll"))
    shutil.copy(dxvk, host / ".trex/d3d9.dll")
    (host / ".trex/bridge.conf").write_text("exposeRemixApi = False\nsendCreateFunctionServerResponses = False\n")


def record(folder, bridge=None):
    host = folder / "host"
    host.mkdir(parents=True)
    (folder / "out").mkdir()
    shutil.copy(BUILD / "d3d9.dll", host)
    shutil.copy(BUILD / "framecap_testhost.exe", host)
    if bridge:
        put_bridge(host, bridge, "d3d9_remix.dll")
    rc, text = run(host / "framecap_testhost.exe", FRAMES, win(folder / "out"), "--record", RECORD_AT, 2)
    files = list(host.glob("*.framecap"))
    if rc or len(files) != 1:
        print(text)
        for log in host.glob("*.log"):
            print(log.read_text(errors="replace"))
        raise SystemExit("the test program did not run or made no recording")
    return files[0]


def direct3d_9ex(folder):
    """A game, or a mod that moves it to Direct3D 9Ex, makes and shows its device through other calls."""
    for option in ("--ex", "--ex-create-device"):
        host = folder / option.strip("-")
        host.mkdir(parents=True)
        shutil.copy(BUILD / "d3d9.dll", host)
        shutil.copy(BUILD / "framecap_testhost.exe", host)
        rc, text = run(host / "framecap_testhost.exe", option)
        files = list(host.glob("*.framecap"))
        draws = framecap.Recording(files[0]).draws if len(files) == 1 else []
        check(f"9Ex, {option}: the frame is recorded", rc == 0 and len(draws) == 1, f"{len(files)} files, {len(draws)} draws {text if rc else ''}")


# The runtime behind the bridge takes these uploads, so the bridge accepts the locks that Direct3D refuses. The last one
# follows Microsoft's documentation, not DXVK.
LENIENT = {"lock of a texture the processor cannot reach", "lock of a target that is not lockable", "FreePrivateData again"}


def answers(folder, bridge):
    """What stands between a game and Direct3D must answer the game's questions like Direct3D."""
    said = {}
    for label in ("system", "bridge"):
        host = folder / label
        host.mkdir(parents=True)
        shutil.copy(BUILD / "framecap_testhost.exe", host)
        if label == "bridge":
            put_bridge(host, bridge, "d3d9.dll")
        rc, text = run(host / "framecap_testhost.exe", "--answers")
        # The nth time a question is asked counts as a question of its own.
        said[label], asked = {}, {}
        for line in text.splitlines():
            if line.startswith("answer: "):
                question, answer = line[len("answer: "):].split(": ", 1)
                asked[question] = asked.get(question, 0) + 1
                said[label][question, asked[question]] = answer
        check(f"answers, {label}: the program runs to its end", rc == 0 and "done" in text, text[-600:] if rc else "")
    for (question, n), want in said["system"].items():
        got = said["bridge"].get((question, n), "nothing")
        if got != want and question in LENIENT:
            print(f"known answers: {question}: {want}, but behind the bridge {got}")
            continue
        check(f"answers: {question}", got == want, "" if got == want else f"{want}, but behind the bridge {got}")


def replay(file, out, *options):
    out.mkdir(exist_ok=True)
    rc, text = run(BUILD / "framecap_replay.exe", win(file), "--out", win(out), *options)
    return rc, text


def round_trip(folder, label, bridge=None):
    file = record(folder, bridge)
    rec = framecap.Recording(file)
    truth = json.loads((folder / "out/draws.json").read_text())
    check(f"{label}: every draw is in the file", len(rec.draws) == 2 * len(truth), f"{len(rec.draws)} of {2 * len(truth)}")
    half = [i for i, r in rec.resources.items() if int(r["width"][0]) == 32 and int(r["levels"][0]) == 2]
    check(f"{label}: a texture level nobody wrote is zeros, and noted", len(half) == 1 and rec.blob(rec.contents[half[0]][0]["blob"][0])[-1024:] == bytes(1024) and
          any("never written" in n for n in rec.notes))
    rc, text = replay(file, folder / "replay")
    check(f"{label}: replay runs", rc == 0 and "done" in text, "" if rc == 0 else text)
    check(f"{label}: replay names the texture it had no contents for", "could not read: 1 times" in text)
    check(f"{label}: nothing else was wrong", len([x for x in text.splitlines() if x.endswith("times")]) == 1, text if text.count("times") != 1 else "")
    # The proxy looks for the trigger every tenth frame.
    first = 10
    unreadable = (480, 240, 634, 356)
    for i in range(2):
        own = framecap.load_picture(folder / f"out/frame{first + i}.fcimage")
        r = rec.frames[i]
        s = rec.resources[int(r["resource"][0])]
        check(f"{label}: frame {i}: the screen is known as the back buffer", int(s["flags"][0]) == 1)
        recorded = framecap.decode(rec.blob(r["blob"][0]), int(s["width"][0]), int(s["height"][0]), int(s["format"][0]))
        most, share, box = framecap.difference(own, recorded)
        check(f"{label}: frame {i}: the recorded picture is the program's", most == 0, f"{most} {share:.4f} {box}")
        shown = framecap.load_picture(folder / f"replay/frame{i}.fcimage")
        x0, y0, x1, y1 = unreadable
        cell = framecap.difference(recorded[y0:y1, x0:x1], shown[y0:y1, x0:x1])
        check(f"{label}: frame {i}: the draw with the unreadable texture differs, and shows", cell[0] > 50, str(cell))
        a, b = recorded.copy(), shown.copy()
        a[y0:y1, x0:x1] = b[y0:y1, x0:x1] = 0
        most, share, box = framecap.difference(a, b)
        # Behind the bridge another build of DXVK drew the recorded picture: the last bit of a blend may round the other way.
        check(f"{label}: frame {i}: everything else is the same", most <= (1 if bridge else 0), f"{most} {share:.5f} {box}")
    return file, rec, truth


def measurements(file, rec, truth, folder):
    rc, text = replay(file, folder / "measured", "--measure")
    check("measuring does not change the picture", rc == 0 and all(
        (folder / f"measured/frame{i}.fcimage").read_bytes() == (folder / f"replay/frame{i}.fcimage").read_bytes() for i in range(2)))
    rows = [json.loads(x) for x in (folder / "measured/measure.jsonl").read_text().splitlines()]
    check("every draw is measured", [r["draw"] for r in rows] == list(range(len(rec.draws))))
    for t in truth:
        r = rows[t["draw"]]
        name = f"measured: {t['name']}"
        if t["name"] == "hidden":
            check(name, r["covered"] == 0)
            continue
        looks = sorted(r.get("looks", []), key=lambda x: -x[2])
        if t["sampler"] >= 0 and r["detail"] > 0.01:
            best = {(s, c) for s, c, v, _ in looks if v > 0.95}
            check(name, (t["sampler"], t["coordinate"]) in best and {s for s, _ in best} == {t["sampler"]}, str(looks[:3]))
        else:
            check(name, not [x for x in looks if x[2] > 0.8], str(looks[:3]))
        if "vertex_color" in r:
            check(name + ", vertex colour", (r["vertex_color"][0] > 0.005) == t["vertex_color"], str(r["vertex_color"]))
            check(name + ", vertex alpha", (r["vertex_alpha"][1] > 0.005) == t["vertex_alpha"], str(r["vertex_alpha"]))
    # A draw in the middle of the screen owns its pixels, unless a later opaque one covers them.
    target = int(rec.draws[1]["rt"][0])
    data = (folder / f"measured/owners_target{target}.fcowner").read_bytes()
    w, h = struct.unpack_from("<II", data, 8)
    owner = np.frombuffer(data, "<u4", offset=16).reshape(h, w)
    n = len(truth)
    check("the draw at a pixel is the one drawn there", owner[50, 50] == n + 1 and owner[50, 200] == n + 2 and owner[178, 400] == 0xFFFFFFFF, f"{owner[50, 50]} {owner[50, 200]} {owner[178, 400]}")


def owners_of_one_frame(file, truth, folder):
    """What a draw covered in the first frame must not count in the second, when it is not drawn there."""
    n = len(truth) + 1
    replay(file, folder / "one-gone", "--measure", "--skip", str(n))
    owner = framecap.load_owners(folder / "one-gone", int(framecap.Recording(file).frames[-1]["resource"][0]))
    check("the map of draws holds the last frame only", owner[50, 50] != 1 and (owner[owner != 0xFFFFFFFF] >= len(truth)).all(), f"draw {owner[50, 50]} where draw {n} is left out, lowest {owner.min()}")


def list_of(truth, first):
    """A draw list as the runtime writes it, with what is true of the test scene (draws from number first on)."""
    rows = []
    for t in truth:
        uv = t["coordinate"]
        rows.append({"n": t["draw"], "became": "path traced", "color": max(t["sampler"], 0), "normal": -1, "uv": uv if uv == "input" or "." in uv else
                     "TEXCOORD0.xy" if uv == "-" else uv + ".xy", "vertex_color": t["vertex_color"], "vertex_alpha": t["vertex_alpha"]})
    return {first + r["n"]: r for r in rows}


def draw_check(file, rec, truth, folder):
    """The checker must call a right list right, and name each planted mistake, and only that one."""
    names = framecap.Names()
    count = len(truth)
    # It judges the last frame, the second here.
    tool = check_tool.Check(rec, folder / "measured", names)
    index = {t["name"]: count + t["draw"] for t in truth}
    good = list_of(truth, count)
    into_screen = {n for n in good if int(rec.draws[n]["rt"][0]) == tool.target}

    def verdicts(taken):
        return {x["draw"]: x["verdicts"] for x in tool.run(taken)}
    base = verdicts(good)
    layers = index["two layers mixed by vertex colour"]
    check("checker: looks at every draw into the screen", set(base) == into_screen, f"{len(base)} of {len(into_screen)}")
    light = index["light map first, colour second with its own coordinate, 3.0"]
    false = {n: v for n, v in base.items() if n not in (layers, light) and set(v) & set(check_tool.WRONG)}
    check("checker: a right list raises no alarm", not false, str({truth[n - count]["name"]: v for n, v in false.items()}))
    check("checker: a light map that darkens the colour is said to be missing", base[light] == [check_tool.FACTOR], str(base[light]))
    check("checker: two mixed textures cannot be right with one", check_tool.LAYERS in base[layers], str(base[layers]))
    clear = [n for n, v in base.items() if v == [check_tool.FINE]]
    check("checker: it can tell for most draws", len(clear) >= 13, f"{len(clear)} of {len(base)}")

    planted = [("normal map first, colour second", {"color": 0}, check_tool.OTHER_TEXTURE), ("normal map first, colour second", {"color": -1}, check_tool.NO_TEXTURE),
               ("light map first, colour second with its own coordinate, 3.0", {"color": 0, "uv": "input"}, check_tool.OTHER_TEXTURE),
               ("light map first, colour second with its own coordinate, 3.0", {"uv": "input"}, check_tool.OTHER_UV),
               ("coordinate scaled and scrolled in the vertex shader", {"uv": "input"}, check_tool.OTHER_UV),
               ("coordinate in zw of another set, 3.0", {"uv": "TEXCOORD2.xy"}, check_tool.OTHER_UV), ("coordinate in zw of another set, 3.0", {"color": 5}, check_tool.NO_EFFECT),
               ("one texture times vertex colour, 1.1", {"vertex_color": False}, check_tool.NO_COLOUR), ("smoke faded by vertex alpha", {"vertex_alpha": False}, check_tool.OPACITY),
               ("smoke faded by vertex alpha", {"factor": "40ffffff"}, check_tool.OPACITY),
               ("three instances", {"became": "left out", "line": 7}, check_tool.NOT_TRACED)]
    for name, change, expected in planted:
        n = index[name]
        got = verdicts({**good, n: {**good[n], **change}})
        changed = {k for k in got if got[k] != base[k]}
        check(f"checker: {name}, with {change}", got[n][0] == expected and changed == {n}, f"{got[n]}, changed draws {sorted(changed)}")

    # The same through the files: a list written as the runtime does, with one draw more and one fewer than the recording.
    def write(rows, path, count=None):
        path.write_text("\n".join([json.dumps({"draw_list": 1, "frame": 60, "draws": len(rows) if count is None else count})] + [json.dumps(r) for r in rows]) + "\n")
    rows = []
    for t in truth:
        d = rec.draws[count + t["draw"]]
        rows.append({**good[count + t["draw"]], "type": int(d["prim_type"][0]), "prims": int(d["prim_count"][0]),
                     **{k: names.of(rec, d[k][0])[0] or "0" * 16 for k in ("vs", "ps")},
                     "color_texture": f"{int(d['texture'][good[count + t['draw']]['color']]) + 1000:016x}"})
    extra = {**rows[4], "prims": 9, "became": "raster", "cause": "UI"}
    shifted = [{**r, "n": i} for i, r in enumerate([extra] + rows[:9] + rows[10:])]
    path = folder / "draw-list.jsonl"
    write(shifted, path)
    paired, bad = check_tool.pair(rec, names, tool.draws, check_tool.load_list(path))
    check("checker: finds the draws of a list that is a little different", len(paired) == count - 1 and count + 9 not in paired and not bad and
          all(r["n"] == n - count + (1 if n - count < 9 else 0) for n, r in paired.items()), f"{len(paired)} of {count}, {bad} given up")
    # Draw 1 and draws 6 to 7 use textures that others use too: a hash that contradicts them cannot belong there.
    by_texture = {}
    for i, r in enumerate(rows):
        by_texture.setdefault(r["color_texture"], []).append(i)
    often = max(by_texture.values(), key=len)
    write([{**r, "color_texture": "00000000deadbeef"} if i == often[0] else r for i, r in enumerate(rows)], path)
    paired, bad = check_tool.pair(rec, names, tool.draws, check_tool.load_list(path))
    check("checker: gives up a pair whose texture contradicts the others", bad == 1 and len(often) >= 3 and count + often[0] not in paired, f"{bad} given up, draw {often[0]} of {often}")
    write(shifted, path)
    command = [sys.executable, str(HERE / "check.py"), str(file), str(folder / "measured"), str(path)]
    r = subprocess.run(command, capture_output=True, text=True)
    check("checker: runs from the command line", r.returncode == 0 and "Wrong on" in r.stdout, r.stdout[-200:] + r.stderr[-300:] if r.returncode else "")
    for name, change in (("cut short", lambda: write(shifted[:-2], path, len(shifted))), ("of another scene", lambda: write([{**x, "prims": x["prims"] + 1} for x in shifted], path)),
                         ("not a list", lambda: path.write_text("hello\n")), ("empty", lambda: path.write_text(""))):
        change()
        r = subprocess.run(command, capture_output=True, text=True)
        check(f"checker: refuses a list that is {name}", r.returncode == 2 and r.stderr.startswith("check.py:"), r.stderr.strip()[-160:])


def coordinate_tracing(rec, truth):
    """The shader text alone must name the coordinate each texture is read with, which the test scene knows."""
    wrong, checked = [], 0
    for t in truth:
        d = rec.draws[t["draw"]]
        if t["sampler"] < 0 or not int(d["ps"][0]):
            continue
        # The scene's vertex shaders hand an unchanged coordinate on as the first one.
        want = "TEXCOORD0" if t["coordinate"] == "input" else t["coordinate"]
        reads = Shader(rec.blob(d["ps"][0])).coordinates()
        checked += 1
        if reads.get(t["sampler"]) != (frozenset({want}), True):
            wrong.append((t["name"], reads))
    check("coordinates: named for each draw of the scene", not wrong and checked >= 16, f"{checked} draws, wrong: {wrong}")

    def ps(major, *ops):
        return struct.pack(f"<{1 + sum(map(len, ops)) + 1}I", 0xFFFF0000 | major << 8, *(x for o in ops for x in o), 0xFFFF)
    dcl_t0, dcl_t1, dcl_s0, dcl_s1 = (0x0200001F, 0x80000000, 0xB00F0000), (0x0200001F, 0x80000000, 0xB00F0001), (0x0200001F, 0x90000000, 0xA00F0800), (0x0200001F, 0x90000000, 0xA00F0801)
    # r0 = tex(s0, t0); r0 = r0 * c0 + t1.zwzw; r1 = tex(s1, r0): the second coordinate is made from the first texture and t1.zw.
    made = Shader(ps(2, dcl_t0, dcl_t1, dcl_s0, dcl_s1, (0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800), (0x04000004, 0x800F0000, 0x80E40000, 0xA0E40000, 0xB0EE0001),
                     (0x03000042, 0x800F0001, 0x80E40000, 0xA0E40801), (0x02000001, 0x800F0800, 0x80E40001))).coordinates()
    check("coordinates: followed through the shader's own maths", made == {0: (frozenset({"TEXCOORD0"}), True), 1: (frozenset({"TEXCOORD0", "TEXCOORD1.zw"}), False)}, str(made))


# Shaders the way games write them, and what the probe must say: colour textures, mixed, light shaping, tints, opacity.
PROBED = {
    "lit, tinted, fog mixed in at the end": ("""ps_2_0
def c0, -0.5, 1, 0, 2
dcl t0.xy
dcl t1.xyz
dcl v0
dcl v1
dcl_2d s0
dcl_2d s1
texld r0, t0, s0
texld r1, t0, s1
add r1.xyz, r1, c0.x
add r1.xyz, r1, r1
nrm r2.xyz, r1
dp3 r1.x, r2, t1
mul_sat r1.xyz, r1.x, c3
add_sat r1.xyz, r1, c1
mul r0.xyz, r0, v0
mul r2.w, r0.w, c1.w
mul r3.xyz, r1, r0
mad r0.xyz, r1, -r0, v1
mad r2.xyz, v1.w, r0, r3
mov oC0, r2
""", [0], [], [1], [("color", 0)], [("c", 1, "w"), ("s", 0, "w")]),
    "four paints by a weight map": ("""ps_2_0
def c0, 1, 0, 0, 0
dcl t0.xy
dcl t1.xy
dcl t2.xyz
dcl_2d s0
dcl_2d s1
dcl_2d s2
dcl_2d s3
texld r0, t1, s0
texld r1, t0, s1
texld r2, t0, s2
texld r3, t0, s3
mul r4.xyz, r1, r0.x
mad r4.xyz, r2, r0.y, r4
mad r4.xyz, r3, r0.z, r4
mul r4.xyz, r4, t2
mov r4.w, c0.x
mov oC0, r4
""", [1, 2, 3], [(1, 2), (1, 3), (2, 3)], [], [("texcoord", 2)], []),
    "a switch in a constant turns the vertex colour off": ("""ps_2_0
def c0, 0, 1, 0, 0
dcl t0.xy
dcl v0
dcl_2d s0
texld r0, t0, s0
mul r1.xyz, r0, v0
cmp r0.xyz, -c5.x, r0, r1
mul r0.w, v0.w, c5.y
mov oC0, r0
""", [0], [], [], None, [("c", 5, "y"), ("color", 0, "w")]),
    "a black texture means another one is used": ("""ps_2_0
def c0, 1, 0, 0, 0
dcl t0.xy
dcl t1.xy
dcl v0
dcl_2d s0
dcl_2d s1
texld r0, t0, s0
texld r1, t1, s1
dp3 r2.x, r0, c0.x
mul r2.x, r2.x, r2.x
cmp r0, -r2.x, r1, r0
mul r0, r0, v0
mov oC0, r0
""", [0], [], [], [("color", 0)], [("s", 0, "w"), ("color", 0, "w")]),
    "a tone curve at the end": ("""ps_3_0
def c0, 0.333, 1, 2, -1
dcl_texcoord0 v0.xy
dcl_color0 v1
dcl_2d s0
dcl_2d s1
texld r0, v0, s0
texld r1, v0, s1
mul r0.xyz, r0, v1
mad r0.xyz, r0, c1, r1
dp3 r1.w, r0, c0.x
exp r0.w, -r1.w
add r0.w, r0.w, c0.y
rcp r0.w, r0.w
mad r0.w, c0.z, r0.w, c0.w
rcp r1.w, r1.w
mul r0.w, r0.w, r1.w
mul oC0.xyz, r0, r0.w
mov oC0.w, c0.y
""", [0, 1], [(0, 1)], [], [], []),
    "gamma undone and put back": ("""ps_3_0
def c0, 2.2, 0.45454545, 1, 0
dcl_texcoord0 v0.xy
dcl_color0 v1
dcl_2d s0
texld r0, v0, s0
pow r1.x, r0.x, c0.x
pow r1.y, r0.y, c0.x
pow r1.z, r0.z, c0.x
mul r1.xyz, r1, v1
pow r0.x, r1.x, c0.y
pow r0.y, r1.y, c0.y
pow r0.z, r1.z, c0.y
mov oC0.xyz, r0
mov oC0.w, c0.z
""", [0], [], [], None, []),
    "only a normal map, coloured light and a tone curve": ("""ps_3_0
def c0, 0.333, 1, 2, -1
dcl_texcoord0 v0.xy
dcl_texcoord1 v1.xyz
dcl_2d s0
texld r0, v0, s0
mad r0.xyz, r0, c0.z, c0.w
nrm r1.xyz, r0
dp3_sat r0.w, r1, v1
mul r0.xyz, r0.w, c1
dp3 r1.w, r0, c0.x
add r1.w, r1.w, c0.y
rcp r1.w, r1.w
mul oC0.xyz, r0, r1.w
mov oC0.w, c0.y
""", [], [], [0], None, []),
    "glow added on top, in a branch": ("""ps_3_0
def c0, 0.0, 1, 0, 0
dcl_texcoord0 v0.xy
dcl_color0 v1
dcl_2d s0
dcl_2d s1
texld r0, v0, s0
mul r0, r0, v1
if_lt c0.x, c0.y
texldl r1, v0.xyyy, s1
add r0.xyz, r0, r1
else
mov r0, c0.x
endif
mov oC0, r0
""", [0, 1], [(0, 1)], [], [], [("s", 0, "w"), ("color", 0, "w")])}


def probing(rec, truth, folder):
    """The probe must find from shader and constants alone what is true of the scene, and of some shaders written for it."""
    wrong, checked = [], 0
    for t in truth:
        if t["sampler"] < 0 or not int(rec.draws[t["draw"]]["ps"][0]):
            continue
        a = shader_probe.probe_draw(rec, t["draw"]).answer()
        checked += 1
        by_alpha = ("color", 0, "w") in a["opacity"]
        # A shader can read a vertex colour that is white in this draw, so only what matters in the scene must be there.
        if t["sampler"] not in a["colour"] or t["vertex_color"] and ("color", 0) not in a["tints"] or t["vertex_alpha"] and not by_alpha:
            wrong.append((t["name"], a))
    check("probe: right for each draw of the scene", not wrong and checked >= 15, f"{checked} draws, wrong: {wrong}")
    n = next(t["draw"] for t in truth if t["name"] == "two layers mixed by vertex colour")
    a = shader_probe.probe_draw(rec, n).answer()
    check("probe: two mixed layers and what mixes them", a["mixed"] == [(0, 1)] and ("color", 0, "x") in a["weights"][0], str(a))
    n = next(t["draw"] for t in truth if t["name"] == "normal map first, colour second")
    a = shader_probe.probe_draw(rec, n).answer()
    check("probe: tells the normal map from the colour", a["shape"] == [0] and a["colour"] == [1], str(a))

    work = folder / "probed"
    work.mkdir(exist_ok=True)
    for i, x in enumerate(PROBED.values()):
        (work / f"{i}.asm").write_text(x[0])
    run(BUILD / "framecap_testhost.exe", "--assemble", win(work), len(PROBED))
    for i, (name, (_, colour, mixed, shape, tints, opacity)) in enumerate(PROBED.items()):
        a = shader_probe.Probe(Shader((work / f"{i}.bin").read_bytes())).answer()
        ok = all(want is None or sorted(got) == sorted(want) for got, want in ((a["colour"], colour), (a["mixed"], mixed), (a["shape"], shape), (a["tints"], tints), (a["opacity"], opacity)))
        check(f"probe: {name}", ok, str(a))
        if name.startswith("four paints"):
            check("probe: the channel of the weight map for each paint", a["masks"] == [0] and [a["weights"].get(s) for s in (1, 2, 3)] == [[("s", 0, c)] for c in "xyz"], str(a["weights"]))
        if name.startswith("glow added"):
            check("probe: a tint of one of two textures", a["own_tints"] == {0: [("color", 0)], 1: []}, str(a["own_tints"]))
        if name.startswith("a switch"):
            answers = []
            for value in (0.0, 1.0):
                c = np.full((224, 4), 0.5)
                c[5, 0] = value
                answers.append(shader_probe.Probe(Shader((work / f"{i}.bin").read_bytes()), c).answer()["tints"])
            check("probe: follows the constant's real value", answers == [[], [("color", 0)]], str(answers))
    # Against answers of the runtime's analysis: right ones, wrong ones and none.
    first, second = (Shader((work / f"{i}.bin").read_bytes()) for i in (0, 1))
    a, b = shader_probe.Probe(first).answer(), shader_probe.Probe(second).answer()
    names = shader_probe.input_names(first)
    red, other = next(1 << n for n, x in names.items() if x == ("color", 0)), next(1 << n for n, x in names.items() if x[0] == "texcoord")
    found = {"sampler": 0, "constant": -1, "vertex_color": True}

    def verdicts(answer=a, tint=red, **row):
        row = {"roles": {"normal": 2, "color": 1}, "base": None, "lit": found, "vertex_use": {"evaluated": True, "color": tint, "alpha": 0}, **row}
        return [v for _, v, _ in shader_probe.compare(answer, row, names)]
    got = [verdicts(), verdicts(lit=None), verdicts(roles={"normal": 0, "color": 1}), verdicts(roles={"normal": 1, "color": 1}), verdicts(lit={**found, "sampler": 1}),
           verdicts(tint=0), verdicts(tint=other), verdicts(tint=red | other), verdicts(b, tint=0, roles=None)]
    want = [["right"] * 3, ["right", "no answer", "right"], ["no answer", "right", "right"], ["wrong", "no answer", "right", "right"], ["right", "wrong", "right"],
            ["right", "right", "no answer"], ["right", "right", "wrong"], ["right", "right", "wrong"], ["wrong", "no answer"]]
    check("probe: judges the runtime's analysis", got == want, str([(g, w) for g, w in zip(got, want) if g != w]))
    check("probe: notices when the runtime runs a shader to another result", shader_probe.same_result(first, {"runs": None}) is None and shader_probe.same_result(first, {"runs": [0.1, 0.2, 0.3, 0.4]}) is False)
    (work / "broken.pso").write_bytes((work / "0.bin").read_bytes()[:-8])
    (work / "not-a-shader.pso").write_bytes(b"\0\0\xff\xffhello!!!")
    tool = str(HERE / "shader_probe.py")
    for args, want in (([str(work / "0.bin")], 0), ([str(work / "broken.pso")], 1), ([str(work / "not-a-shader.pso")], 1), ([str(folder / "none.pso")], 2), ([str(work), "no such name"], 2)):
        r = subprocess.run([sys.executable, tool, *args], capture_output=True, text=True)
        check(f"probe: command line with {Path(args[0]).name} {args[1:]}", r.returncode == want and "Traceback" not in r.stderr, f"{r.returncode} {r.stdout[-200:]} {r.stderr[-300:]}" if r.returncode != want else "")


def judging():
    """The rules on made up measurements, where the scene has no draw for them."""
    class Scene:
        resources = {i: {"kind": [1]} for i in range(1, 9)}
        draws = [{"texture": [1, 2, 3, 4] + [0] * 12}]
    took = {"became": "path traced", "color": 0, "normal": -1, "uv": "TEXCOORD0.xy", "vertex_color": False, "vertex_alpha": False}

    def sampler(average, white, carries):
        return {"average": [average, 0], "white": [white, 0], "carries": carries}

    def verdicts(samplers, looks, together=0.0, reads=None, normals=(), **taken):
        row = {"covered": 9000, "detail": 0.1, "samplers": {str(i): x for i, x in enumerate(samplers)}, "looks": [[*x, 0.5] if len(x) == 3 else x for x in looks],
               "together": together, "mean": [0.3, 0.3, 0.3, 0.5], "alpha_without_vertex": 0.5}
        return check_tool.judge(check_tool.Truth(Scene, 0, row, lambda t, n, s: t in normals, reads), {**took, **taken}, True)[0]
    base = sampler(0.05, 0.3, 1.0)
    look = [[0, "TEXCOORD0", 0.9]]
    cases = [("one texture", verdicts([base], look), [check_tool.FINE]),
             ("two that share the light are a mix", verdicts([sampler(0.03, 0.2, 0.5), sampler(0.03, 0.2, 0.4)], look + [[1, "TEXCOORD0", 0.5]], 0.95), [check_tool.LAYERS]),
             ("ground baked from both is right", verdicts([sampler(0.03, 0.2, 0.5), sampler(0.03, 0.2, 0.4)], look + [[1, "TEXCOORD0", 0.5]], 0.95, ground_paints=[0, 1]), [check_tool.FINE]),
             ("ground baked from one of them is not", verdicts([sampler(0.03, 0.2, 0.5), sampler(0.03, 0.2, 0.4)], look + [[1, "TEXCOORD0", 0.5]], 0.95, ground_paints=[0]), [check_tool.GROUND]),
             ("two that multiply are not", verdicts([base, sampler(0.05, 0.1, 1.0)], look + [[1, "TEXCOORD0", 0.5]], 1.0), [check_tool.FACTOR]),
             ("a second one that hardly changes anything is no fault", verdicts([base, sampler(0.005, 0.1, 1.0)], look, 1.0), [check_tool.FINE]),
             ("a glow of a few percent is no mix", verdicts([sampler(0.05, 0.3, 0.95), sampler(0.01, 0.1, 0.05)], look, 1.0), [check_tool.FINE]),
             ("a coordinate the shader never uses fits by chance", verdicts([base], [[0, "TEXCOORD0", 0.3], [0, "TEXCOORD3", 0.6]], reads={0: (frozenset({"TEXCOORD0"}), True)}), [check_tool.FINE]),
             ("the same, when the shader does use it", verdicts([base], [[0, "TEXCOORD0", 0.3], [0, "TEXCOORD3", 0.6]], reads={0: (frozenset({"TEXCOORD0", "TEXCOORD3"}), False)}), [check_tool.OTHER_UV]),
             ("another one shows", verdicts([sampler(0.01, 0.1, 0.6), base], [[0, "TEXCOORD0", 0.2], [1, "TEXCOORD0", 0.9]], 1.0), [check_tool.OTHER_TEXTURE]),
             ("faint noise on it shows better than its own soft detail", verdicts([sampler(0.03, 0.3, 1.0), sampler(0.01, 0.1, 1.0)], [[0, "TEXCOORD0", 0.2], [1, "TEXCOORD0", 0.5]], 1.0), [check_tool.UNCLEAR]),
             ("twice as opaque", verdicts([base], [[0, "TEXCOORD0", 0.9, 1.0]], factor="ffffffff"), [check_tool.OPACITY]),
             ("the opacity taken as a factor", verdicts([base], [[0, "TEXCOORD0", 0.9, 1.0]], factor="80ffffff"), [check_tool.FINE]),
             ("nothing to follow", verdicts([base], [[0, "TEXCOORD0", 0.05]]), [check_tool.UNCLEAR]),
             ("normal map left out", verdicts([base, sampler(0.04, 0.2, 0.3)], look, normals=(2,)), [check_tool.NO_NORMAL]),
             ("normal map taken", verdicts([base, sampler(0.04, 0.2, 0.3)], look, normals=(2,), normal=1), [check_tool.FINE])]
    wrong = [(name, got, want) for name, got, want in cases if got != want]
    check("checker: the rules, one case each", not wrong, str(wrong))


def choosing_the_target():
    """The scene's target is as big as the finished picture, whatever else is drawn into more often."""
    def of(shown, sizes, draws):
        class Scene:
            resources = {i: {"width": [w], "height": [h]} for i, (w, h) in sizes.items()}
            frames = [{"resource": [shown]}]
        Scene.draws = [{"rt": [t]} for t in draws]
        return check_tool.main_target(Scene, range(len(draws)))
    sizes = {1: (1920, 1080), 2: (2048, 2048), 3: (1920, 1080), 4: (1024, 512)}
    got = [of(1, sizes, [2] * 9 + [1] * 5), of(1, sizes, [2] * 3 + [1] * 5), of(1, sizes, [3] * 9 + [1]), of(1, sizes, [4] * 3 + [2] * 2)]
    check("checker: looks at the scene, not at a bigger shadow map", got == [(1, 2), (1, None), (3, None), (4, None)], str(got))


def normal_maps():
    """Normal maps are told by their texels, since a mod can bind them to any sampler."""
    r = np.random.default_rng(0)

    def of(x, y, scale=1.0):
        z = np.sqrt(np.clip(1 - x * x - y * y, 0, 1))
        return ((np.stack([x, y, z], -1) * scale).clip(-1, 1) * 127.5 + 127.5).astype(np.uint8)
    small, wide = r.normal(0, 0.1, (2, 64, 64)), r.normal(0, 0.35, (2, 64, 64)).clip(-0.7, 0.7)
    yes = {"flat": of(small[0], small[1]), "rough": of(wide[0], wide[1]), "leaning": of(wide[0] * 0.7 - 0.25, wide[1] * 0.7), "too steep to be unit vectors": of(wide[0], wide[1], 1.25)}
    wrong = [k for k, v in yes.items() if not check_tool.is_normal_map(v)]
    check("checker: knows a normal map", not wrong, str(wrong))
    colours = {"sky blue": (110, 150, 235), "deep sky": (90, 140, 245), "pale blue": (170, 190, 230), "lavender": (150, 140, 230), "white": (250, 250, 255), "grey": (128, 128, 128), "blue cloth": (60, 70, 180), "sand": (200, 170, 120)}
    wrong = [k for k, c in colours.items() if check_tool.is_normal_map((np.array(c) + r.normal(0, 12, (64, 64, 3))).clip(0, 255).astype(np.uint8))]
    check("checker: does not take a colour texture for one", not wrong, str(wrong))

    def packed(x, y):
        return ((np.stack([y, y, y, x], -1)).clip(-1, 1) * 127.5 + 127.5).astype(np.uint8)
    got = [check_tool.may_be_packed_normal_map(v) for v in (packed(*small), packed(*wide), yes["rough"][..., [0, 1, 2, 2]], packed(np.ones((64, 64)), small[0]), packed(small[0], small[1] + 0.7))]
    check("checker: knows one with its two components in a grey picture and its alpha", got == [True, True, False, False, False], str(got))


def reproduction(file, rec, truth, folder):
    """framecap.py reproduced must name what a replay leaves out or shows wrong, and stay quiet about noise."""
    names, count = framecap.Names(), len(truth)
    index = {t["name"]: count + t["draw"] for t in truth}

    def judge(replayed):
        text = []
        bad = framecap.reproduced(rec, names, replayed, folder / "measured", out=text.append)
        return {x if isinstance(x, int) else x[0] for x in bad}, "\n".join(text)
    base, text = judge(folder / "replay")
    owner, _, _ = framecap.scene_owners(rec, folder / "measured", int(rec.frames[-1]["resource"][0]))
    unreadable = int(owner[300, 560])
    check("reproduced: names the draw whose texture is not in the recording, and no other", base == {unreadable}, f"{sorted(base)}, expected {unreadable}\n{text}")

    data = (folder / "replay/frame1.fcimage").read_bytes()
    w, h, _ = struct.unpack_from("<III", data, 8)
    px = np.frombuffer(data, np.uint8, offset=20).reshape(h, w, 4)

    def with_picture(change):
        out = folder / "changed"
        out.mkdir(exist_ok=True)
        (out / "frame1.fcimage").write_bytes(data[:20] + np.clip(change(px.astype(int)), 0, 255).astype(np.uint8).tobytes())
        return judge(out)
    noise = np.random.default_rng(1).integers(-40, 41, px.shape)
    got, text = with_picture(lambda p: p + noise)
    check("reproduced: single pixels that differ by up to 40 steps are no alarm", got == base, f"{sorted(got)}\n{text}" if got != base else "")
    got, text = with_picture(lambda p: p + 5)
    check("reproduced: 5 steps brighter is no alarm", got == base, f"{sorted(got)}\n{text}" if got != base else "")
    checked = caught = 0
    # Any draw that shows on a good part of the picture can be the one a replay gets wrong.
    showing = [n for n in range(count, 2 * count) if (owner == n).sum() > 2000 and n != unreadable]
    for n in showing:
        replay(file, folder / "skipped", "--skip", str(n))
        got, text = judge(folder / "skipped")
        gone = np.abs(framecap.load_picture(folder / "skipped/frame1.fcimage").astype(int) - framecap.load_picture(folder / "replay/frame1.fcimage"))[owner == n].mean()
        checked += 1
        caught += got == base | {n}
        if got != base | {n}:
            print(f"      without draw {n} ({truth[n - count]['name']}), which changes its pixels by {gone:.1f}: {sorted(got)}")
    check("reproduced: a draw that is left out is named, and no other", caught == checked and checked >= 5, f"{caught} of {checked}")
    n = index["smoke faded by vertex alpha"]
    replay(file, folder / "skipped", "--skip", str(n))
    got, text = judge(folder / "skipped")
    check("reproduced: a blended draw that is left out leaves a patch it is over", any("patch of" in x and "0 blended draws" not in x for x in text.splitlines()), text)

    # The scene target behind a copy to the screen.
    class Copied:
        resources = {i: {"width": [64], "height": [32], "usage": [1]} for i in (1, 2, 3)}
        draws = [{"ps": [0], "texture": [0] * 8}, {"ps": [0], "texture": [2] + [0] * 7}, {"ps": [0], "texture": [2, 3] + [0] * 6}]
    (folder / "copied").mkdir()
    for t, n in ((1, 1), (2, 0), (3, 0)):
        own = np.full((32, 64), n, "<u4")
        own[:, :32] = 0 if t != 1 else 1
        (folder / f"copied/owners_target{t}.fcowner").write_bytes(b"FCOWNER1" + struct.pack("<II", 64, 32) + own.tobytes())
    _, target, copies = framecap.scene_owners(Copied, folder / "copied", 1)
    check("reproduced: follows the copy to the target the scene is in", (target, copies) == (2, [1]), f"{target} {copies}")
    (folder / "copied/owners_target1.fcowner").write_bytes(b"FCOWNER1" + struct.pack("<II", 64, 32) + np.full((32, 64), 2, "<u4").tobytes())
    _, target, copies = framecap.scene_owners(Copied, folder / "copied", 1)
    check("reproduced: does not guess between two sources", (target, copies) == (1, []), f"{target} {copies}")


def broken_input(file, rec, folder):
    data = bytearray(file.read_bytes())
    head = 16 + struct.unpack_from("<I", data, 12)[0]
    cases = {"cut short": bytes(data[:-3000]), "not a recording": b"x" * 5000, "another version": bytes(data[:8]) + b"\x09" + bytes(data[9:]),
             "another record layout": bytes(data[:40]) + bytes([data[40] ^ 1]) + bytes(data[41:]), "a chunk removed": None, "empty": b""}
    size = struct.unpack_from("<I", data, head + 4)[0]
    second = head + 8 + size
    size2 = struct.unpack_from("<I", data, second + 4)[0]
    cases["a chunk removed"] = bytes(data[:second]) + bytes(data[second + 8 + size2:])
    for name, d in cases.items():
        p = folder / "broken.framecap"
        p.write_bytes(d)
        try:
            framecap.Recording(p)
            refused = False
        except (framecap.RecordingError, ValueError, KeyError, struct.error) as e:
            refused = True
        # The reader takes the layout from the file, so a changed layout is only the replayer's business.
        if name != "another record layout":
            check(f"reader refuses a file that is {name}", refused)
        rc, text = replay(p, folder / "broken")
        check(f"replayer refuses a file that is {name}", rc == 1 and "framecap_replay:" in text, text.strip().splitlines()[-1] if text.strip() else "")


def wrong_replays_show(file, rec, folder):
    """Mistakes a replay could make must be visible in the comparison."""
    good = framecap.load_picture(folder / "replay/frame1.fcimage")
    n = len(rec.draws) // 2
    replay(file, folder / "skipped", "--skip", str(n + 3))
    most, share, box = framecap.difference(good, framecap.load_picture(folder / "skipped/frame1.fcimage"))
    check("a draw left out is seen, where it was", most > 50 and box is not None and box[0] >= 320 and box[2] <= 474 and box[3] <= 116, str(box))
    # Another shader for the third draw: the plain texture in place of the lit one.
    shaders = folder / "shaders"
    shaders.mkdir()
    lit, plain = int(rec.draws[2]["ps"][0]), int(rec.draws[3]["ps"][0])
    (shaders / f"{lit}.shader").write_bytes(rec.blob(plain))
    replay(file, folder / "swapped", "--shaders", win(shaders))
    most, share, box = framecap.difference(good, framecap.load_picture(folder / "swapped/frame1.fcimage"))
    check("a replaced shader is used, and only there", most > 50 and box[0] >= 160 and box[2] <= 314, str(box))


def disassembly(rec, folder, extra):
    """The text of every shader must assemble to the same instructions again."""
    def parts(code):
        # The assembler puts declarations before constants, and Wine's knows no _pp on a declaration.
        ops = [(o, tuple(p) if o != 31 else (p[0], p[1] & ~0xF00000)) for o, _, p in Shader(code).ops]
        return sorted(x for x in ops if x[0] in (31, 47, 48, 81)), [x for x in ops if x[0] not in (31, 47, 48, 81)]
    codes = [rec.blob(i) for i, k in enumerate(rec.kinds) if k in (4, 5)]
    codes += extra
    work = folder / "asm"
    work.mkdir()
    for i, c in enumerate(codes):
        (work / f"{i}.asm").write_text(re.sub(r"(?m)^(dcl\w*?)_(pp|centroid)\b", r"\1", Shader(c).text(names=False)) + "\n")
    rc, text = run(BUILD / "framecap_testhost.exe", "--assemble", win(work), len(codes))
    same, bad, refused = 0, [], 0
    for i, c in enumerate(codes):
        out = work / f"{i}.bin"
        if not out.exists() and ("dcl vFace" in Shader(c).text() or "ps_2_x" in Shader(c).text() and "sincos" in Shader(c).text()):
            refused += 1      # Wine's assembler knows neither this declaration nor the two constants of a 2.x sincos
        elif out.exists() and parts(out.read_bytes()) == parts(c):
            same += 1
        else:
            bad.append(i)
    check("shader text assembles to the same instructions", not bad and refused < 5, f"{same} of {len(codes)}, {refused} that Wine cannot assemble" + (f", wrong: {len(bad)}, {bad[:10]}" if bad else ""))
    return bad


def command_line(file, folder):
    """Mistyped commands get an answer, not a Python error."""
    measured = str(folder / "measured")
    cases = [(["at", measured, "360", "300"], 0), (["at", measured, "360 300"], 2), (["at", measured, "360", "x"], 2), (["at", measured, "99999", "1"], 1), (["at", str(folder / "none"), "1", "1"], 1),
             (["show", str(file)], 2), (["show", str(file), "99999"], 1), (["show", str(file), "3"], 0), (["info", str(folder / "none")], 1), (["compare", str(file)], 2)]
    wrong = []
    for args, want in cases:
        r = subprocess.run([sys.executable, str(HERE / "framecap.py"), *args], capture_output=True, text=True)
        if r.returncode != want or "Traceback" in r.stderr or want and not r.stderr.strip():
            wrong.append((args, r.returncode, r.stderr[-200:]))
    check("command line: wrong arguments are explained", not wrong, str(wrong))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--bridge", type=Path)
    p.add_argument("--answers", type=Path, metavar="FOLDER", help="only compare the answers of the bridge in this folder with Direct3D's")
    p.add_argument("--shaders", type=Path, help="a game's shader folder, to test the disassembly on")
    p.add_argument("--keep", action="store_true", help="keep the test's files")
    a = p.parse_args()
    (ROOT / "build/offscreen").mkdir(parents=True, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix="tests-", dir=ROOT / "build/offscreen"))
    try:
        if a.answers:
            answers(folder / "answers", a.answers)
            print(f"{sum(results)} of {len(results)} checks passed")
            return 0 if all(results) else 1
        file, rec, truth = round_trip(folder / "system", "system d3d9")
        measurements(file, rec, truth, folder / "system")
        owners_of_one_frame(file, truth, folder / "system")
        draw_check(file, rec, truth, folder / "system")
        coordinate_tracing(rec, truth)
        probing(rec, truth, folder / "system")
        judging()
        command_line(file, folder / "system")
        reproduction(file, rec, truth, folder / "system")
        wrong_replays_show(file, rec, folder / "system")
        broken_input(file, rec, folder / "system")
        choosing_the_target()
        normal_maps()
        direct3d_9ex(folder / "ex")
        extra = []
        if a.shaders:
            sys.path.insert(0, str(HERE.parent / "fnv"))
            from shader_census import read_package
            for sdp in sorted(a.shaders.glob("*.sdp")):
                extra += [c for _, c in read_package(sdp)]
            extra = list({c: 0 for c in extra})
        disassembly(rec, folder / "system", extra)
        if a.bridge:
            answers(folder / "answers", a.bridge)
            file, rec, truth = round_trip(folder / "bridge", "bridge", a.bridge)
    finally:
        if a.keep:
            print(f"files: {folder}")
        else:
            shutil.rmtree(folder)
    print(f"{sum(results)} of {len(results)} checks passed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
