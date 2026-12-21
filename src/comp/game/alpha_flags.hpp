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

	// A multiply blend (D3DBLEND values): Zero / SrcColor or DestColor / Zero,
	// dst = dst x src. Rex's brain dome blends Zero / SrcColor.
	constexpr uint32_t kBlendZero = 1, kBlendSrcColor = 3, kBlendDestColor = 9;
	constexpr bool multiply(uint32_t src, uint32_t dst)
	{
		return (src == kBlendZero && dst == kBlendSrcColor) || (src == kBlendDestColor && dst == kBlendZero);
	}

	// [RemixApi] MultiplyGlass: a lit draw that blends as a multiply with its
	// geometry's own NiAlphaProperty (`own_blend`, material::own_blend) goes
	// out as clear glass tinted by its texture (material::Desc::multiply_glass)
	// instead of with the multiply blend on the instance.
	constexpr bool multiply_glass(bool enabled, bool own_blend, uint32_t src, uint32_t dst)
	{
		return enabled && own_blend && multiply(src, dst);
	}

	// The glass's thin wall: the runtime measures a thin wall's transmittance
	// over a distance of 1, so a wall 1 thick lets the texture's colour
	// through once, head-on, as the game's dst x src does.
	inline constexpr float kMultiplyGlassThickness = 1.0f;
	// Window glass; reflects about 4 % head-on, as the game's environment map
	// on the same surface suggests a reflective shell.
	inline constexpr float kMultiplyGlassIor = 1.5f;
}

