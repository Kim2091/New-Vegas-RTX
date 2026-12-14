#pragma once

// The game's image-space values handed to the runtime ([ScreenEffects]).
//
// New Vegas computes, once per frame on its main thread (Main::OnIdle's
// image-space update 0x86FD90), the values its screen shaders use: the
// ImageSpaceManager (*0x011F91AC) resets its current parameter data to the
// base ImageSpace (the location's or the weather's), folds in the weather's
// ImageSpace modifiers, then applies every other active modifier (IMAD:
// explosions, injuries, chems, scopes, fades), and its EndParamModifiers
// writes the blended tint and fade into the same data and the blur, double
// vision and radial blur into its own fields. They are read at the first
// scene of the next frame, when nothing changes them.
//
// They go out as game values (remixapi_SetGameValue, only when the text
// changes):
//   __fnv.is.cinematic        saturation brightness contrast pivot
//   __fnv.is.tint             r g b amount
//   __fnv.is.fade             r g b amount
//   __fnv.is.blur             radius (the game's units)
//   __fnv.is.doubleVision     offset edge-blur
//   __fnv.is.radialBlur       strength ramp-up start ramp-down
//   __fnv.is.radialBlurCentre down-start centre-x centre-y
//   __fnv.is.bloom            amount size
// which the fnv_imagespace RemixFX effect (assets/remix-shaders) binds, and,
// with GameLook on, the slow part as the runtime's game grade:
//   __grade.saturation / brightness / contrast / tint
//
// The game keeps only the blend, so the slow part (the base ImageSpace and
// the weather's modifiers) is tracked: while no modifier other than the
// weather's plays (the engine's active modifier list, TES+0x6C, each
// instance's weather flag and strength), the blend is the slow part and the
// tracked look follows it over half a second; while one plays the tracked
// look holds (up to 30 s, then it follows slowly). The effect gets what the
// modifiers add: the colour adjustment as the ratio to the tracked look, the
// tint above it, and the fade, blurs and double vision whole (the game's
// rest values are 0). With GameLook off the slow part goes nowhere, and the
// picture keeps the runtime's own look.
//
// Nothing is read or sent on an executable without the image-space addresses
// (fnv_exe.hpp), during loads, or without a world; values outside the ranges
// the game's records allow are not sent (logged once).

namespace comp::game::imagespace
{
	// Once per frame from the sky drive, after the bridge's warm-up.
	void update();
}
