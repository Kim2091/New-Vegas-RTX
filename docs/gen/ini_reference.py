"""Build the "Settings reference" page from the shipped ini files.

The comments in remix-comp.ini and nvse_plugin/fnv_remix_nvse.ini are the
documentation of every option. This script turns them into Markdown, so the
website always matches the ini files in the same commit. It is run by the
MkDocs hook (docs/gen/hooks.py) at every build, and the output is never
committed.

Standalone use (stdlib only):

    python docs/gen/ini_reference.py            # print the page
    python docs/gen/ini_reference.py -o out.md  # write it to a file

Layout the parser expects (it fails loudly on anything else, so a broken ini
fails the docs build):

    ; ===========        a banner: the text between two '; ====' lines is the
    ; Title              introduction of the section header that follows
    ; ===========
    [Section]
    ; comment            comment lines directly above a key describe the key
    Key=value
                         a comment block followed by a blank line is a note
                         printed where it stands
"""

import argparse
import os
import re
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

# (path in the repo, title, anchor prefix, where the file goes in the game)
INI_FILES = [
    ("remix-comp.ini", "remix-comp.ini", "",
     "the game folder, next to the wrapper's `d3d9.dll`"),
    ("nvse_plugin/fnv_remix_nvse.ini", "fnv_remix_nvse.ini", "nvse-",
     "`Data\\NVSE\\Plugins\\`, next to `fnv_remix_nvse.dll`"),
]

SECTION_RE = re.compile(r"^\[([A-Za-z0-9_]+)\]\s*$")
KEY_RE = re.compile(r"^([A-Za-z0-9_.]+)\s*=\s*(.*?)\s*$")
BANNER_RE = re.compile(r"^;\s*={4,}\s*$")
RULE_RE = re.compile(r"^-{4,}$")
# Lines that start their own block in a comment: "* note", "- note", "1 = on".
ITEM_RE = re.compile(r"^(?:[*-]\s+|-?\d+(?:\.\d+)?\s*=\s)")


class IniFormatError(ValueError):
    pass


def parse(path):
    """Return (intro_lines, sections). A section is a dict with name, intro
    (comment lines) and items: ("key", name, value, lines, follows_key) or
    ("note", lines). follows_key: the key's line comes right after another
    key's, with no comment or blank line between."""
    intro = []
    sections = []
    pending = []
    banner = None  # list while inside a banner, else None
    banner_text = []
    prev_key = False  # the previous line was a key

    def flush_note():
        if not pending:
            return
        if sections:
            sections[-1]["items"].append(("note", list(pending)))
        else:
            if intro:
                intro.append("")
            intro.extend(pending)
        pending.clear()

    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()

    for lineno, raw in enumerate(lines, 1):
        line = raw.strip()
        was_key, prev_key = prev_key, False
        if BANNER_RE.match(line):
            if banner is None:
                flush_note()
                banner = []
            else:
                banner_text = banner
                banner = None
            continue
        if line.startswith(";"):
            text = raw.lstrip()[1:]
            if text.startswith(" "):
                text = text[1:]
            text = text.rstrip()
            if RULE_RE.match(text.strip()):
                text = ""
            (banner if banner is not None else pending).append(text)
            continue
        if banner is not None:
            raise IniFormatError(f"{path}:{lineno}: unterminated '; ====' banner")
        if not line:
            flush_note()
            continue
        m = SECTION_RE.match(line)
        if m:
            name = m.group(1)
            if any(s["name"] == name for s in sections):
                raise IniFormatError(f"{path}:{lineno}: section [{name}] appears twice")
            sec_intro = list(banner_text)
            if sec_intro and pending:
                sec_intro.append("")
            sec_intro.extend(pending)
            sections.append({"name": name, "intro": sec_intro, "items": []})
            banner_text = []
            pending.clear()
            continue
        m = KEY_RE.match(line)
        if m:
            if not sections:
                raise IniFormatError(f"{path}:{lineno}: key before the first [section]")
            follows = was_key
            sections[-1]["items"].append(("key", m.group(1), m.group(2), list(pending), follows))
            pending.clear()
            prev_key = True
            continue
        raise IniFormatError(f"{path}:{lineno}: unrecognised line: {raw!r}")

    if banner is not None:
        raise IniFormatError(f"{path}: unterminated '; ====' banner at end of file")
    flush_note()
    return intro, sections


_MD_SPECIAL = re.compile(r"([\\`*_\[\]<>#|{}])")


def escape(text):
    return _MD_SPECIAL.sub(r"\\\1", text)


def comment_to_md(lines):
    """Comment lines -> Markdown blocks. Blank lines split paragraphs; item
    lines ("* x", "- x") become list items, "0 = x" lines start a paragraph;
    other lines join the paragraph or item above them."""
    blocks = []  # each: ["p" | "li", text, bullet indent or None]
    for line in lines:
        stripped = line.strip()
        if not stripped:
            blocks.append(None)
            continue
        indent = len(line) - len(line.lstrip())
        last = blocks[-1] if blocks else None
        if ITEM_RE.match(stripped):
            if re.match(r"[*-]\s", stripped):
                blocks.append(["li", re.sub(r"^[*-]\s+", "", stripped), indent])
            else:
                # "0 = ..." starts its own paragraph.
                blocks.append(["p", stripped, None])
        elif last is not None and (last[0] == "p" or indent > last[2]):
            # Joins the paragraph or item above; a "* item" only takes lines
            # indented deeper than its bullet.
            last[1] += " " + stripped
        else:
            blocks.append(["p", stripped, None])

    out = []
    prev = None
    for b in blocks:
        if b is None:
            prev = None
            continue
        text = escape(b[1])
        if b[0] == "li":
            if prev != "li":
                out.append("")
            out.append("- " + text)
        else:
            out.append("")
            # A paragraph must not start a list or heading by accident.
            text = re.sub(r"^(\d+)([.)])", r"\1\\\2", text)
            text = re.sub(r"^([+-])", r"\\\1", text)
            out.append(text)
        prev = b[0]
    return "\n".join(out).strip("\n")


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def code(value):
    if value == "":
        return "*(empty)*"
    fence = "``" if "`" in value else "`"
    return f"{fence}{value}{fence}"


def render_file(rel_path, title, prefix, location):
    intro, sections = parse(os.path.join(REPO_ROOT, rel_path))
    url = f"https://github.com/Kim2091/New-Vegas-RTX/blob/main/{rel_path}"
    out = [f"## {title} {{#{slug(prefix + title)}}}", ""]
    out.append(f"Goes in {location}. Source: [`{rel_path}`]({url}).")
    if intro:
        out += ["", comment_to_md(intro)]
    used = set()
    for sec in sections:
        name = sec["name"]
        sid = slug(prefix + name)
        out += ["", f"### \\[{name}\\] {{#{sid}}}"]
        if sec["intro"]:
            out += ["", comment_to_md(sec["intro"])]
        items = sec["items"]
        for i, item in enumerate(items):
            if item[0] == "note":
                out += ["", comment_to_md(item[1])]
                continue
            _, key, value, lines, _ = item
            nxt = items[i + 1] if i + 1 < len(items) else None
            if lines and nxt and nxt[0] == "key" and nxt[4]:
                # A comment above a run of keys describes the group: print it
                # above them, not as the first key's own description.
                out += ["", comment_to_md(lines)]
                lines = []
            kid = f"{sid}-{slug(key)}"
            n = 2
            while kid in used:
                kid = f"{sid}-{slug(key)}-{n}"
                n += 1
            used.add(kid)
            out += ["", f'<a id="{kid}"></a>`{key}` = {code(value)}']
            if lines:  # a key in a group, or without a comment, gets none
                desc = comment_to_md(lines)
                out.append(":   " + desc.replace("\n", "\n    ").replace("\n    \n", "\n\n"))
    return "\n".join(out)


def render():
    out = [
        "# Settings reference",
        "",
        "<!-- Generated by docs/gen/ini_reference.py from the shipped ini files."
        " Do not edit: change the comments in the ini files instead. -->",
        "",
        "Every option of New Vegas RTX, with its default value and the description"
        " from the ini file it lives in. This page is generated from the ini files"
        " at every site build, so it always matches the files in the release.",
        "",
        "Most `remix-comp.ini` options can also be changed in game, in the Remix"
        " menu's **Host Settings** tab: see [Configuring the mod](index.md).",
    ]
    for args in INI_FILES:
        out += ["", render_file(*args)]
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-o", "--output", help="write here instead of stdout")
    args = ap.parse_args()
    try:
        page = render()
    except IniFormatError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    if args.output:
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(page)
    else:
        sys.stdout.write(page)
    return 0


if __name__ == "__main__":
    sys.exit(main())
