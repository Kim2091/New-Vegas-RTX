#pragma once
#include <cstdint>

// Gamebryo NiAlphaProperty flags (the u16 at NiAlphaProperty+0x18): bit 0
// blend, bits 1-4 source and bits 5-8 destination AlphaFunction, bit 9 test,
// bits 10-12 test function. Header-only, no D3D9 headers: tests/alpha_flags
// builds it natively.
namespace comp::game::alpha_flags
{
	// AlphaFunction -> D3DBLEND value, in Gamebryo's NiDX9 order: ONE, ZERO,
	// SRCCOLOR, INVSRCCOLOR, DESTCOLOR, INVDESTCOLOR, SRCALPHA, INVSRCALPHA,
	// DESTALPHA, INVDESTALPHA, SRCALPHASAT. (D3DBLEND: ZERO 1, ONE 2,
	// SRCCOLOR 3, INVSRCCOLOR 4, SRCALPHA 5, INVSRCALPHA 6, DESTALPHA 7,
	// INVDESTALPHA 8, DESTCOLOR 9, INVDESTCOLOR 10, SRCALPHASAT 11;
	// api_material.cpp checks them against d3d9.h.)
	inline constexpr uint32_t kD3dBlend[] = { 2, 1, 3, 4, 9, 10, 5, 6, 7, 8, 11 };
	inline constexpr uint32_t kCount = sizeof(kD3dBlend) / sizeof(kD3dBlend[0]);

	constexpr bool blends(uint16_t af) { return (af & 1u) != 0; }

	// The flags blend with exactly these D3DBLEND source / destination factors.
	constexpr bool blend_is(uint16_t af, uint32_t src, uint32_t dst)
	{
		const uint32_t s = (af >> 1) & 0xFu, d = (af >> 5) & 0xFu;
		return blends(af) && s < kCount && d < kCount && kD3dBlend[s] == src && kD3dBlend[d] == dst;
	}

	// A decal that only alpha-tests ([RemixApi] DecalTestAsBlend): an
	// engine-flagged decal (material::decal_of's engine rules) whose alpha
	// state, after material::blend_test_as_cutout, is a GREATER /
	// GREATEREQUAL test without a blend (`d3d_func`: D3DCMPFUNC, 0 = no
	// test). Such a decal goes out blended (alpha-over, its test kept) so the
	// runtime takes it as a decal. True when the draw should blend.
	constexpr uint8_t kCmpGreater = 5, kCmpGreaterEqual = 7;   // D3DCMP_GREATER / D3DCMP_GREATEREQUAL
	constexpr bool decal_test_as_blend(bool enabled, bool blend, uint8_t d3d_func, bool engine_decal)
	{
		return enabled && engine_decal && !blend && (d3d_func == kCmpGreater || d3d_func == kCmpGreaterEqual);
	}
}
