#!/usr/bin/env python3
"""Writes src/trace/fnv_weathers.inc: the fog and the light of the game's own weathers, read from its plugin files.

fnv_weather.cpp compares the weather in the game with them to see what a weather mod changed.
Usage: weather_table.py <the game's Data folder> [output file]"""
import struct
import sys
import zlib

FILES = ("FalloutNV.esm", "DeadMoney.esm", "HonestHearts.esm", "OldWorldBlues.esm", "LonesomeRoad.esm")


def parts(record):
    at = 0
    while at + 6 <= len(record):
        name, size = record[at:at + 4], struct.unpack_from("<H", record, at + 4)[0]
        yield name, record[at + 6:at + 6 + size]
        at += 6 + size


# The factor on the sunlight in the picture settings (image space) of the worlds.
DIMMER, DIMMERS = 1.1, {"LonesomeRoad.esm": 1.5}


def bright(colour):
    return (0.299 * (colour >> 16) + 0.587 * (colour >> 8 & 255) + 0.114 * (colour & 255)) / 255


def records(path, kind):
    data = open(path, "rb").read()
    at = 24 + struct.unpack_from("<I", data, 4)[0]
    while at < len(data):
        size = struct.unpack_from("<I", data, at + 4)[0]
        if data[at:at + 4] == b"GRUP" and data[at + 8:at + 12] == kind:
            i = at + 24
            while i < at + size:
                length, flags, form = struct.unpack_from("<III", data, i + 4)
                record = data[i + 24:i + 24 + length]
                if flags & 0x40000:
                    record = zlib.decompress(record[4:])
                found = {}
                for name, value in parts(record):
                    found.setdefault(name, value)
                yield form, found
                i += 24 + length
        at += size if data[at:at + 4] == b"GRUP" else 24 + size


def main():
    lines = ["// Written by tools/fnv/weather_table.py from the game's own plugin files. Do not edit.",
             "// Plugin, id, fog by day (near, far, power), fog at night, colour of the fog and of the sunlight by day, light in the sun by day."]
    for number, name in enumerate(FILES):
        path = f"{sys.argv[1]}/{name}"
        # What a weather changes about the picture settings: a factor and an amount for the sunlight's factor. An id starts
        # with 0 for the Mojave's file and with another number for the plugin's own, as the plugin lists its masters.
        shifts = {}
        for file in dict.fromkeys(("FalloutNV.esm", name)):
            for form, record in records(f"{sys.argv[1]}/{file}", b"IMAD"):
                pair = [struct.unpack_from("<2f", record[key])[1] if key in record else default for key, default in ((b"\x0bIAD", 1.0), (b"KIAD", 0.0))]
                shifts[form] = pair
        for form, record in sorted((form & 0xFFFFFF, record) for form, record in records(path, b"WTHR")):
            editor = record[b"EDID"].rstrip(b"\0").decode("cp1252")
            # The Mojave's file still holds the weathers of Fallout 3, which nothing in this game uses.
            if number == 0 and not editor.startswith(("NV", "HV")):
                continue
            fog, colours = struct.unpack("<6f", record[b"FNAM"][:24]), record[b"NAM0"]
            shown = [int.from_bytes(colours[24 * kind + 4:24 * kind + 7], "big") for kind in (1, 4, 3)]
            factor, amount = shifts.get(int.from_bytes(record.get(b"\x01IAD", b"")[:4], "little"), (1.0, 0.0))
            light = bright(shown[2]) + 0.7 * bright(shown[1]) * (DIMMERS.get(name, DIMMER) * factor + amount)
            values = [f"{v:g}" + ("." if f"{v:g}".lstrip("-").isdigit() else "") + "f" for v in fog]
            day, night = ("{ " + ", ".join(values[i] for i in which) + " }" for which in ((0, 1, 4), (2, 3, 5)))
            lines.append(f"{{ {number}, 0x{form:06X}, {day}, {night}, 0x{shown[0]:06X}, 0x{shown[1]:06X}, {light:.2f}f }},  // {editor}")
    out = sys.argv[2] if len(sys.argv) > 2 else __file__.replace("tools/fnv/weather_table.py", "src/trace/fnv_weathers.inc")
    open(out, "w").write("\n".join(lines) + "\n")
    print(len(lines) - 2, "weathers in", out)


if __name__ == "__main__":
    main()
