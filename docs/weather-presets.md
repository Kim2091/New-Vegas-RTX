# Weather presets

The package ships the NUMOS sky presets in `rtx-remix/weather/`. This folder
of the repo, `assets/rtx-remix/weather/`, holds the same files, so changes to
them can be reviewed like code.

## What is here

| File | Where it comes from |
|---|---|
| `Clear`, `Fair`, `PartlyCloudy`, `Cloudy`, `Overcast`, `Haze`, `Fog`, `Storm`, `Drizzle`, `Altostratus` | NUMOS's own presets, as the 1.3.0 package shipped them (no bindings, no `.numos-presets-written` marker). |

The runtime writes `Cirrus.conf` itself when it is missing. No FNV weather
binds to it, so it is not shipped.

## How the files work

- Each file is one preset: any `rtx.atmosphere.*` key in rtx.conf syntax
  overrides that key while the preset shows. `x<value>` multiplies the
  player's own setting instead.
- `weather.bindings` lists the game weather ids the preset answers to. With
  `[Weather] BindPresets=1` (remix-comp.ini) the wrapper writes the class ids
  (`fnv.clear`, `fnv.storm`, ...) into the preset each class maps to at
  startup, and keeps every other id.
- The runtime writes a NUMOS preset only when its file is missing, and only
  once per folder (`.numos-presets-written`). So a changed preset reaches
  players only through a file in the package, never through a runtime update.
- Saving a preset in the Remix dev menu rewrites the whole file and drops its
  comments.

## Updating players' files

Unpacking a new package over an old one by hand replaces these files. Vortex
replaces them too, but may ask first about a file the player changed. A
player's own edits to a shipped preset are lost then; presets the player made
under a new name are kept.
