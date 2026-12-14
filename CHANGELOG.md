# Changelog

Changes since 1.3.0. Each entry says what changed and why, and names its commits.

## 1.4.0 (in development)

### Light and emissive tuning (in development, off by default)
Placed lights in interior cells can be brought to vanilla's brightness and mood on the path tracer. They take a gain from per-plugin rule files (`Data\Config\NewVegasRTX\Lights\<plugin>.ini`): a curve over the light's radius, base-form and reference rules, and, optionally, per-cell gains. Lights buried in their lamp mesh are moved out. Glow maps and unlit FX take a matching factor (`Emissive\<plugin>.ini`). Every rule carries an `Expect` fingerprint, so a light that another mod changed keeps its own values. Diagnostics: a light dump per cell, and a solo filter for captures. The files for FalloutNV.esm come from offline tools in the Fallout RTX workspace and are checked in game before the options are turned on. The plugin's `FnvRemixLight` now also carries the placed light's reference, base-form and cell form IDs and the reference's transform, which the rules are keyed by. Its ABI is now 12.
- Options: `[Lights] Tuning`, `TuningCellRules`, `Solo`; `[RemixApi] EmissiveTuning`; `[Diagnostics] LightDump` (all off). See `docs/light-tuning.md`.
