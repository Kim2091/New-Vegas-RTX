# New Vegas RTX

New Vegas RTX is a free mod that makes Fallout: New Vegas render through
[RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix), NVIDIA's path
tracer for classic DirectX 9 games. It is open source (MIT licence) and
released on Nexus Mods.

[Download from Nexus Mods](https://www.nexusmods.com/newvegas/){ .md-button .md-button--primary }
[Install guide](getting-started/install.md){ .md-button }

!!! note "TODO(user): download link"
    The README has no Nexus Mods page for New Vegas RTX. Replace the
    download button's link above with the mod page.

<!-- TODO(user): a Discord invite, if there is one (the README has none). -->

## Screenshots

!!! note "TODO(user): screenshots"
    Add two or three screenshots here (PNG, under `docs/assets/`), for
    example `![Goodsprings](assets/goodsprings.png)`. The 1.0.0 vs 1.3.0
    comparisons in the promo folder are 5 to 10 MB each, too large for a
    page; export smaller copies first.

## Highlights

- **Path-traced lighting** from RTX Remix, fed by the game's own engine: the
  world, actors and lights come from the engine, not from guessed shader
  constants.
- **Engine lights** become Remix lights: placed lights, the scene's active
  lights and the Pip-Boy light.
- **Sun, moon and weather follow the game**: the sun and moon follow the
  in-game time, and the sky follows the current weather and its transitions.
- **Texture packs keep working**: normal maps with gloss and `_p` height maps
  are used for roughness and displacement.
- **[Path-traced scopes](features/scopes.md)**: aiming a scoped weapon keeps
  the world and the gun on screen, with a magnified lens drawn in the scope
  itself, and [vision modes](scope-vision-modes.md) where the scope has them.
- **Settings in game**: most options can be changed live in the Remix menu
  (Alt+X), see [Settings](settings/index.md).
- **Bug reports made easy**: every run is zipped with its logs, ready to
  attach to a report. See [Logs and bug reports](troubleshooting/logs.md).

## Requirements

- Fallout: New Vegas 1.4.0.525: Steam or GOG, or an Epic Games Store copy
  after the [Epic Games Patcher](https://www.nexusmods.com/newvegas/mods/81281).
- [xNVSE](https://github.com/xNVSE/NVSE) 6.4.8 or newer.
- An RTX Remix capable GPU and driver.

Details: [Requirements](getting-started/requirements.md).

## Quick install

1. Make sure you meet the requirements above, with xNVSE installed.
2. Download New Vegas RTX from Nexus Mods.
3. Follow the [install steps](getting-started/install.md) and the setup
   checklist there.
4. Start the game. Open the Remix menu with **Alt+X**.

Renderer mods such as ENB, ReShade, shader replacers and New Vegas Reloaded
are not supported: see [Incompatible mods](INCOMPATIBLE_MODS.md).
