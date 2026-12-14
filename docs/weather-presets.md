# Weather presets

The package ships the NUMOS sky presets in `rtx-remix/weather/`. This folder
of the repo, `assets/rtx-remix/weather/`, holds the same files, so changes to
them can be reviewed like code.

## What is here

| File | Where it comes from |
|---|---|
| `Clear`, `Fair`, `PartlyCloudy`, `Cloudy`, `Overcast`, `Haze`, `Fog`, `Drizzle`, `Altostratus` | NUMOS's own presets, as the 1.3.0 package shipped them (no bindings, no `.numos-presets-written` marker). |
| `Storm` | NUMOS's Storm, retuned for 1.4.0 so it reads as a storm (see the comments in the file). |
| `DeadMoney_*`, `HonestHearts_*`, `OldWorldBlues_*`, `LonesomeRoad_*` (19) | One preset per story-DLC weather, made from the DLC's own weather records by `tools/weather/make_presets.py`. Each changed key has its reason as a comment. |

The runtime writes `Cirrus.conf` itself when it is missing. No FNV weather
binds to it, so it is not shipped.

## The DLC presets

- They bind by plugin-relative id, such as `DeadMoney.esm:0124C2` (the form ID
  without its load-order index), so they match in any load order. The wrapper
  reports that id with the weather's form ID and class (the DLC weather
  branch); without it the DLC presets stay unbound and the class presets show.
- Regenerate them after changing a base preset or a rule:
  `python3 -I tools/weather/make_presets.py assets/rtx-remix/weather assets/rtx-remix/weather "<game>/Data"`.
  The script reads the plugins only. Its header lists the rules R1 to R9.
- The fog's colour is `rtx.atmosphere.fogTint` (NUMOS 799e3b7 and later), so
  these presets need a runtime with that option. An older runtime ignores the
  key and shows the fog untinted.
- Dead Money's red-brown haze comes from four keys together: `fogTint` (the
  colour), `fogVisibilityMeters` (how thick), `fogAlbedo` (how bright, matched
  to the record's fog brightness) and, where the haze is thickened,
  `aerosolTint` (the distant haze). `airTint` and `sunIlluminance` warm the sky
  and the light that falls on the fog.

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
