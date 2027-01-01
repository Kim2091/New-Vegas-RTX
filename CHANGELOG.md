# Changelog

Newest release first. Each entry says what changed and why, and names its commits.

## Unreleased

### Fixed: hair, weapon and Pip-Boy lagged behind at the first step (2026-12-30)
In Beta 1 and 2 a second copy of what a person wears or holds hung in the air for a few frames when they started to walk. While they stood still, these parts were drawn only every few frames like a wall, and the renderer could not follow them when they moved. They are drawn in every frame now. Needs the Remix Plus build of the same release.

### Fixed: Print Screen also saved a black picture (2026-12-28)
Beta 1 kept the game's own screenshot function, which wrote a black `ScreenShot<n>.bmp` next to the game on every press. It is off again, as in 1.4.0, and Print Screen saves only Remix Plus's PNG in the `Screenshots` folder. `client.enableBackbufferCapture` is on in `.trex/bridge.conf`, so mods that read the finished picture get it. That needs the bridge built with the matching fix.

### Fixed: a second weapon that lagged behind (2026-12-28)
With the same field of view for the weapon and the world, from a setting, a mod or the `fov` command, a copy of the weapon stayed behind for a few frames whenever the player started to walk or turned. The renderer knows held objects by their own field of view, so the two are now always drawn at least a quarter of a degree apart.

### 2.0 Beta 1: the game draws, Remix Plus reads (2026-12-27)
A new engine side beside the 1.x wrapper, in [`capture/`](capture/README.md). The game draws everything as usual, and Remix Plus places those draws by running the game's own vertex shaders. Nothing is recognised by texture, mesh or shader lists, so mods that change shaders, scopes, menus or the Pip-Boy work without special support. It needs no xNVSE plugin. The 1.x wrapper in `src/` is unchanged and stays the stable version.
- New models and textures come with the package as a Remix mod (`rtx-remix/mods/NewVegasRTX`): fences, power poles, rocks, desert plants, grass, ground and the buildings of Goodsprings. The package has two files per install type because of them, 1-Main and 2-Textures. Enable All Enhanced Assets in the menu switches them off.
- Not carried over from 1.4.0: the path-traced scope and its editor (the game's own scopes and those of B42 Optics are used instead), `remix-comp.ini`, the light and emissive rule files, and the RemixFX screen effects (the game's own screen effects are kept).

### Fewer game-thread stalls while new ground loads (PR #8, by Momus Digital)
Three waits on the game thread are gone or moved off it. In an A/B on 1.3.0, frames over 33 ms while streaming new ground went from 28.5 to 16.8 per run, and the 165-220 ms stalls per town tour from mesh hashing and water are gone. Steady FPS and load times are unchanged.
- Statics: each candidate mesh is hashed in place with XXH3 under a read-only lock, instead of being copied out and run through the old 64-bit hash (a helper call per 8 bytes in this 32-bit build). A 160 KB mesh took 77 µs and now takes 5 µs. The same buffers are refused as before; replacement packs (`asset_keys`) are not affected.
- Display mode: the cached answer to `GetDisplayMode` no longer expires after a second. D3DX asks once per texture it creates, and each refresh was a round trip through the bridge that waited behind the cell load's queue. `Reset`, `ResetEx` and a display change still clear the cache.
- Water: the ripple normal map (a 1024² FFT and BC5 encode, 47-400 ms the first time water comes into view) is made on a worker thread. The water keeps its plain look until the map is ready; only the upload stays on the game thread. The worker's result is never freed at exit, so quitting while it still runs cannot hang the game.

## 1.4.0 (2026-12-16)

### Screen effects from the game (short effects on by default)
The game's full-screen effects now show on the path-traced picture: fades to black or white, the blur and double vision of a hard hit, the tint of night-vision scopes, chems and radiation, and the radial blur of explosions. The mod reads the values the game computes each frame (image-space manager, 1.4.0.525 only) and hands them to a new Remix effect, `remix-shaders/fnv_imagespace.remixfx.slang` ("New Vegas Screen Effects"), which redraws them with the math of the game's own shaders. The slow look of each weather and place can optionally go to Remix's colour grading instead, so it does not jump while an effect plays. The game's glow can be drawn by the effect in place of Remix's bloom. The HUD is drawn after the effect and stays untouched. Nothing is sent while the game loads.
- Options: `[ScreenEffects] Enabled`, `GameLook`, `GameLookStrength`, `Glow`, `GlowStrength`, `AllPresets`, `LogValues`. `Enabled`, `AllPresets` and `GameLook` are on (the game's own look per place and weather replaces the fixed Warm Amber grade, whose preset is now None); `Glow` is off. See `docs/screen-effects.md`.

### Built for the Remix Plus runtime (Remix API 1.13)
The wrapper is now built against the Remix API header of Remix Plus `dev` instead of the old New Vegas runtime fork, which is retired once everything it had is on Remix Plus. What changes for players and mod authors:
- Bridge features are no longer found by searching the bridge DLL for log text. The wrapper asks the runtime which extensions it reads (`QueryStructSupport`) and logs one line per feature, on or off. Features the runtime does not have yet stay off with a warning instead of failing: blended landscape layers and normal maps on API surfaces, shape updates of live meshes, the fallback camera, and path-traced scopes.
- Game textures handed to Remix by reference now use the API's D3D9 texture import (`ImportD3D9TextureVNext` with in-place sampling). `rtx.hostImport.enableD3D9TextureImport` is no longer needed. A texture Remix cannot sample in place is copied on the graphics card instead of being refused.
- The wrapper sets the runtime's per-draw options (`rtx.d3d9v2.perDrawRenderState*`) at start-up, so draws it keeps on the per-draw path stay there.
- Skinned actors no longer need a bridge check: every Remix API 1.13 bridge sizes the skinning arrays correctly. Older bridges are not supported.

### Glow maps on statics: the material's emissive multiplier
Statics drawn through the scene graph now get the brightness the game gives their glow map: with HDR on, the engine multiplies a material's emissive colour by its emissive multiplier and an image-space value (0xC03180) before the lighting shader sees it. The static route read the plain colour, so the same lamp could glow dimmer as a static than through the draw route, which reads the shader's value. 8,151 vanilla glow placements have a multiplier other than 1 (most at 10). Both routes now clamp the product to 1, as before.

### Light and emissive tuning (on by default)
Placed lights in interior cells can be brought to vanilla's brightness and mood on the path tracer. They take a gain from per-plugin rule files (`Data\Config\NewVegasRTX\Lights\<plugin>.ini`): a curve over the light's radius, base-form and reference rules, and, optionally, per-cell gains. Lights buried in their lamp mesh are moved out. Glow maps and unlit FX take a matching factor (`Emissive\<plugin>.ini`). Every rule carries an `Expect` fingerprint, so a light that another mod changed keeps its own values. Diagnostics: a light dump per cell, and a solo filter for captures. The files for FalloutNV.esm come from offline tools in the Fallout RTX workspace and come from calculation, not yet from in-game checks. The plugin's `FnvRemixLight` now also carries the placed light's reference, base-form and cell form IDs and the reference's transform, which the rules are keyed by. Its ABI is now 12.
- Options: `[Lights] Tuning`, `TuningCellRules`, `Solo`; `[RemixApi] EmissiveTuning`; `[Diagnostics] LightDump`. `Tuning` and `EmissiveTuning` are on, the others off. See `docs/light-tuning.md`.

### Fixes
- The wrapper's `DebugSetLevel` and `DebugSetMute` exports now point at its own functions. In the clang-cl/lld-link build they could bind to d3d9.lib's import of the same name, which on Windows resolves back to the wrapper: the game froze on a black screen at start. MSVC builds were not affected. (7d50810)
- A crash in a DLL's exit code after the game chose to quit (seen in xNVSE's own exit code on Windows, `nvse_1_4.dll+0xE6789`) no longer shows the Windows crash dialog or the crash notice at the next start. The crash log is still written; the game then ends with exit code 0, as it meant to.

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
