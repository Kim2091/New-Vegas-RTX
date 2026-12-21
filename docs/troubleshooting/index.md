# Troubleshooting & FAQ

When something goes wrong, the logs say why. They are in `rtx-remix\logs\`
in the game folder; Mod Organizer 2 users find the bug-report zips in MO2's
Overwrite folder. See [Logs and bug reports](logs.md).

## The game looks like vanilla; Remix doesn't start

Open `rtx-remix\logs\remix-comp.log` and look for the line
`[Proxy] Loaded Remix bridge: d3d9_remix.dll`. Without it the wrapper could
not load the bridge and fell back to the system `d3d9.dll`. Check that Remix's
`d3d9.dll` was renamed to `d3d9_remix.dll` and sits next to `FalloutNV.exe`
and the wrapper's `d3d9.dll` (see [Install](../getting-started/install.md)).

## The world draws, but engine features are off

Without the engine monitor (`fnv_remix_nvse.dll` in `Data\NVSE\Plugins\`)
the wrapper still draws, but scene-graph statics, the stable render origin,
the live Pip-Boy background and cut detection are off. The `[NvseLink]` lines
in `remix-comp.log` say why. The plugin must come from the same release as
`d3d9.dll`, and xNVSE 6.4.8 or newer must be installed.

## My copy of the game isn't supported

Only `FalloutNV.exe` 1.4.0.525 is supported (Steam or GOG). An Epic Games
Store copy must be run through the
[Epic Games Patcher](https://www.nexusmods.com/newvegas/mods/81281) first.
On any other executable the engine hooks are switched off.

## The game runs out of memory with a large mod list

With NVTF, set `bUseDefaultPoolForTextures = 1` under `[DirectX]` and
`bModifyDirectXBehavior = 1` under `[Main]` in
`Data\NVSE\Plugins\nvtf.ini`. See the setup checklist in
[Install](../getting-started/install.md).

## The Host Settings tab is empty

It needs the Remix runtime and bridge from the New Vegas RTX release;
`remix-comp.log` says why the tab stayed empty.

## Aiming a scope shows a black circle

A black circle with the reticle dots in the middle of the screen, while the
rest of the world looks normal, comes from **Viewmodel Shake Fix**
(`ViewmodelShakeFix.dll`). Turn it off. See the
[incompatible mods](../INCOMPATIBLE_MODS.md) list.

## Every weapon keeps the game's own scope

When no scoped weapon gets the path-traced scope, open
`rtx-remix\logs\remix-comp.log` (MO2: in overwrite) and search for
`[Scopes]`:

- `hooks skipped ([Scopes] PathTraced=0)`: path-traced scopes are off in
  `remix-comp.ini`. Set `PathTraced=1` under `[Scopes]` (or turn on
  "Path-traced scopes" in Host Settings) and restart the game. Turning it off
  in Host Settings saves the setting, so it stays off at the next start.
- `hooks skipped (the code is patched by another module)`: another mod
  changes the aiming or zoom code. The lines just above name the DLL.
- `this Remix runtime does not draw lenses`: the Remix runtime is not the one
  from the New Vegas RTX release. Install the release's `.trex` folder again.
- No `[Scopes]` line about lenses at all: check that `FallbackCamera=1` under
  `[RemixApi]`; the scope needs it.

## A modded weapon keeps the game's own scope

See [Custom scope profiles](../custom-scope-profiles.md), which explains
what to check and how to give the weapon a lens.

## Something looks wrong with another mod installed

Check the [incompatible mods](../INCOMPATIBLE_MODS.md) list. The wrapper also
names known renderer mods in its in-game notice and log.

## Known limitations

<!-- include: README.md | Known limitations -->

## Still stuck?

Ask on the [Discord](https://discord.gg/X6HHRGFCex), or [report a bug](logs.md#reporting-a-bug) with
the newest zip from `rtx-remix\logs\archive`.
