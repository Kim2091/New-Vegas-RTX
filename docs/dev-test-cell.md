# Developer test cell

`tools/test_cell` generates "New Vegas RTX Dev Test Cell", a developer mod with a
shooting range for scope and aim work, an item hall that holds every item of the
loaded plugins, and a tone mapping yard with known albedos, emissive steps and
material samples. It is built locally from the generator and your own
`FalloutNV.esm`; it is not part of the player release.

The generator reads `FalloutNV.esm` only to look up the form IDs of a few vanilla
forms by EditorID (markers, the climate, a clear weather, water and an image
space). The plugin names those forms by ID; it copies no Bethesda mesh, texture
or record. Every mesh, texture and the font are the generator's own.

## Requirements

- Python 3 with `numpy` and `xxhash` (to build it), and `pxr` (optional: the
  self test then also opens the Remix mod).
- In the game: xNVSE 6 or later and JIP LN NVSE Plugin (the item hall, pads and
  impact readout run as a JIP script-runner script). JohnnyGuitar is not needed.
- Mod Organizer 2 with Root Builder for the Remix mod part (`Root\`), or copy
  `Root\rtx-remix` into the game folder by hand.

## Build

From the repository root:

```bat
python tools\test_cell\build.py --game "C:\Games\Fallout New Vegas" --out build\test_cell
python tools\test_cell\selftest.py --game "C:\Games\Fallout New Vegas"
```

`build.py` prints a summary line with the counts of records, references, meshes,
textures and `mat_` overrides. `--spike` writes only one small room (a floor, a red
block, an 18% gray panel and two lights) for checking a new machine or engine
setup quickly. `--no-collision` writes every mesh without its own Havok collision, so
the cell loads even if that part fails on some setup (nothing then stops the player
or bullets). The output folder is emptied on every build (it holds a marker
file; a folder without one is refused).

The output is an MO2 mod folder:

```
NVRTXDevTestCell.esp
meshes\NVRTX\TestCell\*.nif
textures\NVRTX\TestCell\*.dds
nvse\plugins\scripts\gr_NVRTXTestCell.txt
Config\NewVegasRTX\AimCheck\impacts.txt         (empty: the impact log)
Root\rtx-remix\mods\NVRTXTestCell\mod.usda
Root\rtx-remix\mods\owners\mat_*
layout.json                                     every target, patch, pad and material
```

## Install

1. In MO2, create an empty mod named "New Vegas RTX Dev Test Cell" and copy the
   output folder's contents into it (or build straight into that folder with
   `--out`).
2. Enable it and its plugin `NVRTXDevTestCell.esp`. Root Builder deploys
   `Root\rtx-remix` next to `FalloutNV.exe`.
3. Start the game through NVSE. `jip_ln_nvse.log` must not list
   `gr_NVRTXTestCell.txt` under `[SCRIPT RUNNER]` errors.
4. In the console: `coc NVRTXTestRange` for the range, `coc NVRTXTestYard` for the
   yard.

The script reports each step to the console (`NVRTX test cell: ...`) and appends it
to `Data\Config\NewVegasRTX\AimCheck\testcell.log`: the version check, how many
crates and pads resolve and got handlers, each activation, the forms found per type
and the items added per crate. Build with `--no-diagnostics` to leave that out.

Don't keep saves made in the cell: the crates stay filled in them and the lights
and time settings stay as you left them.

## The range (`NVRTXTestRange`)

An interior, so the whole 1 km lane loads at once. 70 game units are 1 m. +Y is
north, down the main lane.

- **Bench** at the origin: a plate with foot outlines and an arrow down the lane,
  an `XMarkerHeading` at the stand point, and rests at standing (1.3 m) and
  crouching (0.8 m) heights. The floor ends 3 m ahead behind a low rail, so the
  lines of sight to the low targets clear it.
- **Ground**: 18% gray slabs under the whole range, from behind the item hall to past
  the 1000 m target and over the compass area, with a lighter stripe and a "100 M"
  label every 100 m. The low off-axis targets stand in a trench along the main lane,
  so the lines of sight to them clear the ground. The cell has no water.
- **Main lane**: targets at 5, 10, 25, 50, 100, 150, 200, 300, 500 and 1000 m, 1.5 m
  above the floor (the largest faces higher, so they clear the ground). Each face is 20 x 20 mrad at its distance, with a line every
  1 mrad, heavier lines every 5, rings at 1, 2, 5 and 10 mrad and a 0.2 mrad center
  dot. The label over each face gives the distance and what one square is there
  (1 mrad: 10 cm at 100 m). Faces glow faintly and each has its own light.
- **Off-axis set** at 100 m: targets 5 and 10 degrees left and right, and 5 and 10
  degrees up and down.
- **Compass bench** 120 m east and 60 m south of the main bench, with 50 m lanes
  south, east, west and north-east, so every heading quadrant gets fired in.
- **Item hall** behind the bench: 21 crates in two rows, each under its label.
- **Pads** (walk up and activate): to the tone yard, to the compass bench, snap to
  the bench, precision mode, clear the impact log, 500 rounds for the held weapon,
  install or remove the held weapon's mods. The compass bench has a pad back.

### The item hall

The first time you open an empty crate, every empty crate is filled from the
forms of all loaded plugins (nothing is listed in the plugin itself), skipping
unplayable and nameless ones:

| Crate | Holds |
|---|---|
| Pistols, Rifles, Automatic, Energy pistols, Energy rifles | Weapons of that weapon type |
| Shotguns | Pistols, rifles and automatics firing more than one projectile |
| Heavy / launchers | Two-handed handle weapons and launchers |
| Explosives / thrown | Grenades, mines and thrown weapons |
| Melee, Unarmed | Melee and hand-to-hand weapons |
| Scoped weapons | Weapons with a scope or a scope mod (effect 14), with their three mods and 500 rounds |
| Weapon mods, Ammo | All of them |
| Armor, Headgear | Armor, split by equip type (head wear) |
| Chems / medicine, Food / drink | Aid items, split by equip type |
| Misc, Keys / notes / books, Currency / cards | Misc items; keys, notes and books; chips, caravan cards and money |
| By plugin | Filled from the "Choose plugin" pad beside it |

The **Choose plugin** pad shows the loaded plugins, eight to a page; the one you
pick replaces the "By plugin" crate's contents with every item that plugin adds.

## Aim check

What "accurate" means: with precision mode on and the aim-in settled, a weapon's
lens is accurate when the **mean of 5 impacts** lies within **0.25 mrad** of the
lens axis on the 25, 100 and 200 m lanes (2.5 cm at 100 m), and within
**0.5 mrad** on the off-axis and compass lanes.

Every hit on a target shows a readout such as
`MAIN 100  R 3.1 cm  U -0.8 cm  (0.31 / -0.08 mrad)`: the impact's offset from the
target's center in the plane facing the bench, right and up. The script also
appends the impact to `Data\Config\NewVegasRTX\AimCheck\impacts.txt`.

With `[Scopes] AimCheck=1` in `remix-comp.ini` (or "Aim check" in the Scopes
panel), the wrapper pairs each shot aimed through a lens with its impact and logs:

```
Scopes: aim check: WeapHuntingRifle mods 1 realistic target 0A00083C 100.0 m | lens R +0.120 U -0.050 mrad (+1.2 / -0.5 cm) | shot R +0.400 U -1.100 mrad (+4.0 / -11.0 cm) | bar 0.25 PASS
```

- **lens**: the impact's offset from the lens axis the wrapper sent (from the
  scope's objective along its axis). This is the number the pass bar applies to.
- **shot**: the offset from the shot ray as the engine fired it. The difference
  between the two is a lens error; what they share is the engine's own spread
  and drop.
- The Scopes panel's "Aim check results" row shows the last eight.

Per weapon:

1. Equip it, stand on the bench, activate **Precision mode** (no spread, full
   condition; it switches off when you change weapons) and **Ammo**.
2. Aim through the lens, wait for the aim-in to settle, and fire 5 shots at the
   centers of the 25, 100 and 200 m targets, one off-axis target and one compass
   lane.
3. Run `python tools\test_cell\aim_report.py "<game>\rtx-remix\logs\remix-comp.log"`.
   It prints one row per weapon, mods and target: the mean and worst lens offset,
   the mean shot offset and PASS or FAIL for the last 5 shots (`--csv` writes the
   rows to a file).

Limits:

- It measures the axis the wrapper sends, not the pixel the runtime draws the
  reticle on: reticle parallax and a rendering offset are checked by eye on the
  target's grid.
- Weapons that fire more than one projectile, VATS shots and shots before the
  aim-in settles are logged as skipped.
- Bullets may not reach the far targets (weapon and projectile range limits). The
  far targets still serve the rangefinder and magnification.
- Impacts pair with the newest unpaired shot of the last 5 s; fire one shot at a
  time.

## The tone yard (`NVRTXTestYard`)

Its own worldspace (`NVRTXTestYardWorld`) with the vanilla default climate, one
cell, floored with 18% gray, and no water. North is +Y.

- **Sunlit wall** facing south (north edge of the yard) and the **same patches on
  a wall facing north** (south edge, lit by the sky only). Each patch is 1 m square
  with a label under it giving its linear albedo and the sRGB codes its texture
  holds. Rows: primaries, secondaries, white and black, the gray ramp (2, 3, 5, 9,
  18, 36, 50, 72, 90 and 97%; 3 and 97% guard the ends), the 24-patch chart, skin
  and foliage swatches, hues at three saturations, near-white and near-black
  steps.
- **Emissive wall** facing north under a canopy (east side): white, red, green and
  blue panels at 0 to 12 EV in 1-stop steps, labeled with the stop.
- **Sample plinths** (middle): spheres with roughness 0.1 to 1.0, metallic 0 to 1
  at roughness 0.3, gold, copper, aluminum and iron, clear, green and amber glass,
  an 18% gray and a 90% white sphere, and a mirror panel.
- **Dark room** (west side): a closed building entered from the south through a
  corridor that turns into it, so no sky reaches the inside. It holds the gray
  ramp and the chart, and a light box of four lights (white, warm, cool,
  saturated red), off at load, each with a button.
- **Pads**: back to the range, noon, sunset, midnight, clear weather, freeze time.

### Exact values: the Remix mod

Without the Remix mod the yard still works: each patch's albedo is its texture,
roughness follows the mesh's glossiness, and the game's glow is 8-bit, so the
emissive steps below about 2^-8 of full disappear. With `Root\rtx-remix\mods\
NVRTXTestCell` installed, every patch, sample and panel has its own material
(`mat_<hash>`, the hash of the texture only that object uses), with constant
values:

| Kind | Material |
|---|---|
| Patches | `AperturePBR_Opacity`, albedo = the patch's linear value, roughness 1, metallic 0 |
| Roughness and metal samples | The roughness and metallic given on the label |
| Glass | `AperturePBR_Translucent`, the transmittance color, IOR 1.5 |
| Emissive panels | Black albedo, emission on, intensity 1/64 x 2^stop |

Enhancements > Mod Conflicts lists `NVRTXTestCell` with 179 materials.

### Runtime options the yard is for

- `rtx.tonemap.*`: tone mapping on or off, exposure bias, grade presets, HDR paper
  white and peak.
- `rtx.autoExposure.*`: walk from the sunlit yard into the dark room and watch the
  adaptation.
- `rtx.hostCalibration.lightsEv` and `.emissiveOffsetEv`: the light box and the
  emissive wall.

What to look for: at noon with default settings the sunlit gray ramp rises
monotonically with no clipped step and 18% reads as middle gray; the emissive
steps rise evenly until the tone curve rolls them off; the dark room adapts
without a loading screen. Emissive panels light the scene little under the path
tracer; real lighting comes from the lights.

## Gates for a new setup

The `--spike` build settles four things in one session before anything else is
trusted: the plugin and meshes load (and the GECK opens the plugin without an
error), the generator's own Havok box collision holds the player and stops
bullets, the texture hash in the Remix texture picker equals the one in
`layout.json`, and the patches look flat under the path tracer.

## Patch tables

The values each patch texture holds and its Remix hash, as this generator writes
them (`layout.json` has the same data). The chart's cyan is outside sRGB and its
red channel is clipped to 0.

**basic**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| red | 1.0000 0.0000 0.0000 | 255 0 0 | 0A195602F0477AEA |
| green | 0.0000 1.0000 0.0000 | 0 255 0 | 4A7E264FB28F6E6A |
| blue | 0.0000 0.0000 1.0000 | 0 0 255 | 8BB38D39EA11663C |
| cyan | 0.0000 1.0000 1.0000 | 0 255 255 | D3A9D03DB48F0502 |
| magenta | 1.0000 0.0000 1.0000 | 255 0 255 | 772F5CAF8E4D05C9 |
| yellow | 1.0000 1.0000 0.0000 | 255 255 0 | D2B9FB7ACC94E684 |
| white | 1.0000 1.0000 1.0000 | 255 255 255 | 1973F5555459B25E |
| black | 0.0000 0.0000 0.0000 | 0 0 0 | 049031BDD5D23C52 |

**gray**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| gray 2% | 0.0203 0.0203 0.0203 | 39 39 39 | C2D03624C2C12BCB |
| gray 3% | 0.0296 0.0296 0.0296 | 48 48 48 | 570B3EB5EDB29569 |
| gray 5% | 0.0497 0.0497 0.0497 | 63 63 63 | 3AED90A3CA4BD07D |
| gray 9% | 0.0908 0.0908 0.0908 | 85 85 85 | 043432C1ADB08E0C |
| gray 18% | 0.1812 0.1812 0.1812 | 118 118 118 | 9EB693F1F0E48F45 |
| gray 36% | 0.3613 0.3613 0.3613 | 162 162 162 | 1BBE3C0C6F55AF30 |
| gray 50% | 0.5029 0.5029 0.5029 | 188 188 188 | 97F73E51557401A0 |
| gray 72% | 0.7231 0.7231 0.7231 | 221 221 221 | 7D6C703C1C54AB23 |
| gray 90% | 0.8963 0.8963 0.8963 | 243 243 243 | 0B8EC1865F779D8C |
| gray 97% | 0.9734 0.9734 0.9734 | 252 252 252 | F7D03203EC453CB6 |

**chart**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| dark skin | 0.1746 0.0782 0.0529 | 116 79 65 | 86022228B4C04E0D |
| light skin | 0.5583 0.2789 0.2122 | 197 144 127 | CFB3FE72A81C857D |
| blue sky | 0.1046 0.1878 0.3278 | 91 120 155 | 24225FE2A31555E9 |
| foliage | 0.1046 0.1500 0.0513 | 91 108 64 | 8FB33E1A655AF339 |
| blue flower | 0.2270 0.2122 0.4287 | 131 127 175 | 6CA69DF8B34B9415 |
| bluish green | 0.1144 0.5089 0.4125 | 95 189 172 | 6F297483D9680CF9 |
| orange | 0.7454 0.2016 0.0296 | 224 124 48 | 9F7495970CCE3DB8 |
| purplish blue | 0.0595 0.1022 0.3864 | 69 90 167 | D14BE9BF32563F20 |
| moderate red | 0.5583 0.0802 0.1144 | 197 80 95 | 24F1834A4C405B1D |
| purple | 0.1095 0.0423 0.1384 | 93 58 104 | 729712BEAA6A40E2 |
| yellow green | 0.3325 0.4969 0.0423 | 156 187 58 | EA0A8037C306E4EF |
| orange yellow | 0.7682 0.3564 0.0203 | 227 161 39 | AFB1C92B564226B0 |
| blue | 0.0212 0.0482 0.2831 | 40 62 145 | 6029C6380403A78E |
| green | 0.0467 0.2918 0.0612 | 61 147 70 | 9BB0A1728CEF1ABE |
| red | 0.4452 0.0369 0.0409 | 178 54 57 | 878747EDA85A791C |
| yellow | 0.8388 0.5711 0.0048 | 236 199 15 | 88D01AD5A855150C |
| magenta | 0.5210 0.0782 0.2874 | 191 79 146 | 3406FA1483A09B14 |
| cyan | 0.0000 0.2346 0.3763 | 0 133 165 | F8C1DD81AABE749A |
| white 9.5 | 0.8796 0.8879 0.8308 | 241 242 235 | 28A74BF4AB8F6FAA |
| neutral 8 | 0.5841 0.5906 0.5841 | 201 202 201 | 1E404BFACE0FF818 |
| neutral 6.5 | 0.3564 0.3663 0.3663 | 161 163 163 | 0AA3B23A86D25FD3 |
| neutral 5 | 0.1912 0.1912 0.1912 | 121 121 121 | 4EA6AA6C8F6907AF |
| neutral 3.5 | 0.0865 0.0887 0.0908 | 83 84 85 | 9473AE2B6D4C7587 |
| black 2 | 0.0319 0.0319 0.0319 | 50 50 50 | 88793FEAC816D27F |

**skin**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| skin pale | 0.8796 0.6308 0.5149 | 241 208 190 | EF12A3991D6C4CF8 |
| skin light | 0.7454 0.4125 0.2623 | 224 172 140 | 2C9F18E8C1A8ED3F |
| skin medium | 0.5647 0.2384 0.1170 | 198 134 96 | 66BBC058DD88C169 |
| skin tan | 0.3564 0.1329 0.0612 | 161 102 70 | 3587AB7887DDED83 |
| skin dark | 0.1559 0.0578 0.0273 | 110 68 46 | D93976605936FDF2 |
| skin deep | 0.0545 0.0212 0.0116 | 66 40 28 | 8AAC24F61B463338 |

**foliage**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| leaf young | 0.1878 0.3515 0.0452 | 120 160 60 | 63A0B67836AB6021 |
| leaf mature | 0.0612 0.1274 0.0212 | 70 100 40 | DF12538752947834 |
| leaf dark | 0.0212 0.0452 0.0116 | 40 60 28 | 841F29F42A40940A |
| dry grass | 0.4564 0.3515 0.1274 | 180 160 100 | AAEB849B09BE95A2 |
| desert scrub | 0.2232 0.2232 0.1144 | 130 130 95 | B93C77AD3D78E3EF |
| bark | 0.1022 0.0612 0.0382 | 90 70 55 | 7298C6B48B2E00EC |

**hue**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| hue 0 s100 | 1.0000 0.0000 0.0000 | 255 0 0 | 75B9BE51F4805A44 |
| hue 30 s100 | 1.0000 0.2159 0.0000 | 255 128 0 | 63F3AB1CE48EB7EA |
| hue 60 s100 | 1.0000 1.0000 0.0000 | 255 255 0 | 0B28B3AC4FEB21A1 |
| hue 90 s100 | 0.2159 1.0000 0.0000 | 128 255 0 | 9875AF1F99060688 |
| hue 120 s100 | 0.0000 1.0000 0.0000 | 0 255 0 | 41DF04F3F5BA6C6E |
| hue 150 s100 | 0.0000 1.0000 0.2159 | 0 255 128 | D82A56E8AA7CC521 |
| hue 180 s100 | 0.0000 1.0000 1.0000 | 0 255 255 | 10637D5A3F96C3AC |
| hue 210 s100 | 0.0000 0.2159 1.0000 | 0 128 255 | B9E82BB03DE05EA8 |
| hue 240 s100 | 0.0000 0.0000 1.0000 | 0 0 255 | 385989F96700655D |
| hue 270 s100 | 0.2159 0.0000 1.0000 | 128 0 255 | 537F21FE4B53E8D9 |
| hue 300 s100 | 1.0000 0.0000 1.0000 | 255 0 255 | A704B6618C42649B |
| hue 330 s100 | 1.0000 0.0000 0.2159 | 255 0 128 | 8B7F2FC83860C3A9 |
| hue 0 s60 | 1.0000 0.1329 0.1329 | 255 102 102 | E2DCCF37B749A105 |
| hue 30 s60 | 1.0000 0.4452 0.1329 | 255 178 102 | 6A70C86FFC1F4EFB |
| hue 60 s60 | 1.0000 1.0000 0.1329 | 255 255 102 | FEC937DB940DCC5A |
| hue 90 s60 | 0.4452 1.0000 0.1329 | 178 255 102 | 0472A13ECB598732 |
| hue 120 s60 | 0.1329 1.0000 0.1329 | 102 255 102 | 7F5BB9F6A964A980 |
| hue 150 s60 | 0.1329 1.0000 0.4452 | 102 255 178 | 045C7BBED0018C66 |
| hue 180 s60 | 0.1329 1.0000 1.0000 | 102 255 255 | B79CAC76D4895BC1 |
| hue 210 s60 | 0.1329 0.4452 1.0000 | 102 178 255 | 222753649EFB9B8D |
| hue 240 s60 | 0.1329 0.1329 1.0000 | 102 102 255 | A1821F1D3021BDBC |
| hue 270 s60 | 0.4452 0.1329 1.0000 | 178 102 255 | 00981E870A913AF8 |
| hue 300 s60 | 1.0000 0.1329 1.0000 | 255 102 255 | CB1B5140F3B9C64A |
| hue 330 s60 | 1.0000 0.1329 0.4452 | 255 102 178 | 61BA01D598B7BDE3 |
| hue 0 s30 | 1.0000 0.4452 0.4452 | 255 178 178 | 107066D49F119928 |
| hue 30 s30 | 1.0000 0.6939 0.4452 | 255 217 178 | 5A5D8996D59816B2 |
| hue 60 s30 | 1.0000 1.0000 0.4452 | 255 255 178 | E09A980403747A6B |
| hue 90 s30 | 0.6939 1.0000 0.4452 | 217 255 178 | FC3F1C5F28781A44 |
| hue 120 s30 | 0.4452 1.0000 0.4452 | 178 255 178 | 35ADBCA1A745D036 |
| hue 150 s30 | 0.4452 1.0000 0.6939 | 178 255 217 | DA0030510F6ACFD9 |
| hue 180 s30 | 0.4452 1.0000 1.0000 | 178 255 255 | D330F5E7EFAB550B |
| hue 210 s30 | 0.4452 0.6939 1.0000 | 178 217 255 | 5C2E04C868A78335 |
| hue 240 s30 | 0.4452 0.4452 1.0000 | 178 178 255 | 7B017FCA3E9A0B83 |
| hue 270 s30 | 0.6939 0.4452 1.0000 | 217 178 255 | 5BBAED1988815F57 |
| hue 300 s30 | 1.0000 0.4452 1.0000 | 255 178 255 | A0621845299FEA8E |
| hue 330 s30 | 1.0000 0.4452 0.6939 | 255 178 217 | 750F2D40672EFD3A |

**near white**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| white 235 | 0.8308 0.8308 0.8308 | 235 235 235 | 3324722EA5DCA936 |
| white 240 | 0.8714 0.8714 0.8714 | 240 240 240 | AA16C13F3D121B8E |
| white 245 | 0.9131 0.9131 0.9131 | 245 245 245 | 74ED967775B8036C |
| white 250 | 0.9560 0.9560 0.9560 | 250 250 250 | EDB87DE29EA5EA14 |
| white 253 | 0.9823 0.9823 0.9823 | 253 253 253 | BE7702B92EC944CA |
| white 255 | 1.0000 1.0000 1.0000 | 255 255 255 | 796E987C3B6BAD5F |

**near black**

| Patch | Linear R G B | sRGB | Texture hash |
|---|---|---|---|
| black 0 | 0.0000 0.0000 0.0000 | 0 0 0 | E087ED4CF97A07B8 |
| black 2 | 0.0006 0.0006 0.0006 | 2 2 2 | 7D6497FD18E420BE |
| black 5 | 0.0015 0.0015 0.0015 | 5 5 5 | FB90E97393F25E91 |
| black 10 | 0.0030 0.0030 0.0030 | 10 10 10 | AD44093C5DC98EA7 |
| black 15 | 0.0048 0.0048 0.0048 | 15 15 15 | D80802E599345D7B |
| black 20 | 0.0070 0.0070 0.0070 | 20 20 20 | 52A3473CBDFA7BFE |
