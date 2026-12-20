# Writing the docs

This website and wiki are built from the repository: the `docs/` folder, plus
parts of `README.md` and `CONTRIBUTING.md`. A change to the code and the docs
that describe it go in the same pull request, so the site always matches the
mod.

## The rule

Every change updates the docs that describe it, in the same pull request:

- **Options:** describe them in the comments of `remix-comp.ini` or
  `nvse_plugin/fnv_remix_nvse.ini`. The
  [settings reference](settings/reference.md) is generated from those
  comments, so they are the option docs.
- **Player-facing behaviour:** update `README.md` or the page under `docs/`
  that describes it.
- **Mod author features:** update the guides under "For mod authors".

Write for players and mod authors: say what a thing does and how to use it.

## How it is organised

- `mkdocs.yml` (repo root): site settings and the navigation (`nav:`). A new
  page must be added there, or the build fails.
- `docs/`: the pages. Pages that were in `docs/` before the site existed keep
  their place, so older links still work; new pages go in the section folders
  (`getting-started/`, `settings/`, `features/`, `troubleshooting/`,
  `developers/`).
- `README.md` stays the GitHub front page. Pages that cover the same ground
  include the README's section instead of copying it, with a line like
  `<!-- include: README.md | Installation -->`. Rename a README heading and
  the build tells you which page to fix.
- `docs/gen/`: the build hooks (`hooks.py`) and the settings reference
  generator (`ini_reference.py`). The generated page is never committed.
- `docs/PARKED.md` and `docs/MAINTAINING.md` (when the site goes live, and
  what to do then) are internal and not published.

## Preview

```sh
pip install -r docs/requirements.txt
mkdocs serve
```

Then open <http://127.0.0.1:8000/>. `mkdocs build --strict` runs the same
check as the pull request job: any broken link, missing anchor or page left
out of the navigation fails it.

## Publishing

The site is published from `main` by the `Pages` workflow
(`.github/workflows/pages.yml`), so it shows the released version. Pull
requests into `dev` or `main` run the strict build as a check.
