#!/usr/bin/env python3
"""Runs a pixel shader on made up inputs and says what its picture is made of: which textures are its colour, whether they are
mixed or multiplied, what tints them, and what its opacity is made of. It does not read the shader for known patterns, it
changes one input at a time and looks at the result, so any shader will do, also one of a mod.

    shader_probe.py RECORDING DRAW            the shader of a recorded draw, with that draw's constants
    shader_probe.py SHADERS [NAME]            a shader file, a folder of them or of .sdp packages; constants are made up
    shader_probe.py SHADERS --analysis TOOL   how much of it the Remix runtime's own shader analysis finds, and where it is wrong;
                                              TOOL is shader_answers, built by tools/shader_answers in the runtime's repository
    --names FOLDER                            the game's shader folder, to print shader names
"""
import argparse
import collections
import json
import multiprocessing
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import framecap  # noqa: E402
from shader_asm import USAGES, Shader, _type  # noqa: E402

SAMPLES = 256
STEP = 0.5                 # inputs are tried at this part of their value
CLOSE = 0.004              # results that differ by less than this part are the same
SEEN = 0.05                # what shows in fewer of the samples is not judged
MOST = 0.75                # a rule must hold for this share of the samples: a shader may go another way for a few


class Unsupported(Exception):
    """The shader uses something this does not run."""


class Reached(Exception):
    """The run came to the instruction it was asked to stop at."""


class Machine:
    """A pixel shader run on many samples at once. Textures are values, not pictures: each sampler returns the same value for a
    sample wherever it is read, since only what the shader makes of the value is asked."""

    def __init__(self, shader):
        if shader.kind != "ps":
            raise Unsupported("not a pixel shader")
        self.sh = shader
        self.old = shader.major == 1 and shader.minor < 4
        self.defs = {(k, p[0] & 0x7FF): p[1:] for op, _, p in shader.ops for k in [{81: "c", 48: "i", 47: "b"}.get(op)] if k}
        self.inputs = {}       # register -> (usage, index)
        for op, _, p in shader.ops:
            if op == 31 and _type(p[1]) == 1:
                self.inputs[1, p[1] & 0x7FF] = (USAGES[p[0] & 31], (p[0] >> 16) & 15) if shader.major >= 3 else ("color", p[1] & 0x7FF)
        self.reads = set()     # what a run read: ("s", n), ("c", n), (usage, index)

    def run(self, inputs, textures, constants, integers=None, booleans=None, at=None, hold=None, trace=None):
        """inputs {(usage, index): (N, 4)}, textures {sampler: (N, 4)}, constants (count, 4) -> the colour (N, 4) and which samples live.
        at: an instruction's number; the result is then what the register it writes holds after it. hold: that register's rgb from there on.
        trace: a list that gets the number of each instruction outside branches and loops that writes a colour to a register."""
        n = len(next(iter(textures.values()))) if textures else SAMPLES
        reg, predicate = {}, np.ones((n, 4), bool)
        alive = np.ones(n, bool)
        on = [np.ones(n, bool)]            # which samples run, one entry per open branch or loop
        broken = []                        # samples that left each open loop
        sh, defs = self.sh, self.defs

        def fetch(p):
            t, k = _type(p), p & 0x7FF
            if p & 0x2000 and t != 1:
                raise Unsupported("a register chosen by the address register")
            if t == 2:
                if ("c", k) in defs:
                    return np.broadcast_to(np.frombuffer(np.array(defs["c", k], "<u4").tobytes(), "<f4").astype(float), (n, 4))
                self.reads.add(("c", k))
                return np.broadcast_to(constants[k].astype(float) if k < len(constants) else np.zeros(4), (n, 4))
            if t == 1 or t == 3 and not (self.old and (3, k) in reg):
                if p & 0x2000:
                    raise Unsupported("an input chosen by the address register")
                name = self.inputs.get((1, k), ("color", k)) if t == 1 else ("texcoord", k)
                self.reads.add(name)
                return inputs[name]
            if t == 17:
                name = ("vpos", 0) if k == 0 else ("vface", 0)
                return inputs[name]
            if t == 19:
                return predicate.astype(float)
            return reg.get((t, k), np.zeros((n, 4)))

        def read(p):
            v = fetch(p)
            v = v[:, [(p >> (16 + 2 * i)) & 3 for i in range(4)]]
            m = (p >> 24) & 15
            if m == 0:
                return v
            if m == 1:
                return -v
            if m in (2, 3):
                v = v - 0.5
            elif m in (4, 5):
                v = 2 * (v - 0.5)
            elif m == 6:
                return 1 - v
            elif m in (7, 8):
                v = 2 * v
            elif m in (9, 10):
                w = v[:, [2 if m == 9 else 3]]
                return v / np.where(w == 0, 1, w)
            elif m in (11, 12):
                v = np.abs(v)
            elif m == 13:
                return 1 - v
            return -v if m in (3, 5, 8, 12) else v

        def write(p, v, tok=0, condition=None):
            t, k = _type(p), p & 0x7FF
            shift = (p >> 24) & 15
            if shift:
                v = v * 2.0 ** (shift if shift < 8 else shift - 16)
            if p >> 20 & 1:
                v = np.clip(v, 0, 1)
            mask = np.array([p >> (16 + i) & 1 for i in range(4)], bool)[None, :] & on[-1][:, None]
            if condition is not None:
                mask = mask & condition
            old = reg.get((t, k), np.zeros((n, 4)))
            reg[t, k] = np.where(mask, v, old)
            if t == 0 and len(on) == 1 and condition is None and p >> 16 & 7:
                if trace is not None:
                    trace.append(i - 1)
                if i - 1 == at:
                    if hold is None:
                        raise Reached(reg[t, k])
                    reg[t, k] = np.concatenate([hold[:, :3], reg[t, k][:, 3:]], 1)

        def all4(v):
            return np.repeat(v.reshape(n, 1), 4, 1)

        def compare(tok, a, b):
            return [None, a > b, a == b, a >= b, a < b, a != b, a <= b][(tok >> 16) & 7]

        def dot(a, b, k):
            return all4((a[:, :k] * b[:, :k]).sum(1))

        ends = {}
        stack = []
        for i, (op, _, _) in enumerate(sh.ops):
            if op in (27, 38, 40, 41):
                stack.append([i])
            elif op == 42:
                stack[-1].append(i)
            elif op in (29, 39, 43):
                ends[stack.pop()[0]] = i
        loops = []                         # (first instruction, rounds left)
        i = 0
        with np.errstate(all="ignore"):
            while i < len(sh.ops):
                op, tok, p = sh.ops[i]
                i += 1
                if op in (0, 31, 47, 48, 81, 0xFFFD):
                    continue
                if op in (25, 26, 28, 30):
                    raise Unsupported("subroutines")
                if op in (27, 38):
                    q = p[-1]
                    k = q & 0x7FF
                    count = int(np.array(defs["i", k], "<u4").astype("<i4")[0]) if ("i", k) in defs else int(integers[k][0]) if integers is not None else 1
                    if op == 27:
                        raise Unsupported("loop with a loop register")
                    if count <= 0:
                        i = ends[i - 1] + 1
                        continue
                    loops.append([i, min(count, 255)])
                    on.append(on[-1].copy())
                    broken.append(np.zeros(n, bool))
                    continue
                if op in (29, 39):
                    loops[-1][1] -= 1
                    on[-1] = on[-2] & ~broken[-1]
                    if loops[-1][1] > 0 and on[-1].any():
                        i = loops[-1][0]
                    else:
                        loops.pop(), on.pop(), broken.pop()
                    continue
                if op in (40, 41):
                    if op == 41:
                        c = compare(tok, read(p[0])[:, 0], read(p[1])[:, 0])
                    elif _type(p[0]) == 14:
                        k = p[0] & 0x7FF
                        value = bool(defs["b", k][0]) if ("b", k) in defs else bool(booleans[k]) if booleans is not None else False
                        c = np.full(n, value != (((p[0] >> 24) & 15) == 13))
                    else:
                        c = read(p[0])[:, 0] != 0
                    on.append(on[-1] & c)
                    continue
                if op == 42:
                    on[-1] = on[-2] & ~on[-1]
                    if broken:
                        on[-1] &= ~broken[-1]
                    continue
                if op == 43:
                    on.pop()
                    continue
                if op in (44, 45, 96):
                    c = on[-1] if op == 44 else on[-1] & (compare(tok, read(p[0])[:, 0], read(p[1])[:, 0]) if op == 45 else read(p[0])[:, 0] != 0)
                    broken[-1] |= c
                    on = on[:1] + [x & ~c for x in on[1:]]
                    continue
                condition = None
                if tok & 0x10000000:
                    q = p[1]
                    condition = predicate[:, [(q >> (16 + 2 * j)) & 3 for j in range(4)]]
                    if ((q >> 24) & 15) == 13:
                        condition = ~condition
                    p = (p[0], *p[2:])
                if op == 65:
                    v = fetch(p[0]) if self.old or sh.major >= 2 else read(p[0])
                    keep = np.array([p[0] >> (16 + j) & 1 for j in range(4)], bool) if sh.major >= 2 else np.array([1, 1, 1, 0], bool)
                    alive &= ~(on[-1] & (v[:, keep] < 0).any(1))
                    continue
                if op in (64, 66, 67, 68, 69, 70, 71, 72, 73, 74, 76, 77, 82, 83, 84, 85, 86, 87, 93, 95):
                    if self.old:
                        s = p[0] & 0x7FF
                        if op in (71, 73):
                            continue
                        if op in (84, 85, 86, 87):
                            raise Unsupported("texture coordinates as numbers in ps_1_x")
                        v = np.clip(inputs["texcoord", s], 0, 1) if op == 64 else textures[s]
                        self.reads.add(("texcoord", s) if op == 64 else ("s", s))
                        reg[3, s] = v
                        continue
                    if op == 64:
                        write(p[0], read(p[1]), tok)
                        continue
                    s = p[2] & 0x7FF if sh.major >= 2 else p[0] & 0x7FF
                    self.reads.add(("s", s))
                    swizzle = [(p[2] >> (16 + 2 * j)) & 3 for j in range(4)] if sh.major >= 2 else range(4)
                    write(p[0], textures[s][:, swizzle], tok, condition)
                    continue
                a = read(p[1]) if len(p) > 1 else None
                b = read(p[2]) if len(p) > 2 and op not in (20, 21, 22, 23, 24) else None
                c = read(p[3]) if len(p) > 3 and op != 37 else None
                if op == 1:
                    v = a
                elif op == 2:
                    v = a + b
                elif op == 3:
                    v = a - b
                elif op == 4:
                    v = a * b + c
                elif op == 5:
                    v = a * b
                elif op == 6:
                    v = np.where(a == 0, 3.4e38, 1 / a)
                elif op == 7:
                    v = np.where(a == 0, 3.4e38, 1 / np.sqrt(np.abs(a)))
                elif op in (8, 9):
                    v = dot(a, b, op - 5)
                elif op == 10:
                    v = np.minimum(a, b)
                elif op == 11:
                    v = np.maximum(a, b)
                elif op in (12, 13):
                    v = (a < b if op == 12 else a >= b).astype(float)
                elif op in (14, 78):
                    v = np.exp2(np.clip(a, -126, 127))
                elif op in (15, 79):
                    v = np.where(a == 0, -3.4e38, np.log2(np.abs(a)))
                elif op == 18:
                    v = a * (b - c) + c
                elif op == 19:
                    v = a - np.floor(a)
                elif op in (20, 21, 22, 23, 24):
                    rows, k = {20: (4, 4), 21: (3, 4), 22: (4, 3), 23: (3, 3), 24: (2, 3)}[op]
                    v = np.zeros((n, 4))
                    for r in range(rows):
                        v[:, r] = (a[:, :k] * read(p[2] + r)[:, :k]).sum(1)
                elif op == 32:
                    v = np.abs(a) ** b
                elif op == 33:
                    v = np.concatenate([np.cross(a[:, :3], b[:, :3]), np.zeros((n, 1))], 1)
                elif op == 35:
                    v = np.abs(a)
                elif op == 36:
                    length = np.sqrt((a[:, :3] ** 2).sum(1, keepdims=True))
                    v = a / np.where(length == 0, 1, length)
                elif op == 37:
                    v = np.stack([np.cos(a[:, 0]), np.sin(a[:, 1]), np.zeros(n), np.zeros(n)], 1)
                elif op == 80:
                    v = np.where(a > 0.5, b, c)
                elif op == 88:
                    v = np.where(a >= 0, b, c)
                elif op == 90:
                    v = all4((a[:, :2] * b[:, :2]).sum(1) + c[:, 0])
                elif op in (91, 92):
                    v = np.zeros((n, 4))       # a texture coordinate changes little from pixel to pixel
                elif op == 94:
                    q = compare(tok, a, b)
                    mask = np.array([p[0] >> (16 + j) & 1 for j in range(4)], bool)[None, :] & on[-1][:, None]
                    predicate = np.where(mask, q, predicate)
                    continue
                else:
                    raise Unsupported(f"instruction {op}")
                write(p[0], np.clip(np.nan_to_num(v, nan=0.0), -3.4e38, 3.4e38), tok, condition)
        return reg.get((8, 0) if sh.major >= 2 else (0, 0), np.zeros((n, 4))), alive


class Probe:
    """What a pixel shader makes of its inputs, with given constants."""

    def __init__(self, shader, constants=None, integers=None, booleans=None, seed=1, texels=None):
        r = np.random.default_rng(seed)
        self.sh, self.m = shader, Machine(shader)
        self.kinds = {p[1] & 0x7FF: (p[0] >> 27) & 15 for op, _, p in shader.ops if op == 31 and _type(p[1]) == 10}
        self.constants = np.array(constants, float) if constants is not None else r.uniform(0.2, 0.9, (224, 4))
        self.integers, self.booleans = integers, booleans
        self.inputs = {(u, i): r.uniform(*((0.15, 0.95) if u == "color" else (0.05, 0.95) if u != "vface" else (1, 1)), (SAMPLES, 4)) for u in USAGES for i in range(16)}
        self.inputs["vpos", 0], self.inputs["vface", 0] = r.uniform(0, 1000, (SAMPLES, 4)), np.ones((SAMPLES, 4))
        self.textures = {s: r.uniform(0.1, 0.95, (SAMPLES, 4)) for s in range(16)}
        for s, px in (texels or {}).items():
            self.textures[s][:len(px)] = px
        self.base, self.alive = self.out()
        self.at = None         # the instruction whose result is the picture, if that is not the shader's own result
        self.reads = set(self.m.reads)
        self.samplers = sorted(k for u, k in self.reads if u == "s")

    def out(self, change=None, **options):
        """The result with some inputs multiplied: {name: (4,) factors}, where a name is ("s", 0), ("c", 3) or (usage, index)."""
        inputs, textures, constants = dict(self.inputs), dict(self.textures), self.constants
        for (u, k), factor in (change or {}).items():
            factor = np.asarray(factor, float)
            if u == "s":
                textures[k] = textures[k] * factor
            elif u == "c":
                constants = constants.copy()
                constants[k] = constants[k] * factor
            else:
                inputs[u, k] = inputs[u, k] * factor
        return self.m.run(inputs, textures, constants, self.integers, self.booleans, **options)

    @staticmethod
    def same(a, b, scale):
        """Whether a equals b for nearly all samples where there is something to compare."""
        big = scale > 1e-4
        if big.mean() < SEEN:
            return False
        return bool((np.abs(a - b)[big] <= CLOSE * scale[big] + 1e-6).mean() >= MOST)

    def rgb(self, *changes):
        """The colour with these changes together. Textures are never made black: some shaders treat black as "no texture here"."""
        both = {}
        for c in changes:
            for k, f in c.items():
                both[k] = np.asarray(both.get(k, 1.0)) * f
        if self.at is None:
            return self.out(both)[0][:, :3]
        try:
            self.out(both, at=self.at)
        except Reached as r:
            return r.args[0][:, :3]
        raise Unsupported("an instruction that is not always reached")

    def before_the_curve(self):
        """Some shaders bend the finished colour, for a tone curve or gamma, so nothing the picture is made of shows in it in a straight line.
        Finds the last value in the shader that all of its textures go through on their way to the picture, that some texture does show in
        in a straight line, and that the picture follows channel by channel: more red in it is more red in the picture."""
        steps = []
        self.out(trace=steps)
        half = [STEP] * 3 + [1]
        picture, at = self.out()[0][:, :3], self.at
        for i in reversed(steps):
            self.at = i
            value = self.rgb()
            through = [s for s in self.samplers if np.abs(self.rgb({("s", s): half}) - value).max() > 1e-4]
            if not through or not self.textures_in(value, through)[0]:
                continue
            if any(np.abs(self.out({("s", s): half}, at=i, hold=value)[0][:, :3] - picture).max() > 1e-4 for s in through):
                continue
            follows = True
            for j in range(3):
                more = self.out(at=i, hold=value * np.where(np.arange(3) == j, 1.1, 1.0))[0][:, :3] - picture
                rest = np.abs(np.delete(more, j, 1)).max(1)
                lit = value[:, j] > 1e-4
                follows &= bool(lit.mean() >= SEEN and (more[:, j] > rest)[lit].mean() >= MOST)
            if follows:
                self.at = at
                return i
        self.at = at
        return None

    def textures_in(self, base, samplers):
        """How each texture shows in a value: ({colour texture: the part it carries}, those that show otherwise, masks). A colour texture is one
        the value follows in a straight line; the direction in a normal map is not. If its red goes into more than the value's red, it is a
        mask: it says how much there is of something."""
        carried, shape, masks = {}, [], []
        for s in samplers:
            part = (base - self.rgb({("s", s): [STEP] * 3 + [1]})) / (1 - STEP)
            if (np.abs(part) > 1e-4).mean() < SEEN:
                continue
            if not self.same(base - self.rgb({("s", s): [0.75] * 3 + [1]}), 0.25 * part, np.abs(part)):
                shape.append(s)
            elif not self.same(base - self.rgb({("s", s): [STEP, 1, 1, 1]}), part * [1 - STEP, 0, 0], np.abs(part)):
                masks.append(s)
            else:
                carried[s] = part
        return carried, shape, masks

    def answer(self):
        half = np.array([STEP] * 3 + [1])
        dim = {s: {("s", s): half} for s in self.samplers}
        base = self.rgb()
        carried, shape, masks = self.textures_in(base, self.samplers)
        if not carried and (shape or masks):
            self.at = self.before_the_curve()
            if self.at is not None:
                base = self.rgb()
                found = self.textures_in(base, self.samplers)
                carried, masks = found[0], found[2]
                shape = [s for s in shape if s not in carried and s not in masks]
        colour = list(carried)
        # Two that are mixed each add their part, whatever the other is. Of two that are multiplied, each carries all of it.
        multiplied, mixed = [], []
        for i, s in enumerate(colour):
            for t in colour[i + 1:]:
                shared = (base - self.rgb(dim[s]) - self.rgb(dim[t]) + self.rgb(dim[s], dim[t])) / (1 - STEP) ** 2
                if self.same(shared, carried[s], np.abs(carried[s])) and self.same(shared, carried[t], np.abs(carried[t])):
                    multiplied.append((s, t))
                elif self.same(shared, 0, np.abs(carried[s]) + np.abs(carried[t])):
                    mixed.append((s, t))
        # What the colour textures' part of the picture is proportional to, channel by channel: a tint, or a light's colour.
        tints = []
        if colour:
            every = {("s", s): half for s in colour}

            def textured(change):
                # Without the rest of the picture, such as fog, which may depend on the same input.
                return self.rgb(change) - self.rgb(change, every)
            part = textured({})
            for u, k in sorted(self.reads - {("s", s) for s in self.samplers}):
                if self.same(textured({(u, k): half}), STEP * part, np.abs(part)) and self.same(textured({(u, k): [STEP, 1, 1, 1]}), part * [STEP, 1, 1], np.abs(part)):
                    tints.append((u, k))
        # The same for the part of each colour texture alone. One of them can be a shadow or a glow that a tint of the surface leaves as it is.
        own_tints = {}
        for s in colour:
            def own(change):
                return self.rgb(change) - self.rgb(change, dim[s])
            part = own({})
            own_tints[s] = [x for x in sorted(self.reads) if x[0] not in ("s", "c") and self.same(own({x: half}), STEP * part, np.abs(part))
                            and self.same(own({x: [STEP, 1, 1, 1]}), part * [STEP, 1, 1], np.abs(part))]
        # How much of each mixed texture there is: the single values its part of the picture is proportional to, unless all are.
        # A weight often mixes the normal maps too, and so changes the light. With flat ones it does not.
        weights, real = {}, self.textures
        layers = sorted({s for pair in mixed for s in pair})
        self.textures = {**real, **{s: np.broadcast_to([0.5, 0.5, 1.0, 0.5], (SAMPLES, 4)) for s in shape}}
        for s in layers:
            weights[s] = []
            whole = self.rgb() - self.rgb(dim[s])
            for u, k in sorted(self.reads - {("s", s)} - set(tints)):
                def part(factors):
                    return self.rgb({(u, k): factors}) - self.rgb({(u, k): factors}, dim[s])
                if self.same(part(np.full(4, STEP)), whole, np.abs(whole)):
                    continue
                for j in range(4):
                    if self.same(part(np.where(np.arange(4) == j, STEP, 1.0)), STEP * whole, np.abs(whole)):
                        weights[s].append((u, k, "xyzw"[j]))
        self.textures = real
        if layers:
            common = set.intersection(*(set(w) for w in weights.values()))
            weights = {s: [x for x in w if x not in common] for s, w in weights.items()}
        # The opacity: what it is proportional to, one component at a time.
        opacity, a = [], self.base[:, 3]
        if a.std() > 1e-6 or a.mean() > 1e-6:
            for u, k in sorted(self.reads):
                for j in range(4):
                    if u == "s" and j < 3 and self.kinds.get(k, 2) != 2:
                        continue
                    f = np.ones(4)
                    f[j] = STEP
                    if self.same(self.out({(u, k): f})[0][:, 3], STEP * a, np.abs(a)):
                        opacity.append((u, k, "xyzw"[j]))
        coordinates = self.sh.coordinates()
        return {"colour": colour, "mixed": mixed, "weights": weights, "multiplied": multiplied, "shape": shape, "masks": masks, "tints": tints, "own_tints": own_tints, "opacity": opacity,
                "opacity_constant": float(np.prod([self.constants[k]["xyzw".index(j)] for u, k, j in opacity if u == "c"] or [1.0])),
                "coordinates": {s: (sorted(coordinates.get(s, ((), 0))[0]), coordinates.get(s, ((), False))[1]) for s in colour},
                "curve": self.at is not None, "cuts": bool((~self.alive).any())}


def input_name(shader, x, sources=None):
    """sources: Shader.outputs() of the vertex shader in front, to say where an input comes from."""
    u, k = x[:2]
    part = "." + x[2] if len(x) > 2 else ""
    if u == "c":
        name = shader.name_of(2, k) if shader else ""
        return f"c{k}{part}" + (f" ({name})" if name else "")
    if u == "s":
        name = shader.name_of(3, k)
        return f"s{k}{part}" + (f" ({name})" if name else "")
    name = f"{u.upper()}{k}"
    deps, plain = (sources or {}).get(name, [(frozenset(), False)] * 2)[1 if part == ".w" else 0]
    if deps and not (plain and deps == {name}):
        return f"{name}{part} (the vertices' {next(iter(deps))})" if plain and len(deps) == 1 else f"{name}{part} (made from the vertices' {', '.join(sorted(deps))})"
    return name + part + (" (computed for each vertex)" if sources and not deps else "")


def describe(shader, answer, constants=None, sources=None):
    """The answer in sentences."""
    def names(xs):
        return ", ".join(input_name(shader, x, sources) for x in xs) or "nothing"
    text = []
    for s in answer["colour"]:
        where, plain = answer["coordinates"][s]
        text.append(f"colour texture {input_name(shader, ('s', s))}, read at {' and '.join(where) or 'a fixed place'}{'' if plain else ', changed by the shader'}")
    if answer["mixed"]:
        text.append("mixed: " + ", ".join(f"s{s} x " + (" x ".join(input_name(shader, x, sources) for x in w) if w else "something computed") for s, w in answer["weights"].items()))
    if answer["multiplied"]:
        text.append("multiplied: " + ", ".join(f"s{a} with s{b}" for a, b in answer["multiplied"]))
    if answer["shape"]:
        text.append("changes the light, not a colour: " + names([("s", s) for s in answer["shape"]]))
    if answer["masks"]:
        text.append("says how much, not a colour: " + names([("s", s) for s in answer["masks"]]))
    if answer["curve"]:
        text.append("the finished colour goes through a curve, such as a tone curve; this is about the colour before it")
    text.append("the colour is multiplied by: " + names(answer["tints"]))
    value = f"; the constants make it x{answer['opacity_constant']:.3g}" if constants is not None and any(x[0] == "c" for x in answer["opacity"]) else ""
    text.append("the opacity is: " + " x ".join(input_name(shader, x, sources) for x in answer["opacity"]) + value if answer["opacity"] else "the opacity is not a product of single inputs")
    if answer["cuts"]:
        text.append("cuts pixels away itself")
    return text


def shaders_in(path):
    """(name, bytecode) of every pixel shader in a file, a .sdp package or a folder."""
    path = Path(path)
    if path.is_dir():
        for p in sorted(path.rglob("*")):
            if p.suffix.lower() in (".sdp", ".pso", ".cso", ".shader", ".o", ".bin"):
                yield from shaders_in(p)
    elif path.suffix.lower() == ".sdp":
        sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "fnv"))
        from shader_census import read_package
        for name, code in read_package(path):
            if len(code) > 8 and code[2:4] == b"\xff\xff":
                yield name, code
    else:
        code = path.read_bytes()
        if len(code) > 8 and code[2:4] == b"\xff\xff":
            yield path.name, code


def analysed(tool, codes):
    """What the runtime's analysis answers for each shader."""
    with tempfile.NamedTemporaryFile(suffix=".bin") as f:
        for c in codes:
            f.write(struct.pack("<I", len(c)) + c)
        f.flush()
        r = subprocess.run([str(tool), f.name], capture_output=True, text=True)
    rows = [json.loads(x) for x in r.stdout.splitlines() if x.endswith("}")]
    if r.returncode or len(rows) != len(codes):
        raise OSError(f"{tool} ended with {r.returncode} at shader {len(rows)} of {len(codes)}: {r.stderr.strip()[-400:]}")
    return rows


def same_result(shader, row):
    """Whether the runtime's own run of the shader gives what this one's does, for the values shader_answers uses. None if it cannot run it."""
    if not row.get("runs"):
        return None

    def some(n):
        return [0.3 + 0.01 * (n % 32), 0.45 + 0.007 * (n * 5 % 32), 0.6 + 0.005 * (n * 7 % 32), 0.75 + 0.003 * (n * 11 % 32)]

    def value(register):
        return np.repeat([some(register + 3)], 2, 0)
    m = Machine(shader)
    inputs = {name: value(register) for register, name in input_names(shader).items()}
    got, _ = m.run({("vpos", 0): value(0), ("vface", 0): value(0), **inputs}, {s: value(s) for s in range(16)}, np.array([some(i) for i in range(224)]))
    return bool((np.abs(got[0] - row["runs"]) <= 1e-3 * np.maximum(1, np.abs(got[0]))).all())


def compare(answer, row, inputs):
    """[(question, "right" | "no answer" | "wrong", text)] for one shader: the probe's answer against the analysis'."""
    out = []
    flat = [s for s in answer["shape"]]
    if "skipped" in row:
        return [("shader", "no answer", row["skipped"])]
    normals = [s for s in range(16) if row["roles"] and row["roles"]["normal"] >> s & 1]
    for s in normals:
        if s in answer["colour"]:
            out.append(("normal map", "wrong", f"s{s} is a colour"))
    if flat:
        out.append(("texture that shapes the light", "right" if set(normals) & set(flat) else "no answer", f"s{flat[0]}"))
    found = row["base"] or row["lit"]
    if answer["colour"] and not answer["mixed"]:
        if not found:
            out.append(("colour texture", "no answer", ""))
        else:
            out.append(("colour texture", "right" if found["sampler"] in answer["colour"] else "wrong", f"s{found['sampler']}, not s{answer['colour'][0]}"))
    elif answer["mixed"]:
        out.append(("mix of textures", "wrong" if found else "no answer", f"one texture, s{found['sampler']}" if found else ""))
    # Any input that scales the colour of the textures can be the vertex colour, whatever it is called. shader_answers asks about texture 0.
    use = row.get("vertex_use")
    if use and answer["colour"]:
        tints = {t for t in answer["tints"] if t[0] != "c"} | set(answer["own_tints"].get(0, ()))
        claimed = {inputs[i] for i in range(16) if use["color"] >> i & 1 and i in inputs}
        if tints or claimed:
            out.append(("tint from the vertices", "wrong" if claimed - tints else "right" if claimed else "no answer",
                        ", ".join(input_name(None, t) for t in sorted(claimed - tints)) + " claimed" if claimed - tints else ""))
    return out


def judged(item):
    """The probe's side of the comparison for one shader; None if it cannot run it."""
    code, row = item
    try:
        sh = Shader(code)
        return compare(Probe(sh).answer(), row, input_names(sh)), same_result(sh, row)
    except (Unsupported, ValueError, KeyError):
        return None


def input_names(shader):
    """The runtime's numbers of a pixel shader's inputs: 0 and 1 are a model 2 shader's colours, 8 to 15 its texture coordinates."""
    if shader.major >= 3:
        return {register: name for (_, register), name in Machine(shader).inputs.items()}
    return {0: ("color", 0), 1: ("color", 1)} | {8 + i: ("texcoord", i) for i in range(8)}


def compare_all(items, tool, out=print):
    """Prints how the analysis does on (name, bytecode) pairs. Returns the number of wrong answers."""
    shaders = {}
    for name, code in items:
        shaders.setdefault(code[:Shader(code).length], name)
    rows = analysed(tool, list(shaders))
    count, wrong, failed = collections.defaultdict(collections.Counter), [], 0
    ran = collections.Counter("cannot follow" if not row.get("supported") else "no number" if not row["runs"] else "ran" for row in rows)
    with multiprocessing.get_context("fork").Pool() as pool:
        results = pool.map(judged, list(zip(shaders, rows)), chunksize=4)
    for name, result in zip(shaders.values(), results):
        if result is None:
            failed += 1
            continue
        ran["same"] += result[1] is True
        if result[1] is False:
            wrong.append((name, "running it", "another result than here"))
        for question, verdict, text in result[0]:
            count[question][verdict] += 1
            if verdict == "wrong":
                wrong.append((name, question, text))
    out(f"{len(shaders)} different pixel shaders" + (f", {failed} the probe cannot run" if failed else ""))
    for question, c in sorted(count.items(), key=lambda x: -sum(x[1].values())):
        out(f"  {question}: in {sum(c.values())} shaders; the analysis is right in {c['right']}, has no answer in {c['no answer']}, is wrong in {c['wrong']}")
    out(f"  the runtime runs {ran['ran']} of them on the CPU itself, with the same result as here in {ran['same']}; {ran['cannot follow']} have an instruction it cannot "
        f"follow, {ran['no number']} gave no number for the made up values")
    for name, question, text in wrong[:40]:
        out(f"  wrong: {name}, {question}: {text}")
    return len(wrong)


def probe_draw(rec, n):
    """The probe of a recorded draw's pixel shader with its own constants, or None without one."""
    d = rec.draws[n]
    if not int(d["ps"][0]):
        return None
    integers = np.frombuffer(rec.blob(d["ps_i"][0]), "<i4").reshape(-1, 4) if int(d["ps_i"][0]) else None
    booleans = np.frombuffer(rec.blob(d["ps_b"][0]), "<i4") if int(d["ps_b"][0]) else None
    # Half of the samples are texels of the draw's textures, each from the same places of all of them: which of two mixed textures wins can
    # depend on them. The other half stays made up: a light map can be black nearly everywhere but where the draw reads it.
    y, x = np.random.default_rng(2).uniform(0, 1, (2, SAMPLES // 2))
    textures = {}
    for s in rec.shader(d["ps"][0]).samplers():
        t = int(d["texture"][s])
        px = rec.image(t, n) if t and not int(rec.resources[t]["usage"][0]) & 3 else None
        if px is not None:
            px = px[(y * px.shape[0]).astype(int), (x * px.shape[1]).astype(int)]
            textures[s] = np.maximum(px.view("i1") / 127, -1) if int(rec.resources[t]["format"][0]) in framecap.SIGNED else px / 255
    return Probe(rec.shader(d["ps"][0]), rec.constants(d, "ps_f"), integers, booleans, texels=textures)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("source")
    p.add_argument("which", nargs="?", help="a draw of the recording, or a shader's name")
    p.add_argument("--names")
    p.add_argument("--json", action="store_true", help="one line of JSON per shader")
    p.add_argument("--analysis", help="the runtime's shader_answers program")
    a = p.parse_args(argv)
    if a.analysis:
        items = list(shaders_in(a.source)) if Path(a.source).exists() else []
        items = [x for x in items if a.which is None or a.which.lower() in x[0].lower()]
        if not items:
            print(f"shader_probe: no pixel shader found in {a.source}", file=sys.stderr)
            return 2
        try:
            return 1 if compare_all(items, a.analysis) else 0
        except OSError as e:
            print(f"shader_probe: {e}", file=sys.stderr)
            return 2
    if a.source.lower().endswith(".framecap"):
        rec = framecap.Recording(a.source)
        if a.which is None or not a.which.isdecimal() or int(a.which) >= len(rec.draws):
            p.error(f"give a draw, 0 to {len(rec.draws) - 1}")
        probe = probe_draw(rec, int(a.which))
        if probe is None:
            print("the draw has no pixel shader")
            return 1
        vs = rec.draws[int(a.which)]["vs"][0]
        sources = rec.shader(vs).outputs() if int(vs) else None
        items = [(framecap.Names(a.names).of(rec, rec.draws[int(a.which)]["ps"][0])[1] or "pixel shader", probe.sh, probe, True)]
    else:
        sources = None
        if not Path(a.source).exists():
            print(f"shader_probe: there is no {a.source}", file=sys.stderr)
            return 2
        found = {(name, code): None for name, code in shaders_in(a.source) if a.which is None or a.which.lower() in name.lower()}
        items = [(name, None, code, False) for name, code in found]
    if not items:
        print(f"shader_probe: no pixel shader found in {a.source}", file=sys.stderr)
        return 2
    failed = 0
    for name, sh, probe, real in items:
        try:
            if not real:
                sh = Shader(probe)
                probe = Probe(sh)
            answer = probe.answer()
        except (Unsupported, ValueError, KeyError) as e:
            failed += 1
            print(json.dumps({"name": name, "failed": str(e)}) if a.json else f"{name}: cannot run it: {e}")
            continue
        if a.json:
            print(json.dumps({"name": name, **answer}))
        else:
            print(name + (" with this draw's constants" if real else " with made up constants"))
            for line in describe(sh, answer, probe.constants if real else None, sources):
                print("  " + line)
    return 1 if failed else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BrokenPipeError:
        sys.exit(0)
