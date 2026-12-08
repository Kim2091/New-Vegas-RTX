"""MkDocs hooks for the New Vegas RTX site (listed under `hooks:` in mkdocs.yml).

1. The "Settings reference" page (settings/reference.md) is generated from the
   shipped ini files at every build (docs/gen/ini_reference.py). It is not a
   file in docs/; nothing generated is committed.

2. Pages can include a part of another Markdown file in the repo, so README.md
   and CONTRIBUTING.md stay the single source for what they cover:

       <!-- include: README.md | Installation -->
       <!-- include: README.md | Configuration | intro -->
       <!-- include: CONTRIBUTING.md -->

   The first field is a path from the repo root. The second is a heading of
   that file: its section is included, without the heading itself, up to the
   next heading of the same or a higher level ("intro" stops at the first
   subheading instead). Without a heading, the whole file is included.
   Subheadings move up so the section's children become level-2 headings.
   Badge lines ("[![...") are left out. Links to files under docs/, and
   `docs/page.md` written as code, become links to their pages; links to
   other repo files go to GitHub. A heading that no longer exists fails the build.
"""

import os
import posixpath
import re
import sys

from mkdocs.exceptions import PluginError
from mkdocs.structure.files import File

sys.path.insert(0, os.path.dirname(__file__))
import ini_reference  # noqa: E402

REFERENCE_URI = "settings/reference.md"
INCLUDE_RE = re.compile(r"^<!--\s*include:\s*(.+?)\s*-->[ \t]*$", re.M)
HEADING_RE = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
FENCE_RE = re.compile(r"^\s*(```|~~~)")
LINK_RE = re.compile(r"(\]\()([^)\s]+)(\))")
CODE_DOC_RE = re.compile(r"(?<!\[)`(docs/[\w./-]+\.md)`")


def _repo_root(config):
    return os.path.dirname(os.path.abspath(config.config_file_path))


def _blob_url(config, path):
    base = (config.repo_url or "").rstrip("/")
    return f"{base}/blob/main/{path}"


def on_files(files, config):
    try:
        content = ini_reference.render()
    except ini_reference.IniFormatError as e:
        raise PluginError(f"settings reference: {e}")
    files.append(File.generated(config, REFERENCE_URI, content=content))
    return files


def _section(lines, heading, intro, src):
    """Return the lines of `heading`'s section (without the heading) and its level."""
    in_fence = False
    start = level = None
    out = []
    for line in lines:
        if FENCE_RE.match(line):
            in_fence = not in_fence
        m = None if in_fence else HEADING_RE.match(line)
        if start is None:
            if m and m.group(2) == heading:
                start, level = True, len(m.group(1))
            continue
        if m and (intro or len(m.group(1)) <= level):
            break
        out.append(line)
    if start is None:
        raise PluginError(f"include: no heading '{heading}' in {src}")
    return out, level


def _shift_headings(lines, by):
    if by <= 0:
        return lines
    out = []
    in_fence = False
    for line in lines:
        if FENCE_RE.match(line):
            in_fence = not in_fence
        m = None if in_fence else HEADING_RE.match(line)
        if m:
            line = "#" * max(2, len(m.group(1)) - by) + " " + m.group(2)
        out.append(line)
    return out


def _rewrite_links(text, src_rel, page, config, docs_dir, root):
    page_dir = posixpath.dirname(page.file.src_uri)

    def repl(m):
        target = m.group(2)
        if re.match(r"^[a-z][a-z0-9+.-]*:", target, re.I) or target.startswith("#"):
            return m.group(0)
        path, _, anchor = target.partition("#")
        repo_path = posixpath.normpath(posixpath.join(posixpath.dirname(src_rel), path))
        abs_path = os.path.join(root, *repo_path.split("/"))
        if not os.path.exists(abs_path):
            raise PluginError(f"include: {src_rel} links to missing file {repo_path}")
        docs_rel = os.path.relpath(abs_path, docs_dir).replace(os.sep, "/")
        if not docs_rel.startswith("../") and docs_rel.endswith(".md"):
            new = posixpath.relpath(docs_rel, page_dir or ".")
        else:
            new = _blob_url(config, repo_path)
        if anchor:
            new += "#" + anchor
        return m.group(1) + new + m.group(3)

    text = LINK_RE.sub(repl, text)

    # `docs/page.md` written as code (README style) becomes a link to the page.
    def code_repl(m):
        rel = m.group(1)[len("docs/"):]
        if not os.path.isfile(os.path.join(docs_dir, *rel.split("/"))):
            return m.group(0)
        return f"[{m.group(0)}]({posixpath.relpath(rel, page_dir or '.')})"

    return CODE_DOC_RE.sub(code_repl, text)


def on_page_markdown(markdown, page, config, files):
    if page.file.src_uri == REFERENCE_URI:
        page.edit_url = _blob_url(config, "remix-comp.ini").replace("/blob/main/", "/edit/dev/")

    root = _repo_root(config)
    docs_dir = os.path.abspath(config.docs_dir)

    def repl(m):
        fields = [f.strip() for f in m.group(1).split("|")]
        src_rel = fields[0]
        heading = fields[1] if len(fields) > 1 else None
        intro = len(fields) > 2 and fields[2] == "intro"
        with open(os.path.join(root, src_rel), encoding="utf-8") as f:
            lines = f.read().splitlines()
        if heading:
            lines, level = _section(lines, heading, intro, src_rel)
            lines = _shift_headings(lines, level - 1)
        # Badge lines (Ko-fi, Patreon) belong on the GitHub front page only.
        lines = [l for l in lines if not l.startswith("[![")]
        text = "\n".join(lines).strip("\n")
        return _rewrite_links(text, src_rel, page, config, docs_dir, root)

    return INCLUDE_RE.sub(repl, markdown)
