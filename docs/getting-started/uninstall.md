# Uninstall

New Vegas RTX changes the game's graphics settings only in memory while it
runs; the game's own INI files are not changed, so there is nothing to
restore.

With a mod manager, disable or remove the New Vegas RTX mod (and, with Mod
Organizer 2 and Root Builder, its game-folder files).

For a manual install, delete the files the [install steps](install.md) added:

- In the game folder (next to `FalloutNV.exe`): `d3d9.dll`,
  `d3d9_remix.dll`, `NewVegasRTX-Reporter.exe`, `remix-comp.ini`, and the rest
  of the RTX Remix runtime and bridge files.
- In `Data\NVSE\Plugins\`: `fnv_remix_nvse.dll` and `fnv_remix_nvse.ini`.
- The `Data\Config\NewVegasRTX\` folder (scope lens entries).
- Optionally the `rtx-remix\` folder in the game folder, which holds the
  logs and bug-report zips.

!!! note "TODO(user): list the runtime files"
    List the RTX Remix runtime and bridge files and folders a release installs
    into the game folder, so players know exactly what to delete.
