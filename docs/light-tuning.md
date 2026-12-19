# Light and emissive tuning

The path tracer lights a room differently from the game's own renderer. A
lamp the game shows as a soft pool on the floor can be a hot spot or a dim
glow once it is traced, and a glow map can outshine the lamp it belongs to.
Light tuning brings placed interior lights and emissive surfaces back to
vanilla's brightness and mood, with rule files made offline from the game's
data.

Status: new in 1.4.0 and on by default. The rules for the base game were
calculated from its data, so some rooms may still look too bright or too dark.
Set `Tuning` and `EmissiveTuning` to 0 for the plain lights.

## Options

| Option | Default | What it does |
|---|---|---|
| `[Lights] Tuning` | 1 | Applies the light rules: gains and moved positions for placed lights in interior cells. |
| `[Lights] TuningCellRules` | 0 | With `Tuning`, also applies the `[Cell]` gains. These are per-cell predictions until they are checked in game. They also scale that cell's emissive surfaces. |
| `[RemixApi] EmissiveTuning` | 1 | Applies the emissive rules to glow maps and unlit effects in interior cells. |
| `[Diagnostics] LightDump` | 0 | Writes a light dump once each interior cell has settled (see below). |
| `[Lights] Solo` | empty | Debug only. Starts with the solo filter set (see below). |

All of these apply live from Host Settings. Switching `Tuning`, `TuningCellRules`
or `EmissiveTuning` reads the rule files again, so an edited file is picked up.
`[Lights] IntensityPercent` still multiplies every light, tuned or not. The tuning
brings lights to vanilla's level at 100, so with tuning on and any other value the
log says so once.

### Scope

- Interior cells only, and only placed lights (lights placed in a cell, a
  lamp's own light included).
- Not tuned: effect lights (muzzle flashes, explosions, spells), the Pip-Boy
  light, and JIP LN NVSE's lights. JIP lights carry no distance falloff, so the
  runtime takes their brightness from their range instead.
- A reference created at run time (form ID `FF......`) gets the curve and its
  base form's rules, never a reference rule.
- A light from a plugin with no rule file gets the curve alone, or the curve
  plus its base's rules if its base form comes from a plugin that has a file.
- Emissive surfaces handled by the wrapper's own material path: glow maps and
  unlit effects. Particles, and surfaces that `rtx.conf` keeps on the D3D9
  route (`rtx.lightConverter`), are not tuned. Neither are additive surfaces,
  which the runtime makes emissive itself (`rtx.emissiveBlendOverrideEmissiveIntensity`).
- Emissives only on placed references that are not actors: statics, clutter,
  signs and the unlit effects on them. Actors, the first-person view and the
  Pip-Boy keep their glow at 1, so a carried glow does not change at a door.
  Glow maps that reach the runtime only through the draw-capture route are not
  tuned either.

## Rule files

For each loaded plugin, in load order, the wrapper reads:

```
Data\Config\NewVegasRTX\Lights\<plugin>.ini      e.g. Lights\FalloutNV.esm.ini
Data\Config\NewVegasRTX\Emissive\<plugin>.ini
```

A file for a plugin that isn't loaded is not read. Reads go through the game's
file system calls, so a mod manager's virtual folder works. A later plugin's
file overrides an earlier one rule by rule, so a patch for a lighting mod can
replace the rules for the lights it changes.

Keys are `<plugin>:<local form ID>`: the local ID is the low six hex digits,
without the load-order index, so a file works in any load order. The plugin
named in a key may be a master of the file's own plugin.

`;` and `#` start comment lines. A bad line is skipped and logged under
`[LightTuning]`, with its file and line number.

### Lights file

```ini
[Curve]
; Gain per light radius, interpolated log-log, flat past the ends.
Scale=0.6076
Points=32:1.0858 64:1.2346 128:1.6950 200:1.6129 256:1.6787 512:1.5636 1024:1.5800 2048:2.0737

[Base FalloutNV.esm:0695BE]
; BasementLightFillWarm
Class=fill
Expect=radius:200 colour:177,163,112 fade:1.250
Gain=1.0

[Ref FalloutNV.esm:0A46BC]
; EnclaveLightCrawlspace01 in HiddenValley02; pushed out of the geometry around it
Expect=base:0584D8 pos:4379,-1500,15386 radius:436
Offset=0.0,0.0,-12.0
Lamp=Dungeons\Office\Lights\OffRmLight01.NIF
Gain=0.85

[Cell FalloutNV.esm:11641C]
Expect=lights:12
Gain=1.10
```

A light's brightness is multiplied by:

```
Curve(static radius) x Scale x [Base] Gain x [Ref] Gain (x [Cell] Gain with TuningCellRules=1)
```

- **`[Curve]`** is global and comes only from the base game's file
  (`FalloutNV.esm.ini`). A `[Curve]` in any other plugin's file is ignored and
  logged. A `[Curve]` whose `Points` doesn't parse, or has no points, counts as
  unset, `Scale` included. The
  runtime turns every light's falloff into the same physical light, so one curve
  serves all plugins. "Static radius" means the radius the light had when it was
  first seen lit, until the next load or teleport, so a flickering or pulsing
  light keeps a steady gain.
- **`[Base <key>]`** is a LIGH base form. `Class` is one of `key`, `lamp`,
  `spot`, `fill`, `ambient`, `kicker`, `fire`, `fungus`, `neon`, `other`. It is
  used by the solo filter's groups and the light dump.
- **`[Ref <key>]`** is a placed light. `Offset` (world units) moves the light,
  for example out of the lamp mesh that buries it. `Lamp` names the fixture it
  was moved into; it is information only.
- **`[Cell <key>]`** is an interior cell. It applies only with
  `TuningCellRules=1`. The fingerprint is checked once, when the cell has
  settled, against its lit placed lights of radius above 0; the result holds
  until the next load or teleport, so lights culled or switched later don't
  turn the gain on and off. The cell's emissive gain is fixed at the same
  moment.

#### Expect: fingerprints

Every `[Base]`, `[Ref]` and `[Cell]` rule needs an `Expect` line. It describes
the light the rule was made for, so a rule is skipped when another mod has
changed that light. A rule with no `Expect` is not used.

| Section | Checked | Tolerance |
|---|---|---|
| `[Ref]` | `base:` the base form's local ID; `pos:` the reference's position; `radius:` the light's static radius | exact; 2 units; 1 unit |
| `[Base]` | `colour:` the light's colour (0-255); `fade:` its dimmer | 2 levels; 0.01. On an animated light (flicker, pulse) only the hue is checked: the colour divided by its brightest channel, within 0.03, because brightness and dimmer belong to the animation. `radius:` is written for reference only, because every placed light adds its own radius offset. |
| `[Cell]` | `lights:` the lit placed lights in the cell | exact, once after settle |

A `[Ref]` gain is not applied when its base form's `[Base]` fingerprint fails:
another mod has changed the light, so a cap made for the old one no longer
fits. The `[Ref]` offset still applies.

A rule that doesn't match is logged once, with what was expected and what was
found.

### Emissive file

```ini
[Route]
; Emissive intensity = Anchor x the light [Curve] Scale (FollowScale=1) x the route's value x the texture's Gain
Anchor=0.8117
FollowScale=1
Glow=1.0
Unlit=1.0

[Glow textures\clutter\vaultlamp01_g.dds]
Gain=0.5

[Unlit textures\effects\neonsign01.dds]
Gain=0.8
```

- **`[Route]`** is global, like `[Curve]`, and also comes only from the base
  game's file. `Glow` is the glow-map route: lit
  surfaces with a glow map, using `rtx.fnvProtocol.glowEmissiveIntensity`.
  `Unlit` is the unlit-effect route: unlit effects whose own texture is their
  glow, using `[RemixApi] UnlitEmissiveIntensity`. The factor multiplies those
  intensities.
- **`[Glow <path>]`** and **`[Unlit <path>]`** set a gain per texture. The path is
  relative to Data, in lower case with backslashes, starting `textures\`.
  Other spellings are normalised when the file is read. The rule also matches
  a texture mod's replacement at the same path. A texture rule needs
  `[TexturePacks] HeightMaps=1` (the default), whose hook records each texture's
  path. With `HeightMaps=0` the log says once that texture rules are not used.

## The light dump

`[Diagnostics] LightDump=1` writes every light the registry holds to
`rtx-remix\logs\lightdumps\cell-<id>-cut<n>.json`. For each light the dump records:

- its kind;
- its reference, base form and cell, both as `<plugin>:<local ID>` and as
  form IDs;
- its reference's position, rotation and scale;
- its world position as read and as sent;
- its colour, also as 0-255;
- its dimmer as read and as sent;
- its radius and static radius;
- its attenuation, animation flags, and lit and listed state;
- its asset key;
- whether tuning covers it, and its class and gain;
- the rules applied and those whose `Expect` failed, with the rule's file and
  lamp;
- whether the solo filter keeps it, and whether it was sent to a device slot.

The header records the cell, the camera and every option above. In game, the
dump checks the fingerprints and shows which rule each light got.

## The solo filter (debug)

The filter is set with `[Lights] Solo`. While
it is on, only the chosen lights are sent:

| Spec | Sent |
|---|---|
| `off` | everything (normal) |
| `base <plugin>:<id>` | the placed lights of that base form |
| `ref <plugin>:<id>` or `ref 0x<form ID>` | that one placed light |
| `group keylamp` | classes key, lamp, spot |
| `group fillambkick` | classes fill, ambient, kicker |
| `group rest` | every other light: fire, fungus, neon, other, unclassified, effect lights |
| `group emissives` | no lights: emissive surfaces only |

Classes come from the `[Base]` rules. The Pip-Boy light is never sent while the
filter is on. With any spec other than `group emissives`, the emissive surfaces
on the wrapper's routes are switched off. For a clean light-only capture, also
set `rtx.emissiveBlendOverrideEmissiveIntensity` to 0. The groups split all
light: with a linear capture
(`rtx.debugView.debugViewIdx=200`, before the tonemapper), keylamp +
fillambkick + rest + emissives add up to the full frame.

## Making the files

The files for `FalloutNV.esm` are generated by the lighting tools in the
Fallout RTX workspace (`deploy/testrun-fnv/tools/lighting/`), from the game's
data alone:

1. A cell database.
2. A light-to-floor visibility test through the cell's geometry.
3. An analytic model of vanilla's per-pixel lighting, which gives the curve and
   scale.
4. Lamp position fixes, which give the `Offset` rules.
5. An emissive census, which gives the route constants and texture gains.

A mod's own file can be written the same way, or by hand from the light dump.
