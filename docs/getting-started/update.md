# Update

The wrapper (`d3d9.dll`), the engine monitor (`fnv_remix_nvse.dll`) and the
RTX Remix runtime and bridge work only as a set from the same release: the
wrapper compares the plugin's build with its own, and it needs the bridge
client and server from the same build. Always update all of them together.

1. Close the game.
2. If you changed settings, note them or keep a copy of your
   `remix-comp.ini`. Settings changed in the Remix menu's **Host Settings**
   tab are saved in that file.
3. Install the new release the same way as the first time (see
   [Install](install.md)), replacing every file: the Remix runtime and bridge
   (with Remix's `d3d9.dll` renamed to `d3d9_remix.dll` again), `d3d9.dll`,
   `NewVegasRTX-Reporter.exe`, `remix-comp.ini`, the files in
   `Data\NVSE\Plugins\`, and the `Data\Config\NewVegasRTX\Scopes\` folder.
4. Set your changed settings again, in game or in the new `remix-comp.ini`.
   The [settings reference](../settings/reference.md) lists every option
   with its current default.

With a mod manager, install the new release over the old one, or remove
the old one first.

!!! note "TODO(user): confirm"
    Confirm whether players should keep their old `remix-comp.ini` when
    updating or always take the new one, and whether the release package
    already contains the renamed `d3d9_remix.dll`. Adjust steps 2 to 4 to
    match.
