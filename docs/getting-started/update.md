# Update

The wrapper (`d3d9.dll`), the engine monitor (`fnv_remix_nvse.dll`) and the
RTX Remix runtime and bridge work only as a set from the same release: the
wrapper compares the plugin's build with its own, and it needs the bridge
client and server from the same build. Always update all of them together.

1. Close the game.
2. If you changed settings, note which ones. Settings changed in the Remix
   menu's **Host Settings** tab are saved in `remix-comp.ini`.
3. Install the new release over the old one, replacing every file,
   `remix-comp.ini` included. With Vortex or Mod Organizer 2, install the new
   version and let it replace the old one. For a manual install, follow
   [Install](install.md) again.
4. Start the game and set your changes again in the Remix menu (**Alt+X**,
   **Host Settings** tab).

Take the new `remix-comp.ini` rather than keeping or merging your old one: new
releases change defaults and add options, and an old file would keep the old
values. The [settings reference](../settings/reference.md) lists every option
with its current default.
