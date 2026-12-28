#!/usr/bin/env python3
"""Compares what Remix takes for each draw of a recorded frame with what the draw's picture really comes from.

    check.py RECORDING MEASURED LIST|--assume first [options]

RECORDING  a .framecap file of the frame
MEASURED   the folder framecap_replay --measure wrote for it
LIST       draw-list.jsonl, which the Remix Plus runtime writes with rtx.worldSpaceCapture.drawListIntervalFrames
--assume first   no list: every draw takes sampler 0 with the vertex buffer's own coordinate and no vertex colour, which is
                 what the runtime does without its material analysis

It says which share of the screen shows something else than what Remix was given, by cause, and names the draws.
    --names FOLDER   the game's shader folder, to print shader names
    --target T       which render target (default: of those as big as the finished picture, the one with the most draws)
    --top N          draws listed per cause (default 5)
    --draw N         everything the check knows about one draw
    --json FILE      also write every verdict
    --limit P        exit code 1 when more than P percent of the screen is wrong
"""
import argparse
import collections
import difflib
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import framecap  # noqa: E402
import shader_probe  # noqa: E402
from shader_asm import Shader  # noqa: E402

# The verdicts. "wrong" ones count against --limit; the others are for reading. A draw can have several wrong ones.
FINE, UNCLEAR, NOT_TRACED = "as in the picture", "cannot tell", "not path traced"
NO_TEXTURE, NO_EFFECT, OTHER_TEXTURE, OTHER_UV = ("no texture taken, but the picture shows one", "the texture taken does not reach the picture",
                                                  "another texture shows", "the right texture, at another coordinate")
LAYERS, FACTOR = "a mix of textures, only one is taken", "a second texture darkens or tints it, not taken"
NO_NORMAL, NO_COLOUR, OPACITY = "normal map not taken", "vertex colour not taken", "more or less see-through than in the picture"
GROUND = "baked ground lacks one of its textures"
WRONG = [NO_TEXTURE, NO_EFFECT, OTHER_TEXTURE, OTHER_UV, LAYERS, GROUND, FACTOR, NO_NORMAL, NO_COLOUR, OPACITY]

SEEN = 0.35        # a texture's detail follows the picture's this well: it shows (correlation)
FAINT = 0.1        # it follows a little: other things hide most of it
CLOSER = 0.15      # another texture or coordinate must follow it by this much better before it counts as the real one
SHARE = 0.1        # this much of the light comes from textures that were not taken: a mix
DETAIL = 0.01      # less fine detail than this in the picture, and nothing can be followed
EFFECT = 0.004     # one step of 255: a change below it is not seen
TINT = 0.02        # five steps of 255


IGNORE_ALPHA = 1 << 8      # InstanceCategories::IgnoreAlphaChannel


class CheckError(Exception):
    pass


def is_normal_map(px):
    """From the texels alone: vectors that point up on average. If they are all one long they may lean to a side; if they
    are steeper than that or badly scaled, most of them must point straight up."""
    n = px[..., :3].astype("f4") / 127.5 - 1
    n = n.reshape(-1, 3)[:: max(1, n.size // 3 // 20000)]
    length = np.sqrt((n * n).sum(1))
    middle, usual = float(np.median(length)), np.abs(np.median(n, 0)[:2]).max()
    if n[:, 2].mean() <= 0.55 or not 0.92 < middle < 1.35:
        return False
    return bool(usual < 0.15 or length.std() < 0.1 and n.std(0)[:2].max() > 0.12 and 0.96 < middle < 1.06 and np.abs(n.mean(0)[:2]).max() < 0.4)


def may_be_packed_normal_map(px):
    """Two components of a normal map, one in the alpha and one in a grey picture, as many games store them. A grey picture that is half
    see-through everywhere looks the same, so what the shader does with it must decide."""
    a = px.reshape(-1, 4)[:: max(1, px.size // 4 // 20000)].astype("f4") / 127.5 - 1
    grey, x, y = np.abs(a[:, :3] - a[:, 1:2]).max(1), a[:, 3], a[:, 1]
    return bool(np.percentile(grey, 90) < 0.05 and abs(np.median(x)) < 0.06 and abs(np.median(y)) < 0.4 and np.percentile(np.hypot(x, y), 98) < 1.07)


def load_list(path):
    lines = Path(path).read_text().splitlines()
    try:
        rows = [json.loads(x) for x in lines]
    except ValueError as e:
        raise CheckError(f"{path} is not a draw list: {e}")
    if not rows or rows[0].get("draw_list") != 1:
        raise CheckError(f"{path} is not a draw list of version 1")
    if len(rows) - 1 != rows[0]["draws"] or [r["n"] for r in rows[1:]] != list(range(len(rows) - 1)):
        raise CheckError(f"{path} is not whole: {len(rows) - 1} of {rows[0]['draws']} draws")
    return rows[1:]


def coordinate_taken(taken):
    uv = taken.get("uv")
    return uv[:-3] if uv and uv.endswith(".xy") else uv


def assumed(rec, draws):
    """What the runtime takes without its material analysis (D3D9Rtx::processTextures, prepareVertexCapture)."""
    out = {}
    for n in draws:
        d = rec.draws[n]
        has_uv = any(framecap.DECL_USAGES[u] == "TEXCOORD" and i == 0 and kind in (1, 15) for _, _, kind, u, i in rec.elements(d))
        out[n] = {"n": n, "became": "path traced", "color": 0 if int(d["texture"][0]) else -1, "normal": -1, "uv": "input" if has_uv else "TEXCOORD0.xy",
                  "vertex_color": False, "vertex_alpha": False}
    return out


def pair(rec, names, draws, rows):
    """Which line of the list belongs to which draw, and how many pairs were given up. Both are in the game's order, but the
    two frames can differ a little, and draws in a row can look alike. A texture has one hash in the list, so pairs that
    give one texture another hash than most do are wrong and left out."""
    def key(n):
        d = rec.draws[n]
        return int(d["prim_type"][0]), int(d["prim_count"][0]), names.of(rec, d["vs"][0])[0], names.of(rec, d["ps"][0])[0]

    def hashed(h):
        return "" if h == "0" * 16 else h
    a = [key(n) for n in draws]
    b = [(r["type"], r["prims"], hashed(r["vs"]), hashed(r["ps"])) for r in rows]
    out = {}
    i = j = 0
    for block in difflib.SequenceMatcher(None, a, b, autojunk=False).get_matching_blocks():
        # Between them, draws whose triangle count changes from frame to frame, such as smoke: by their shaders, if as many of
        # them stand here in both.
        left, right = collections.defaultdict(list), collections.defaultdict(list)
        for x in range(i, block.a):
            left[a[x][0], a[x][2:]].append(x)
        for x in range(j, block.b):
            right[b[x][0], b[x][2:]].append(x)
        for k, xs in left.items():
            if len(xs) == len(right[k]):
                for x, y in zip(xs, right[k]):
                    out[draws[x]] = rows[y]
        for k in range(block.size):
            out[draws[block.a + k]] = rows[block.b + k]
        i, j = block.a + block.size, block.b + block.size
    votes, back = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)

    def textures(n, r):
        if r["became"] == "path traced" and r.get("color", -1) >= 0 and int(r.get("color_texture", "0"), 16):
            t = int(rec.draws[n]["texture"][r["color"]])
            # What the game draws or writes itself gets a new hash each time.
            if t in rec.resources and not int(rec.resources[t]["usage"][0]) & (1 | 2 | 0x200):
                return t, r["color_texture"]
        return None
    for n, r in out.items():
        if x := textures(n, r):
            votes[x[0]][x[1]] += 1
            back[x[1]][x[0]] += 1
    bad = [n for n, r in out.items() if (x := textures(n, r)) and
           (votes[x[0]].most_common(1)[0][0] != x[1] or back[x[1]].most_common(1)[0][0] != x[0])]
    for n in bad:
        del out[n]
    return out, len(bad)


class Truth:
    """What the measurements say about one draw. reads: which coordinates the pixel shader makes each sampler's coordinate
    from (Shader.coordinates), None without a pixel shader."""

    def __init__(self, rec, n, row, normal_maps, reads=None):
        d = rec.draws[n]
        self.covered = row.get("covered", 0)
        self.detail = row.get("detail", 0.0)
        self.samplers = {int(s): v for s, v in row.get("samplers", {}).items()}
        self.textures = {s: int(d["texture"][s]) for s in self.samplers}
        self.normals = {s for s, t in self.textures.items() if normal_maps(t, n, s)}
        self.flat = {s for s, t in self.textures.items() if int(rec.resources[t]["kind"][0]) == 1}
        self.together = row.get("together", 0.0)
        self.all_looks, self.looks, self.plain_alpha = {}, {}, {}
        for s, coordinate, value, alpha in row.get("looks", []):
            self.plain_alpha[s, coordinate] = alpha
            if self.detail <= DETAIL:
                continue
            self.all_looks.setdefault(s, {})[coordinate] = value
            # A coordinate the shader never gives this texture can only look right by chance.
            if reads is None or coordinate in reads.get(s, ((), 0))[0]:
                self.looks.setdefault(s, {})[coordinate] = value
        self.vertex_color, self.alpha_without_vertex = row.get("vertex_color"), row.get("alpha_without_vertex")
        self.alpha = row.get("mean", [0, 0, 0, 1])[3]

    def taken_alpha(self, taken):
        """The average opacity the draw has with what was taken, or None if that is not known."""
        if taken["color"] < 0:
            return None
        plain = 1.0 if taken.get("categories", 0) & IGNORE_ALPHA else self.plain_alpha.get((taken["color"], coordinate_taken(taken)))
        if plain is None:
            return None
        if taken["vertex_alpha"]:
            if not self.alpha_without_vertex:
                return None
            plain *= min(self.alpha / self.alpha_without_vertex, 1.0)
        return plain * (int(taken.get("factor", "ffffffff"), 16) >> 24) / 255

    def effect(self, s):
        v = self.samplers.get(s)
        return 0.0 if v is None else max(max(x) for x in (v["average"], v["white"]) if x is not None)

    def detail_effect(self, s):
        """How much the picture changes when the texture is replaced by its average colour."""
        v = self.samplers[s]["average"]
        return 0.0 if v is None else v[0]

    def colours(self):
        """The flat colour textures that reach the picture, and the share of its light each carries: {texture: (share, sampler)}."""
        out = {}
        for s, v in self.samplers.items():
            if s in self.flat and s not in self.normals and self.effect(s) >= EFFECT:
                t = self.textures[s]
                share, first = out.get(t, (0.0, s))
                out[t] = (min(share + max(v.get("carries", 0.0), 0.0), 1.0), first)
        return out

    def shown(self):
        """The colour textures whose detail shows: (sampler, coordinate, correlation), best first, one entry per texture."""
        best = {}
        for s, c in self.looks.items():
            if s in self.normals:
                continue
            coordinate = max(c, key=c.get)
            t = self.textures[s]
            if c[coordinate] >= SEEN and (t not in best or c[coordinate] > best[t][2]):
                best[t] = (s, coordinate, c[coordinate])
        return sorted(best.values(), key=lambda x: -x[2])


def judge(t, taken, alpha_blended):
    """(verdicts, a sentence for each) for one draw."""
    if taken["became"] != "path traced":
        why = taken.get("cause") or (f"left at line {taken['line']}" if "line" in taken else "no reason given")
        return [NOT_TRACED], [f"{taken['became']}: {why}"]
    if taken.get("unchanged"):
        return [UNCLEAR], ["kept from the last frame, the list has no material for it"]
    s, uv = taken["color"], coordinate_taken(taken)
    shown, colours = t.shown(), t.colours()
    seen = ", ".join(f"s{a} at {c} ({v:.2f})" for a, c, v in shown[:4])
    verdicts, text, known = [], [], False
    texture = t.textures.get(s)
    strongest = max(colours.values(), default=(0.0, -1))
    share = colours.get(texture, (0.0, s))[0]
    baked = {t.textures.get(k) for k in taken.get("ground_paints", ())}
    if baked:
        # Baked ground is made of all its paints, whichever one the draw's material names.
        lacks = sorted(((x, k) for r, (x, k) in colours.items() if x >= SHARE / 2 and r not in baked), reverse=True)
        if lacks:
            verdicts.append(GROUND)
            text.append("not baked: " + ", ".join(f"s{k}, {100 * x:.0f} % of the light" for x, k in lacks))
        known = bool(colours) and not lacks
        seen = f"baked from {len(baked)} textures"
    elif s < 0:
        if shown:
            verdicts.append(NO_TEXTURE)
            text.append(f"shows {seen}")
        known = not t.samplers
    elif s not in t.samplers or t.effect(s) < EFFECT:
        if shown or any(t.effect(k) >= EFFECT for k in t.samplers):
            verdicts.append(NO_EFFECT)
            text.append(f"took s{s}{'' if s in t.samplers else ', which the shader never reads'}; shows {seen or 'other textures'}")
    elif s in t.normals:
        if shown:
            verdicts.append(OTHER_TEXTURE)
            text.append(f"took s{s}, a normal map; shows {seen}")
    elif len([1 for x, _ in colours.values() if x >= SHARE / 2]) > 1 and t.together - strongest[0] >= SHARE:
        # Each layer adds its part of the light; one texture cannot stand for the mix.
        verdicts.append(LAYERS)
        parts = ", ".join(f"s{k} {100 * x:.0f} %" for x, k in sorted(colours.values(), reverse=True)[:7] if x >= SHARE / 2)
        text.append(f"took s{s}, which carries {100 * share:.0f} % of the light; of {100 * t.together:.0f} % from all textures: {parts}")
    else:
        same = [k for k, r in t.textures.items() if r == texture]
        own = max((t.all_looks.get(k, {}).get(uv, -1.0) for k in same), default=-1.0)
        reached = max((max(t.looks[k].values()) for k in same if k in t.looks), default=-1.0)
        best = max((max(c.values()) for k, c in t.looks.items() if k not in t.normals), default=-1.0)
        self_effect = max(t.detail_effect(k) for k in same)
        others = [k for k in t.flat - t.normals if t.textures[k] != texture and t.detail_effect(k) >= TINT]
        if reached >= FAINT and reached - own > CLOSER:
            verdicts.append(OTHER_UV)
            text.append(f"took s{s} at {uv} ({own:.2f}); it shows {max((c, k) for k in same if k in t.looks for k, c in t.looks[k].items())[1]} ({reached:.2f})")
        elif shown and own < SEEN and best - own > CLOSER and self_effect < max(t.detail_effect(x[0]) for x in shown):
            verdicts.append(OTHER_TEXTURE)
            text.append(f"took s{s} at {uv} ({own:.2f}); shows {seen}")
        else:
            known = own >= SEEN or own >= FAINT and best - own <= 0.02 and share >= strongest[0] - SHARE
            if others:
                verdicts.append(FACTOR)
                text.append(f"took s{s} at {uv} ({own:.2f}); " + ", ".join(f"s{k} changes it by {255 * t.detail_effect(k):.0f} of 255" for k in others))
    bumps = [k for k in t.normals if t.detail_effect(k) >= TINT]
    if bumps and taken.get("normal", -1) not in t.normals:
        verdicts.append(NO_NORMAL)
        text.append(f"the normal map s{bumps[0]} changes the picture by {255 * max(t.detail_effect(k) for k in bumps):.0f} of 255")
    if t.vertex_color and t.vertex_color[0] >= TINT and not taken["vertex_color"]:
        verdicts.append(NO_COLOUR)
        text.append(f"vertex colour changes the picture by {t.vertex_color[0] * 255:.0f} of 255")
    got = t.taken_alpha(taken) if alpha_blended else None
    if got is not None and abs(got - t.alpha) >= TINT and max(got, t.alpha) >= 1.25 * min(got, t.alpha):
        verdicts.append(OPACITY)
        by_vertex = t.alpha / t.alpha_without_vertex if t.alpha_without_vertex and not taken["vertex_alpha"] else 1.0
        rest = t.alpha / by_vertex / got if by_vertex * got else 0.0
        why = ([f"the vertices' alpha makes it x{by_vertex:.2f}"] if abs(by_vertex - 1) > 0.05 else []) + ([f"the shaders' maths and constants make it x{rest:.2f}"] if abs(rest - 1) > 0.05 else [])
        text.append(f"{100 * got:.1f} % opaque on average with what was taken, {100 * t.alpha:.1f} % in the picture: {', '.join(why)}")
    if verdicts:
        return verdicts, text
    if known:
        return [FINE], [seen]
    return [UNCLEAR], ["too little detail to follow"]


def main_target(rec, draws):
    """The target the scene is drawn into: of those as big as the finished picture the one with the most draws, since a shadow map can be bigger.
    Also returns a target of another size with more draws, if there is one."""
    count = collections.Counter(int(rec.draws[n]["rt"][0]) for n in draws)

    def size(i):
        return int(rec.resources[i]["width"][0]), int(rec.resources[i]["height"][0])
    shown = size(int(rec.frames[-1]["resource"][0]))
    ranked = [i for i, _ in count.most_common() if i]
    if not ranked:
        raise CheckError("no draw of the frame has a target")
    same = [i for i in ranked if size(i) == shown]
    return (same[0], ranked[0] if count[ranked[0]] > count[same[0]] else None) if same else (ranked[0], None)


class Check:
    def __init__(self, rec, measured, names, target=None):
        self.rec, self.names = rec, names
        # The map of draws ends with the last frame: in it, later frames' draws hide the earlier ones'.
        self.frame = frame = int(rec.frames[-1]["frame"][0])
        self.rows = {}
        path = Path(measured) / "measure.jsonl"
        for line in path.read_text().splitlines():
            r = json.loads(line)
            self.rows[r["draw"]] = r
        self.draws = [n for n, d in enumerate(rec.draws) if int(d["frame"][0]) == frame]
        if not self.draws:
            raise CheckError(f"the recording has no frame {frame}")
        missing = [n for n in self.draws if n not in self.rows and int(rec.draws[n]["rt"][0])]
        if missing:
            raise CheckError(f"{path} lacks {len(missing)} draws of the frame, such as {missing[0]}: it belongs to another recording or was cut short")
        self.busier = None
        if target is None:
            target, self.busier = main_target(rec, self.draws)
        self.target = target
        self.owner = framecap.load_owners(measured, target)
        self.height, self.width = self.owner.shape
        self._normal, self._reads, self._bends = {}, {}, {}

    def reads(self, ps):
        """Which coordinates the pixel shader gives each sampler; None if there is no shader to follow."""
        if ps not in self._reads:
            self._reads[ps] = Shader(self.rec.blob(ps)).coordinates() if ps else None
        return self._reads[ps]

    def normal_map(self, texture, draw, sampler):
        if texture not in self._normal:
            r = self.rec.resources[texture]
            try:
                px = self.rec.image(texture, draw) if int(r["kind"][0]) == 1 and not int(r["usage"][0]) & 3 else None
            except ValueError:
                px = None
            if px is not None and int(r["format"][0]) in framecap.SIGNED:
                px = px.view("u1") ^ 0x80            # -1 to 1 as other formats store it
            self._normal[texture] = "" if px is None else "yes" if is_normal_map(px) else "perhaps" if may_be_packed_normal_map(px) else ""
        if self._normal[texture] != "perhaps":
            return bool(self._normal[texture])
        key = int(self.rec.draws[draw]["ps"][0]), sampler, texture
        if key not in self._bends:
            try:
                p = shader_probe.probe_draw(self.rec, draw)
                self._bends[key] = p is not None and sampler in p.answer()["shape"]
            except shader_probe.Unsupported:
                self._bends[key] = False
        return self._bends[key]

    def run(self, taken):
        """One dict per draw into the target."""
        owned = collections.Counter(self.owner.ravel().tolist())
        out = []
        for n in self.draws:
            d = self.rec.draws[n]
            if int(d["rt"][0]) != self.target:
                continue
            t = Truth(self.rec, n, self.rows[n], self.normal_map, self.reads(int(d["ps"][0])))
            rs = self.rec.render_state
            blended = bool(rs(d, "BLEND"))
            alpha_blended = blended and 5 in (rs(d, "SRCBLEND"), rs(d, "DESTBLEND")) or blended and 6 in (rs(d, "SRCBLEND"), rs(d, "DESTBLEND"))
            if n not in taken:
                verdicts, text = [UNCLEAR], ["not in the list"]
            elif not t.covered:
                verdicts, text = [UNCLEAR], ["covers nothing"]
            else:
                verdicts, text = judge(t, taken[n], alpha_blended)
            seen = t.alpha
            if n in taken and taken[n]["became"] == "path traced" and alpha_blended:
                # What should hardly be seen counts by how much it is seen.
                seen = max(seen, t.taken_alpha(taken[n]) or 0.0)
            area = t.covered * min(max(seen, 0), 1) if blended else owned.get(n, 0)
            out.append({"draw": n, "verdicts": verdicts, "text": text, "area": area / (self.width * self.height), "blended": blended,
                        "vs": self.names.of(self.rec, d["vs"][0]), "ps": self.names.of(self.rec, d["ps"][0]), "taken": taken.get(n)})
        return out


def shader_text(x):
    return f"{x['vs'][1] or x['vs'][0][:8] or '-'} / {x['ps'][1] or x['ps'][0][:8] or '-'}"


def report(results, top, out=print):
    """Prints the shares by cause. Returns the share of the screen on which the opaque draw seen has any wrong verdict."""
    total = 0.0
    for blended in (False, True):
        part = [x for x in results if x["blended"] == blended]
        if not part:
            continue
        wrong = sum(x["area"] for x in part if set(x["verdicts"]) & set(WRONG))
        out("")
        out("Blended draws (share of the screen covered, times the average opacity, as taken or as in the picture, whichever is more; they overlap)" if blended else "Opaque draws (share of the screen where they are what is seen)")
        out(f"  {100 * wrong:5.1f} %  something is wrong. By cause, a draw can have several:")
        if not blended:
            total = wrong
        for verdict in [*WRONG, NOT_TRACED, UNCLEAR, FINE]:
            rows = sorted((x for x in part if verdict in x["verdicts"]), key=lambda x: -x["area"])
            if not rows:
                continue
            out(f"  {100 * sum(x['area'] for x in rows):5.1f} %  {len(rows):4} draws  {verdict}")
            for x in rows[:0 if verdict == FINE else top]:
                if x["area"] <= 0:
                    break
                out(f"      {100 * x['area']:5.1f} %  draw {x['draw']}  {shader_text(x)}: {x['text'][x['verdicts'].index(verdict)]}")
    return total


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("recording")
    p.add_argument("measured")
    p.add_argument("list", nargs="?")
    p.add_argument("--assume", choices=["first"])
    p.add_argument("--names")
    p.add_argument("--target", type=int)
    p.add_argument("--top", type=int, default=5)
    p.add_argument("--draw", type=int)
    p.add_argument("--json")
    p.add_argument("--limit", type=float)
    a = p.parse_args(argv)
    if bool(a.list) == bool(a.assume):
        p.error("give a draw list or --assume first")
    rec = framecap.Recording(a.recording)
    names = framecap.Names(a.names)
    check = Check(rec, a.measured, names, a.target)
    if a.assume:
        taken = assumed(rec, check.draws)
        print("Assumed: sampler 0, the vertex buffer's coordinate, no vertex colour.")
    else:
        rows = load_list(a.list)
        taken, bad = pair(rec, names, check.draws, rows)
        print(f"Paired {len(taken)} of {len(check.draws)} recorded draws with {len(rows)} listed ones" + (f"; {bad} pairs given up, their textures did not agree." if bad else "."))
        if sum(r["prims"] == int(rec.draws[n]["prim_count"][0]) for n, r in taken.items()) < 0.9 * len(check.draws):
            raise CheckError("fewer than nine in ten draws are the same in both: the list is of another scene, or the proxy changed the shaders in between")
    results = check.run(taken)
    if a.draw is not None:
        for x in results:
            if x["draw"] == a.draw:
                print(json.dumps(x, indent=1))
                print("measured:", json.dumps(check.rows[a.draw]))
                return 0
        raise CheckError(f"draw {a.draw} does not draw into target #{check.target}")
    print(f"Frame {check.frame}, target #{check.target} ({check.width}x{check.height}), {len(results)} draws into it")
    if check.busier:
        print(f"More draws go into {framecap.resource_text(rec, check.busier)}; --target {check.busier} looks at those")
    wrong = report(results, a.top)
    print(f"\nWrong on {100 * wrong:.1f} % of the screen (opaque draws).")
    if a.json:
        Path(a.json).write_text(json.dumps(results, indent=1))
    return 1 if a.limit is not None and 100 * wrong > a.limit else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (CheckError, framecap.RecordingError, OSError) as e:
        print(f"check.py: {e}", file=sys.stderr)
        sys.exit(2)
