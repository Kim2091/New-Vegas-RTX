"""Shader model 1-3 bytecode as text, with every modifier, and with the constant and sampler names from its constant table.

The text is what D3DAssemble accepts: tools/framecap/tests.py assembles it again and compares the bytes.
"""
import struct

import numpy as np

OPS = {0: "nop", 1: "mov", 2: "add", 3: "sub", 4: "mad", 5: "mul", 6: "rcp", 7: "rsq", 8: "dp3", 9: "dp4", 10: "min", 11: "max",
       12: "slt", 13: "sge", 14: "exp", 15: "log", 16: "lit", 17: "dst", 18: "lrp", 19: "frc", 20: "m4x4", 21: "m4x3", 22: "m3x4",
       23: "m3x3", 24: "m3x2", 25: "call", 26: "callnz", 27: "loop", 28: "ret", 29: "endloop", 30: "label", 31: "dcl", 32: "pow",
       33: "crs", 34: "sgn", 35: "abs", 36: "nrm", 37: "sincos", 38: "rep", 39: "endrep", 40: "if", 41: "if", 42: "else", 43: "endif",
       44: "break", 45: "break", 46: "mova", 47: "defb", 48: "defi", 64: "texcoord", 65: "texkill", 66: "tex", 67: "texbem",
       68: "texbeml", 69: "texreg2ar", 70: "texreg2gb", 71: "texm3x2pad", 72: "texm3x2tex", 73: "texm3x3pad", 74: "texm3x3tex",
       76: "texm3x3spec", 77: "texm3x3vspec", 78: "expp", 79: "logp", 80: "cnd", 81: "def", 82: "texreg2rgb", 83: "texdp3tex",
       84: "texm3x2depth", 85: "texdp3", 86: "texm3x3", 87: "texdepth", 88: "cmp", 89: "bem", 90: "dp2add", 91: "dsx", 92: "dsy",
       93: "texldd", 94: "setp", 95: "texldl", 96: "breakp", 0xFFFD: "phase"}
USAGES = ["position", "blendweight", "blendindices", "normal", "psize", "texcoord", "tangent", "binormal", "tessfactor", "positiont",
          "color", "fog", "depth", "sample"]
COMPARE = {0: "", 1: "_gt", 2: "_eq", 3: "_ge", 4: "_lt", 5: "_ne", 6: "_le"}
SAMPLER_KINDS = {2: "_2d", 3: "_cube", 4: "_volume"}
NO_DEST = {25, 26, 27, 28, 29, 30, 38, 39, 40, 41, 42, 43, 44, 45, 96, 0, 0xFFFD}


def _type(p):
    return ((p >> 28) & 7) | ((p >> 8) & 0x18)


class Shader:
    """Bytecode split into instructions. kind is "vs" or "ps"; text() gives one line per instruction."""

    def __init__(self, code):
        self.code = code
        self.tokens = struct.unpack(f"<{len(code) // 4}I", code[:len(code) // 4 * 4])
        head = self.tokens[0] >> 16 if self.tokens else 0
        if head not in (0xFFFE, 0xFFFF):
            raise ValueError("not a shader")
        self.kind = "ps" if head == 0xFFFF else "vs"
        self.major, self.minor = (self.tokens[0] >> 8) & 255, self.tokens[0] & 255
        self.constants = []       # (register set, first register, count, name); sets: 0 bool, 1 int, 2 float, 3 sampler
        self.ops = []             # (opcode, instruction token, parameter tokens)
        t, i = self.tokens, 1
        self.length = None
        while i < len(t):
            op = t[i] & 0xFFFF
            if op == 0xFFFF:
                self.length = (i + 1) * 4
                break
            if op == 0xFFFE:
                n = (t[i] >> 16) & 0x7FFF
                if n and t[i + 1] == 0x42415443:
                    self._table(code[(i + 2) * 4:(i + 1 + n) * 4])
                i += 1 + n
                continue
            if self.major >= 2:
                n = (t[i] >> 24) & 15
            elif op == 81:
                n = 5
            else:
                n = 0
                while i + 1 + n < len(t) and t[i + 1 + n] & 0x80000000:
                    n += 1
            self.ops.append((op, t[i], t[i + 1:i + 1 + n]))
            i += 1 + n
        if self.length is None:
            raise ValueError("the shader has no end token")

    def _table(self, d):
        try:
            count, at = struct.unpack_from("<II", d, 12)
            for k in range(count):
                name, rset, reg, num = struct.unpack_from("<IHHH", d, at + 20 * k)
                self.constants.append((rset, reg, num, d[name:d.index(b"\0", name)].decode("latin1")))
        except (struct.error, ValueError):
            pass

    def name_of(self, rset, reg):
        """The constant or sampler at a register, as Name or Name[row], or an empty string."""
        for s, first, num, name in self.constants:
            if s == rset and first <= reg < first + num:
                return name if num == 1 else f"{name}[{reg - first}]"
        return ""

    def samplers(self):
        """Sampler registers the pixel shader reads, with their names."""
        out = {}
        for op, tok, p in self.ops:
            if op == 31 and len(p) == 2 and _type(p[1]) == 10:
                out[p[1] & 0x7FF] = self.name_of(3, p[1] & 0x7FF)
            elif self.kind == "ps" and self.major == 1 and 66 <= op <= 86 and p:
                out[p[0] & 15] = self.name_of(3, p[0] & 15)
        return out

    def coordinates(self):
        """For each sampler a pixel shader reads: which vertex shader outputs its coordinate is made from, and whether it is a
        plain copy of one. {sampler: ({"TEXCOORD0", "TEXCOORD3.zw", ...}, plain)}; .zw stands for the last two components.

        Follows every component through the instructions. A register written in a branch or loop keeps what it had as well,
        so nothing is missed there, and a little too much may be named."""
        if self.kind != "ps":
            return {}
        found, _ = self._follow()
        return {s: (frozenset(f"{u.upper()}{n}" + (".zw" if c > 1 else "") for u, n, c in deps), plain) for s, (deps, plain) in found.items()}

    def outputs(self):
        """For each output of a vertex shader but the position: which vertex attributes its first three components and its fourth are
        made from, and whether they are plain copies. {"TEXCOORD1": ((frozenset({"COLOR0"}), True), (frozenset(), False))}"""
        if self.kind != "vs":
            return {}
        _, held = self._follow()
        names = {p[1] & 0x7FF: (USAGES[p[0] & 31], (p[0] >> 16) & 15) for op, _, p in self.ops if op == 31 and _type(p[1]) == 6}
        out = {}
        for t, n in sorted({(t, n) for t, n, _ in held if t in (5, 6)}):
            usage, index = ("color", n) if t == 5 else names.get(n, ("texcoord", n)) if self.major >= 3 else ("texcoord", n)
            if usage in ("position", "positiont", "psize", "fog"):
                continue
            parts = []
            for components in ((0, 1, 2), (3,)):
                got = [(c, *held[t, n, c]) for c in components if (t, n, c) in held]
                deps = frozenset(f"{u.upper()}{i}" for _, d, _ in got for u, i, _ in d)
                parts.append((deps, bool(got) and all(plain and {x[2] for x in d} == {c} for c, d, plain in got)))
            out[f"{usage.upper()}{index}"] = tuple(parts)
        return out

    def _follow(self):
        inputs, kinds = {}, {}
        for op, tok, p in self.ops:
            if op == 31 and _type(p[1]) == 10:
                kinds[p[1] & 0x7FF] = (p[0] >> 27) & 15
            elif op == 31 and (self.major >= 3 or self.kind == "vs") and _type(p[1]) == 1:
                inputs[p[1] & 0x7FF] = (USAGES[p[0] & 31], (p[0] >> 16) & 15)
        old = self.kind == "ps" and self.major == 1 and self.minor < 4
        nothing = (frozenset(), False)
        held, found = {}, {}

        def value(p, c):
            t, n = _type(p), p & 0x7FF
            if t == 1 and (self.major >= 3 or self.kind == "vs"):
                return frozenset({(*inputs.get(n, ("texcoord", n)), c)}), True
            if t == 1:
                return frozenset({("color", n, c)}), True
            if t == 3 and self.kind == "ps" and not old:
                return frozenset({("texcoord", n, c)}), True
            if t == 17:
                return frozenset({("vpos", n, c)}), True
            return held.get((t, n, c), nothing)

        def read(p, i):
            deps, plain = value(p, (p >> (16 + 2 * i)) & 3)
            return deps, plain and not (p >> 24) & 15

        def write(p, values, loose):
            for i in range(4):
                if p >> (16 + i) & 1:
                    k = (_type(p), p & 0x7FF, i)
                    deps, plain = values[i]
                    was = held.get(k)
                    held[k] = (deps | was[0], False) if loose and was else (deps, plain and not (p >> 24) & 15 and not (p >> 20) & 1)

        def every(params, n=4):
            return frozenset().union(*(read(q, i)[0] for q in params for i in range(n)))

        def sample(s, coordinate):
            deps, plain = found.get(s, (frozenset(), True))
            found[s] = (deps.union(*(c[0] for c in coordinate)), plain and all(c[1] for c in coordinate))
        jumps = {op for op, _, _ in self.ops} & {25, 26, 27, 38}
        for _ in range(3 if jumps else 1):
            depth = 0
            for op, tok, p in self.ops:
                if op in (27, 38, 40, 41):
                    depth += 1
                elif op in (29, 39, 43):
                    depth -= 1
                if op in NO_DEST or op in (31, 47, 48, 81) or not p:
                    continue
                loose = bool(depth or jumps or tok & 0x10000000)
                dest, src = p[0], [q for q in p[1:] if q & 0x80000000]
                if tok & 0x10000000:
                    src = src[1:]
                src = [q for q in src if _type(q) != 19]
                if old and 64 <= op <= 87:
                    # The number of the register is that of the coordinate and of the sampler.
                    n = dest & 0x7FF
                    own = [(frozenset({("texcoord", n, i)}), True) for i in range(4)]
                    before = every([(q & 0x7FF) | 0xB0E40000 for q in src]) if src else frozenset()
                    before |= frozenset().union(*(held.get((3, n - k, i), nothing)[0] for k in (1, 2) for i in range(4))) if op in (71, 72, 73, 74, 76, 77, 84, 86) else frozenset()
                    if op == 66:
                        sample(n, own[:2])
                    elif op in (67, 68, 72, 74, 76, 77):
                        sample(n, [(own[i][0] | before, False) for i in range(3)])
                    elif op in (69, 70, 82, 83):
                        sample(n, [(before, False)])
                    if op != 65:
                        write(dest | 0xF0000, [(own[i][0] | before, op == 64) for i in range(4)], loose)
                elif op in (66, 93, 95):
                    s = src[1] & 0x7FF if self.major >= 2 else dest & 0x7FF
                    project = op == 66 and (tok >> 16) & 255 == 1
                    at = [read(src[0], i) for i in range(2 if kinds.get(s, 2) == 2 else 3)] + ([(read(src[0], 3)[0], False)] if project else [])
                    sample(s, at)
                    deps = frozenset().union(*(a[0] for a in at))
                    write(dest, [(deps, False)] * 4, loose)
                elif op in (8, 33, 36):
                    write(dest, [(every(src, 3), False)] * 4, loose)
                elif op == 90:
                    write(dest, [(every(src[:2], 2) | read(src[2], 0)[0], False)] * 4, loose)
                elif op in (9, 16, 17, 20, 21, 22, 23, 24, 89):
                    write(dest, [(every(src), False)] * 4, loose)
                else:
                    write(dest, [(frozenset().union(*(read(q, i)[0] for q in src)), op == 1 and read(src[0], i)[1]) for i in range(4)], loose)
        return found, held

    def _reg(self, p):
        t, n = _type(p), p & 0x7FF
        if t == 3:
            return f"a{n}" if self.kind == "vs" else f"t{n}"
        if t == 4:
            return ("oPos", "oFog", "oPts")[n]
        if t == 5:
            return f"oD{n}"
        if t == 6:
            return f"o{n}" if self.major >= 3 else f"oT{n}"
        if t == 17:
            return ("vPos", "vFace")[n] if n < 2 else f"vMisc{n}"
        if t in (11, 12, 13):
            return f"c{n + 2048 * (t - 10)}"
        return {0: "r", 1: "v", 2: "c", 7: "i", 8: "oC", 9: "oDepth", 10: "s", 14: "b", 15: "aL", 18: "l", 19: "p"}.get(t, f"?{t}_") + \
            ("" if t in (9, 15) else str(n))

    @staticmethod
    def _swizzle(p):
        s = "".join("xyzw"[(p >> (16 + 2 * i)) & 3] for i in range(4))
        if s == "xyzw":
            return ""
        while len(s) > 1 and s[-1] == s[-2]:
            s = s[:-1]
        return "." + s

    def _source(self, p, relative):
        name = self._reg(p)
        if p & 0x2000:
            a = self._reg(relative) + self._swizzle(relative) if relative is not None else "a0.x"
            num = p & 0x7FF
            name = f"{name.rstrip('0123456789')}[{a} + {num}]" if num else f"{name.rstrip('0123456789')}[{a}]"
        m = (p >> 24) & 15
        after = {2: "_bias", 3: "_bias", 4: "_bx2", 5: "_bx2", 7: "_x2", 8: "_x2", 9: "_dz", 10: "_dw", 11: "_abs", 12: "_abs"}.get(m, "")
        before = {1: "-", 3: "-", 5: "-", 6: "1 - ", 8: "-", 12: "-", 13: "!"}.get(m, "")
        return before + name + after + self._swizzle(p)

    def text(self, names=True):
        """One line per instruction. With names, constants and samplers of the constant table follow as a comment."""
        minor = "sw" if self.minor == 0xFF else "x" if self.major == 2 and self.minor == 1 else str(self.minor)
        out = [f"{self.kind}_{self.major}_{minor}"]
        depth = 0
        for op, tok, p in self.ops:
            name, args, used = OPS.get(op, f"op{op}"), [], []
            if op == 31:
                kind = (p[0] >> 27) & 15
                r = _type(p[1])
                mask = self._mask(p[1])
                if r == 10:
                    name += SAMPLER_KINDS.get(kind, "")
                elif not (self.kind == "ps" and (self.major < 3 or r == 17)):
                    index = (p[0] >> 16) & 15
                    name += "_" + USAGES[p[0] & 31] + (str(index) if index else "")
                name += self._result(p[1])
                args = [self._reg(p[1]) + ("" if r == 10 else mask)]
                used = [p[1]]
            elif op == 81:
                args = [self._reg(p[0])] + [np.format_float_positional(v, unique=True, trim="0") for v in np.frombuffer(struct.pack("<4I", *p[1:5]), "<f4")]
            elif op == 48:
                args = [self._reg(p[0])] + [str(v) for v in struct.unpack("<4i", struct.pack("<4I", *p[1:5]))]
            elif op == 47:
                args = [self._reg(p[0]), "true" if p[1] else "false"]
            else:
                if op == 66 and self.major >= 2:
                    name = "texld" + {0: "", 1: "p", 2: "b"}.get((tok >> 16) & 255, "?")
                elif op == 66 and (self.major, self.minor) == (1, 4):
                    name = "texld"
                elif op == 64 and (self.major, self.minor) == (1, 4):
                    name = "texcrd"
                elif op in (41, 45, 94):
                    name += COMPARE.get((tok >> 16) & 7, "?")
                elif op == 40 and p and _type(p[0]) == 19:
                    name = "if"
                j, first = 0, op not in NO_DEST
                predicate = tok & 0x10000000 and op != 0xFFFD
                while j < len(p):
                    q = p[j]
                    if first:
                        name += self._result(q)
                        dest = self._reg(q)
                        if q & 0x2000 and self.major >= 3 and j + 1 < len(p):
                            j += 1
                            dest = f"o[{self._reg(p[j])}{self._swizzle(p[j])} + {q & 0x7FF}]"
                        args.append(dest + self._mask(q))
                        first = False
                        if predicate:
                            j += 1
                            out_pred = self._source(p[j], None)
                            predicate = f"({out_pred}) "
                    else:
                        rel = None
                        if q & 0x2000 and self.major >= 2:
                            j += 1
                            rel = p[j]
                        args.append(self._source(q, rel))
                        used.append(q)
                    j += 1
                if isinstance(predicate, str):
                    name = predicate + name
            if tok & 0x40000000:
                name = "+" + name
            if op in (29, 39, 42, 43):
                depth = max(0, depth - 1)
            line = "    " * depth + name + (" " + ", ".join(args) if args else "")
            if op in (26, 27, 38, 40, 41, 42):
                depth += op not in (26,)
            if names:
                notes = []
                for q in used:
                    rset = {2: 2, 10: 3, 14: 0, 7: 1}.get(_type(q))
                    label = self.name_of(rset, q & 0x7FF) if rset is not None else ""
                    if label and f"{self._reg(q)}={label}" not in notes:
                        notes.append(f"{self._reg(q)}={label}")
                if notes:
                    line = f"{line:<44} // {', '.join(notes)}"
            out.append(line)
        return "\n".join(out)

    @staticmethod
    def _mask(p):
        m = (p >> 16) & 15
        return "" if m == 15 else "." + "".join(c for i, c in enumerate("xyzw") if m & (1 << i))

    def _result(self, p):
        shift = (p >> 24) & 15
        s = {1: "_x2", 2: "_x4", 3: "_x8", 13: "_d8", 14: "_d4", 15: "_d2"}.get(shift, "")
        m = (p >> 20) & 15
        return s + ("_sat" if m & 1 else "") + ("_pp" if m & 2 else "") + ("_centroid" if m & 4 else "")
