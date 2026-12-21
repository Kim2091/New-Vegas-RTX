# Incompatible Mods (New Vegas RTX)

New Vegas RTX replaces Fallout: New Vegas's D3D9 renderer with RTX Remix path tracing. Mods that also hook D3D9, replace shaders, or override lighting, sky, weather, or Pip-Boy rendering will conflict with it.

For general modding: most gameplay mods, quests, Tale of Two Wastelands (TTW), and texture/parallax packs work fine.

---

## Renderers, Wrappers, and Shader Mods

Remove these completely. Remix handles lighting, shadows, reflections, and tonemapping directly.

- **New Vegas Reloaded (NVR) / TESReloaded** and NVR shader packs (Riven NVR, Anti Aliasing Plus, Sharpening Plus, Uranium Haze, Hikikomori)
- **ENB** and **ReShade**
- **Standard DXVK (`d3d9.dll`)** and **Special K** (conflicts with New Vegas RTX's own `d3d9.dll`)
- **Fallout Shader Loader** (`Fallout Shader Loader.dll`) and shader replacers (such as Vanilla Plus shaders)
- **NewVegasRTXHelper** (`NewVegasRTXHelper.dll`)
- **Real Time Reflections (RTR)** and its patches

## Lighting, Weather, Sky, and Flashlight Mods

- **Weather and sky mods:** Desert Natural Weathers (DNW), Supreme Weather, Neutral Weathers, Decent Horizons, Accurate NASA Stars, Cloud Upgrade NVSE, Moonlight NVSE
- **Flashlight mods:** Better Flashlight NVSE (`BetterFlashlightNVSE.dll`), FlashlightNVSE, Mobile Pip-Boy Light (`MobilePipBoyLight.dll`)
- **Atmospheric Rain Drops** (screen overlay)

## Scopes and Cameras

- **B42 Optics** and other picture-in-picture (render-to-texture) scope mods. Vanilla scopes work normally in New Vegas RTX, and a dedicated replacement mod is currently in development.
- **Viewmodel Shake Fix** (`ViewmodelShakeFix.dll`): With it, aiming a scoped weapon can show a black circle with the reticle dots in the middle of the screen instead of the path-traced scope. Players fixed it by turning this mod off. Since the next update the mod tries to work around it; if you still see the black circle, turn Viewmodel Shake Fix off. The in-game notice names it when it is loaded.

## Other Conflicting NVSE Plugins

- **Depth Resolve - NVSE** (`DepthResolve.dll`): Registers INTZ depth through NvAPI (`NVCS` texture), which the Remix bridge rejects. Its depth effects do nothing, and it crashed on startup in 1.0.3 and earlier. Remove the DLL completely (INI toggles do not stop it).
- **Improved Console** (`improved_console.dll`): Triggers a stack overflow on startup (`EXCEPTION_STACK_OVERFLOW` in `nvse_1_4.dll`). Remove the DLL. `nvse_console_autocomplete.dll` and `nvse_console_clipboard.dll` work fine.
- **Real-Time Menus** (`RealTimeMenus.dll`): Conflicts with the wrapper's own live Pip-Boy background (`[MenuBackground]`). The wrapper detects when another mod patches menu background capture and disables its own (`[MenuBg]`), but Real-Time Menus itself is untested.
- **LOD Flicker Fix NVSE**: Had to be disabled to get a working 1,762-mod TTW (Nuclear Sunset) list running.

## Untested / Possibly Affected

- **Viewmodel Shading Fix (WallSoGB):** Shifts player-attached lights mid-frame and may displace the third-person Pip-Boy light.

---

## What Works Fine

- **Tale of Two Wastelands (TTW)**
- **Viva New Vegas** and similar base guides (just skip DXVK, weather/sky mods, and shader/lighting mods listed above)
- **Texture packs and parallax terrain/mesh mods** (parallax maps work out of the box)
- **Console helpers:** `nvse_console_autocomplete.dll` and `nvse_console_clipboard.dll`

---

<details>
<summary>Technical details (auto-detected DLLs and root causes)</summary>

### Auto-detected in the in-game notice and logs

The wrapper checks for known conflicting DLLs in `src/comp/game/fault_report.cpp` and lists them in the in-game problem notice, `rtx-remix\logs\session.json`, and `loadorder.txt`:

- `NewVegasReloaded.dll`
- `NewVegasRTXHelper.dll`
- `RealTimeMenus.dll`
- `MobilePipBoyLight.dll`
- `Fallout Shader Loader.dll`
- `DepthResolve.dll`
- `BetterFlashlightNVSE.dll`
- `improved_console.dll`
- `ViewmodelShakeFix.dll`
- Any DLL whose version resource `ProductName` is `ReShade`

It also reports code sites patched by other modules. Each conflict is designed to fail gracefully where possible (a feature turns off instead of hanging or producing a black frame).

### Root-cause notes

| Mod | Technical cause | Observed symptom |
|---|---|---|
| Real-Time Menus (`RealTimeMenus.dll`) | Draws the live world behind menus and alters menu-mode state. The engine monitor checks `menu-bg` and turns off `[MenuBackground]` when patched. | Untested |
| Mobile Pip-Boy Light (`MobilePipBoyLight.dll`) | Moves the Pip-Boy light to the wrist screen; the wrapper places the Pip-Boy light itself. | Untested |
| Shader Loader, ENB, ReShade, shader replacers | Replaced shaders hide draw metadata the wrapper reads from the engine to classify and route geometry. | Not supported |
| NVR / TESReloaded, NewVegasRTXHelper | Patch overlapping render paths; NVR also resolves depth through NvAPI. | Crash at startup in 1.0.3 and earlier |
| Depth Resolve (`DepthResolve.dll`), Better Flashlight (`BetterFlashlightNVSE.dll`) | Check for `RESZ` at renderer init, fall back to NvAPI INTZ registration, and trigger an `NVCS` texture the Remix bridge refuses. | Effects missing; startup crash in 1.0.3 and earlier |
| Viewmodel Shake Fix (`ViewmodelShakeFix.dll`) | Suspected, not yet confirmed in game: draws the first-person weapon and its camera in a frame of its own (near the world origin, against jitter far from it). The scope code measured the weapon in that frame against the main camera in world space, so the eye point and the aim alignment landed near the origin. The scope code now notices a first-person camera far from both the main camera and the one it expected and measures the eye point from the first-person camera instead (`[Scopes]` warning "the first-person scene is drawn N units from the camera"). | Black disc with the reticle dots when aiming a scoped weapon (help issue 157) |
| Improved Console (`improved_console.dll`) | Recurses through Improved Console and xNVSE's `ExpressionParser::ParseLambda` -> `FormatString` until stack exhaustion. | Startup crash (`EXCEPTION_STACK_OVERFLOW` in `nvse_1_4.dll`) |
| B42 Optics / PiP scopes | Uses JIP LN NVSE `ProjectExtraCamera` to render a second rasterized camera to a render-target texture, which Remix cannot bind as a material (`unlit refused` / `not drawn`). Also removes vanilla scope models and expects HDR on. | Lens refused / empty scope view |
| Nuclear Sunset (TTW) disabled set | RTR + patches, Riven NVR, NVR shader packs, Cloud Upgrade NVSE, Moonlight NVSE, LOD Flicker Fix NVSE, FlashlightNVSE, Atmospheric Rain Drops, DNW, Supreme Weather, Neutral Weathers, Decent Horizons, Accurate NASA Stars. A 1,762-mod list worked with all of these off and broke with them on (individual causes were not isolated). | Broke the game |

</details>
