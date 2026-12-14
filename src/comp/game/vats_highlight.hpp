#pragma once

// The VATS target highlight: the HUD-coloured glow and outline over the target
// and the brighter selected limb.
//
// The engine builds it in two steps (Main::DrawWorld_VATS 0x874AC0,
// Main::DrawWorld_ImageSpace 0x875FD0):
//
//   1. The target is drawn into a mask, a screen-sized render target of the
//      frame's (fnv_exe vats_mask_rt, FOVATSEffectManager::DrawTargetToTexture
//      0x800F30): a depth-only pass, then a colour pass. Red is the target,
//      green the selected limb. The depth buffer is cleared first, so nothing
//      in the world hides the target; the mask shows it through cover, as
//      the game does.
//   2. An image-space pass (ImageSpaceEffect 10, PS ISIFVATSSCANBLEND; the
//      scan uses effect 11, ISIFVATSSCAN) reads the scene image ("Colors")
//      and the mask and writes scene + overlay: out = lerp(scene, (scene +
//      tint) x scanlines + edge glow, mask).
//
// Under Remix neither step survived. The mask's draws are world draws into a
// screen-sized target: they took the world routes, where the API paths refuse
// their shaders (remix-comp.log: SKINNED NOT drawn (shader / colorwrite)),
// so the mask stayed empty. And the image-space pass runs before the frame's
// UI boundary, on an image the RTX injection then replaces.
//
// So:
//   * A draw while the mask is bound goes to the device with the game's
//     shaders, inside the raster-only occlusion query (game.hpp): the runtime
//     rasterises it and never takes it for scene geometry. It takes no world
//     route and sets no frame camera.
//   * The overlay pass is drawn where the game draws it, but into a target
//     of the wrapper's own and with a black texture as its scene. With a
//     black scene the pass writes the overlay alone: mask x (tint x
//     scanlines + edge glow).
//   * Right after the frame's RTX injection (ui_boundary), that target is
//     added over the path-traced image, before the first HUD draw.
//
// Adding leaves out one term of the game's blend: the scanlines no longer
// darken the scene under the target, they only modulate the tint.
//
// The passes are found by what their pixel shader declares (PsSlotMap
// vats_scene_slot), the mask by the engine's own pointer. Without the UI
// boundary (another mod replaced its call sites) the overlay is not added.
// Render thread.
namespace comp::game::vats_highlight
{
	// SetRenderTarget, with the surface that is bound: is RT0 the VATS mask.
	void on_set_render_target(DWORD idx, IDirect3DSurface9* surface);

	// RT0 is the engine's VATS target mask.
	bool mask_bound();
	// One draw went into it.
	void note_mask_draw();

	// Around the game's draw of an overlay pass whose scene is sampled at
	// `scene_slot`. begin returns false when the wrapper's target is not
	// available; the draw then takes the ordinary routes.
	bool begin_overlay(IDirect3DDevice9* dev, uint8_t scene_slot, uint32_t ps_hash);
	void end_overlay(IDirect3DDevice9* dev);

	// Right after the frame's RTX injection was triggered: adds the frame's
	// overlay over the image.
	void composite(IDirect3DDevice9* dev);

	// Present: per-interval log line. Reset: the wrapper's targets go before it.
	void on_present();
	void on_reset();
}
