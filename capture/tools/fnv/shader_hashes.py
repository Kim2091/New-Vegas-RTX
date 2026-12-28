#!/usr/bin/env python3
"""Names the shaders in a Remix log: maps the runtime's shader hash (XXH3-64 of the bytecode, as in
D3D9CommonShader) to the game's shader package and shader name.

    shader_hashes.py <Data/Shaders folder> [remix-dxvk.log]

Without a log it prints every shader's hashes (the runtime's XXH3 and the trace proxy's FNV-1a). With a log it prints each "[WorldSpaceCapture] vertex shader <hash>"
line's verdict next to the shader's name. Reads only. Needs the xxhash module (pip install xxhash).
"""
import re
import struct
import sys
from pathlib import Path

import xxhash

sys.path.insert(0, str(Path(__file__).resolve().parent))
from shader_census import read_package  # noqa: E402


def bytecode_length(code):
    """Bytes up to and including the end token (0x0000FFFF), as the runtime's analysis measures it."""
    tokens = struct.unpack_from(f"<{len(code) // 4}I", code)
    i = 1
    while i < len(tokens):
        t = tokens[i]
        if t == 0x0000FFFF:
            return (i + 1) * 4
        if t & 0xFFFF == 0xFFFE:
            i += 1 + ((t >> 16) & 0x7FFF)
            continue
        i += 1
    return len(code)


def fnv1a64(data):
    """The trace proxy's shader hash (precomp::bytecode_hash): FNV-1a over the bytecode up to the end token."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def hashes(folder):
    out = {}
    for sdp in sorted(Path(folder).glob("*.sdp")):
        for name, code in read_package(sdp):
            for length in {len(code), bytecode_length(code)}:
                out.setdefault(f"{xxhash.xxh3_64_intdigest(code[:length]):016x}", (sdp.name, name))
            # The trace proxy's frame dump names shaders by this hash ("fnv vs <hash>").
            out.setdefault(f"{fnv1a64(code[:bytecode_length(code)]):016x}", (sdp.name, name))
    return out


def main():
    table = hashes(sys.argv[1])
    if len(sys.argv) < 3:
        for h, (pkg, name) in sorted(table.items(), key=lambda kv: kv[1]):
            print(h, pkg, name)
        return
    seen = {}
    pattern = re.compile(r"\[WorldSpaceCapture\] vertex shader ([0-9a-f]{16}): .* -> (.*)")
    for line in open(sys.argv[2], encoding="utf-8", errors="replace"):
        m = pattern.search(line)
        if m and m.group(1) not in seen:
            seen[m.group(1)] = m.group(2).strip()
    for h, verdict in sorted(seen.items(), key=lambda kv: ("world space" in kv[1], kv[0])):
        pkg, name = table.get(h, ("?", "not in the game's packages (a mod's shader?)"))
        print(f"{h} {name:<28} {pkg:<22} {verdict[:150]}")


if __name__ == "__main__":
    main()
