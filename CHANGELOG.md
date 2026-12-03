# Changelog

## 1.3.0 (2026-12-03)

The 1.3.0 release candidates 1 to 3, released unchanged as 1.3.0. Runtime: `fnv/dev` 95efb23.

### New
- **Path-traced scopes** for every vanilla and DLC scoped weapon: aiming shows the magnified, path-traced world inside the scope glass instead of the flat 2D overlay. Presets in `Data/Config/NewVegasRTX/Scopes` set each weapon's lens, reticle, markings and vision modes. The lens is measured from the weapon mesh the game loaded, so mesh replacers that keep vanilla paths get a lens on their own scope.
- **Stealth fields:** the player and actors under Chameleon or a Stealth Boy render as clear glass (`[StealthField]`), where the game's screen-space shimmer never reached the path-traced image.
- **VRAM diagnostics:** a `[Lifetime]` line in the log shows which Remix objects and caches grow over a long session.

### Fixed
- Decals and sign overlays no longer draw as solid quads (#117): blended cutouts test at alpha 128, not the game's own low test.
- DXT1 decals and foliage cards keep their transparent texels instead of tracing as opaque black.
- Hair, brows and beards are cutouts tagged as hair cards, which fixes smeared or noisy strands.
- Pip-Boy: the screen is no longer washed out by the sun and lamps, and the Pip-Boy light's fake glow shell is gone.
- Gameplay is path traced again when the backbuffer size differs from `iSize W/H` (for example fullscreen on a desktop of another resolution).
- Animated textures on unlit meshes (such as the sonic emitter's wave) are no longer cut by a stale opacity mask.
- Grass churns less when its instances update in place.

### Runtime
- PT Performance mode and the Remix Plus trunk fixes, cheaper NUMOS clouds, the pause-menu VRAM leak fix, steady auto exposure, the BLAS pool fix, the draw-state texture leak fix, the ray reconstruction bias mask, emissive haze, bloom order and the visibility prewarm.

### Known issues
- Rex's brain dome and the Q-35 matter modulator's glass coils are invisible (#128).
- With JohnnyGuitar NVSE's water fix, the game can crash on the first frame after a fast travel or door load near water (#129).
- With a very large mod list, an autosave on travel can hang on the loading screen (#126).
- The Epic Games Store executable is not supported: the world stays black and the game crashes (#130). Use the Steam or GOG version.
