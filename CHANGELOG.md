# Changelog

Changes since 1.3.0. Each entry says what changed and why, and names its commits.

## 1.4.0 (in development)

### Glow maps on statics: the material's emissive multiplier
Statics drawn through the scene graph now get the brightness the game gives their glow map: with HDR on, the engine multiplies a material's emissive colour by its emissive multiplier and an image-space value (0xC03180) before the lighting shader sees it. The static route read the plain colour, so the same lamp could glow dimmer as a static than through the draw route, which reads the shader's value. 8,151 vanilla glow placements have a multiplier other than 1 (most at 10). Both routes now clamp the product to 1, as before.

### Light and emissive tuning (on by default)
Placed lights in interior cells can be brought to vanilla's brightness and mood on the path tracer. They take a gain from per-plugin rule files (`Data\Config\NewVegasRTX\Lights\<plugin>.ini`): a curve over the light's radius, base-form and reference rules, and, optionally, per-cell gains. Lights buried in their lamp mesh are moved out. Glow maps and unlit FX take a matching factor (`Emissive\<plugin>.ini`). Every rule carries an `Expect` fingerprint, so a light that another mod changed keeps its own values. Diagnostics: a light dump per cell, and a solo filter for captures. The files for FalloutNV.esm come from offline tools in the Fallout RTX workspace and come from calculation, not yet from in-game checks. The plugin's `FnvRemixLight` now also carries the placed light's reference, base-form and cell form IDs and the reference's transform, which the rules are keyed by. Its ABI is now 12.
- Options: `[Lights] Tuning`, `TuningCellRules`, `Solo`; `[RemixApi] EmissiveTuning`; `[Diagnostics] LightDump`. `Tuning` and `EmissiveTuning` are on, the others off. See `docs/light-tuning.md`.
