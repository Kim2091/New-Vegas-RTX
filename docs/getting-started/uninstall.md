# Uninstall

New Vegas RTX changes the game's graphics settings only in memory while it
runs; the game's own INI files are not changed, so there is nothing to
restore.

## With Vortex or Mod Organizer 2

Uninstall (or disable) New Vegas RTX in the mod manager, like any other mod.
With Mod Organizer 2 and Root Builder, that also takes its game-folder files
out. The logs and bug-report zips the game wrote while you played stay in
`rtx-remix\` (with Mod Organizer 2, in the Overwrite folder); delete them if
you don't need them.

## Manual install

Delete these from the game folder (next to `FalloutNV.exe`):

| File or folder | What it is |
|---|---|
| `d3d9.dll` | The New Vegas RTX wrapper |
| `d3d9_remix.dll` | The RTX Remix bridge |
| `.trex\` | The RTX Remix runtime (the whole folder) |
| `remix-shaders\` | The screen effects (the whole folder) |
| `rtx.conf` | RTX Remix settings for New Vegas |
| `dxvk.conf` | Runtime settings |
| `remix-comp.ini` | The wrapper's settings |
| `NewVegasRTX-Reporter.exe` | The bug-report tool |
| `rtx-remix\` | Weather presets, logs and bug-report zips (see below) |
| `README.md`, `INCOMPATIBLE_MODS.md`, `ThirdPartyLicenses-FNV.txt`, `VERSION.txt`, `vortex_override_instructions.json` | Release notes and licences |

And from the game's `Data` folder:

| File or folder | What it is |
|---|---|
| `Data\NVSE\Plugins\fnv_remix_nvse.dll` | The engine monitor (xNVSE plugin) |
| `Data\NVSE\Plugins\fnv_remix_nvse.ini` | Its settings |
| `Data\Config\NewVegasRTX\` | Scope, light and glow settings |

Folders you made yourself inside `rtx-remix\`, such as Remix mods
(`rtx-remix\mods\`) or captures (`rtx-remix\captures\`), are yours: keep or
delete them as you like. `rtx-remix\weather\` comes with the release, and
the game writes `rtx-remix\logs\` while you play.

!!! note
    `README.md` and `dxvk.conf` are common names. If another mod also put a
    file with that name in the game folder, check it is New Vegas RTX's before
    deleting it.

xNVSE is a separate mod: leave it installed if other mods need it.
