#!/usr/bin/env python3
"""Census of Fallout: New Vegas vertex shaders for World Space Capture.

For every vertex shader in the game's shader packages (Data/Shaders/*.sdp), traces which constants reach the output
position, names them from the shader's constant table, and sorts the shaders by how the capture would place them
with the FNV settings (sharedCameraConstants = ModelViewProj, SkinModelViewProj).

Usage: shader_census.py <Data/Shaders folder> [package number to list in detail]
Reads only. The data flow is per register and ignores branches, so a dependency may be over-reported, never missed.
"""
import collections
import glob
import os
import struct
import sys

# Matrices the FNV settings place: object times camera, or the camera alone.
PLACED = {"ModelViewProj", "SkinModelViewProj"}

# Parameter tokens per opcode for vs_1_x, whose instruction tokens carry no length.
SM1_PARAMS = {0: 0, 1: 2, 2: 3, 3: 3, 4: 4, 5: 3, 6: 2, 7: 2, 8: 3, 9: 3, 10: 3, 11: 3, 12: 3, 13: 3, 14: 2, 15: 2,
              16: 2, 17: 3, 18: 4, 19: 2, 20: 3, 21: 3, 22: 3, 23: 3, 24: 3, 31: 2, 46: 2, 78: 2, 79: 2, 81: 5}

FLOW_OPS = {25, 26, 27, 28, 29, 30, 38, 39, 40, 41, 42, 43, 44, 45}  # call, loop, if, else, ...: no destination


def read_package(path):
    data = open(path, "rb").read()
    _, count, _ = struct.unpack_from("<3I", data, 0)
    pos, out = 12, []
    for _ in range(count):
        name = data[pos:pos + 0x100].split(b"\0", 1)[0].decode("latin1")
        size = struct.unpack_from("<I", data, pos + 0x100)[0]
        out.append((name, data[pos + 0x104:pos + 0x104 + size]))
        pos += 0x104 + size
    return out


def read_ctab(tokens):
    """Returns [(name, register set, first register, count)] from the CTAB comment, or []."""
    i = 1
    while i < len(tokens):
        t = tokens[i]
        if t & 0xFFFF == 0xFFFE:
            n = (t >> 16) & 0x7FFF
            blob = struct.pack("<%dI" % n, *tokens[i + 1:i + 1 + n])
            if blob[:4] == b"CTAB":
                base = blob[4:]
                _, _, _, ncon, coff, _, _ = struct.unpack_from("<7I", base, 0)
                cons = []
                for k in range(ncon):
                    noff, rset, ridx, rcnt, _, _, _ = struct.unpack_from("<IHHHHII", base, coff + k * 20)
                    name = base[noff:base.index(b"\0", noff)].decode("latin1")
                    cons.append((name, rset, ridx, rcnt))
                return cons
            i += 1 + n
            continue
        if t == 0xFFFF:
            break
        i += 1 + ((t >> 24) & 0xF)
    return []


def reg_of(p):
    rtype = ((p >> 28) & 7) | ((p >> 8) & 0x18)
    return rtype, p & 0x7FF


def position_inputs(tokens, major):
    """Returns (constant registers reaching the position, constant bases read through a0)."""
    deps = collections.defaultdict(set)  # register -> set of ('c', n) or ('ci', base)
    position_regs = set()
    i = 1
    while i < len(tokens):
        t = tokens[i]
        if t == 0xFFFF:
            break
        op = t & 0xFFFF
        if op == 0xFFFE:
            i += 1 + ((t >> 16) & 0x7FFF)
            continue
        n = (t >> 24) & 0xF if major >= 2 else SM1_PARAMS.get(op)
        if n is None:
            return None, None
        ps = tokens[i + 1:i + 1 + n]
        i += 1 + n
        if op == 31 and len(ps) >= 2:  # dcl
            rtype, idx = reg_of(ps[1])
            if rtype == 6 and (ps[0] & 0x1F) == 0 and ((ps[0] >> 16) & 0xF) == 0:  # vs_3_0 output position
                position_regs.add((6, idx))
            continue
        if op in (81, 47, 48) or op in FLOW_OPS or not ps:
            continue
        dst = reg_of(ps[0])
        srcs = set()
        j = 1
        while j < len(ps):
            p = ps[j]
            rtype, idx = reg_of(p)
            if p & 0x2000:  # relative addressing: from vs_2_0 on, the next token is the address register
                if rtype == 2:
                    srcs.add(("ci", idx))
                j += 2 if major >= 2 else 1
                continue
            if rtype == 2:
                srcs.add(("c", idx))
            elif rtype in (0, 3, 1):
                srcs |= deps[(rtype, idx)] if rtype != 1 else set()
            j += 1
        if op == 1 and dst[0] == 3 or op == 46:  # mova into a0
            deps[(3, dst[1])] = srcs
            continue
        deps[dst] = (deps[dst] | srcs) if dst[0] == 0 and (ps[0] >> 16) & 0xF != 0xF else srcs
    if major < 3:
        position_regs = {(4, 0)}  # oPos
    out_c, out_ci = set(), set()
    for r in position_regs:
        for kind, idx in deps.get(r, ()):
            (out_c if kind == "c" else out_ci).add(idx)
    return out_c, out_ci


def names_for(regs, ctab):
    found = set()
    for r in regs:
        for name, rset, ridx, rcnt in ctab:
            if rset == 2 and ridx <= r < ridx + rcnt:
                found.add(name)
                break
        else:
            found.add("c%d (unnamed)" % r)
    return found


def classify(names, indexed_names):
    placed = names & PLACED
    if placed:
        return "placed (%s)" % ", ".join(sorted(placed))
    matrices = sorted(n for n in names if "(unnamed)" not in n)
    if not names and not indexed_names:
        return "no constant reaches the position (screen space or pass-through)"
    return "NOT placed: position uses " + ", ".join(matrices + sorted(n for n in names if "(unnamed)" in n) +
                                                    ["%s[a0]" % n for n in sorted(indexed_names)])


def main():
    folder = sys.argv[1]
    detail = sys.argv[2] if len(sys.argv) > 2 else None
    for path in sorted(glob.glob(os.path.join(folder, "*.sdp"))):
        package = os.path.basename(path)
        classes = collections.Counter()
        examples = collections.defaultdict(list)
        for name, code in read_package(path):
            tokens = struct.unpack("<%dI" % (len(code) // 4), code[:len(code) // 4 * 4])
            if not tokens or tokens[0] >> 16 != 0xFFFE:
                continue
            major = (tokens[0] >> 8) & 0xFF
            ctab = read_ctab(tokens)
            regs, indexed = position_inputs(tokens, major)
            if regs is None:
                classes["not traced (unknown instruction)"] += 1
                examples["not traced (unknown instruction)"].append(name)
                continue
            cls = classify(names_for(regs, ctab), names_for(indexed, ctab))
            cls = ("vs_%d " % major if major < 2 else "") + cls
            classes[cls] += 1
            examples[cls].append(name)
        total = sum(classes.values())
        print("%s: %d vertex shaders" % (package, total))
        for cls, count in classes.most_common():
            shown = ", ".join(sorted(examples[cls])[:6])
            print("  %4d  %s   e.g. %s" % (count, cls, shown))
        if detail and detail in package:
            for cls in sorted(examples):
                print("  ==", cls)
                print("    " + " ".join(sorted(examples[cls])))


if __name__ == "__main__":
    main()
