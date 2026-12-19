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
}
