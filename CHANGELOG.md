# Changelog

Changes since 1.3.0. Each entry says what changed and why, and names its commits.

## 1.4.0 (in development)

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
