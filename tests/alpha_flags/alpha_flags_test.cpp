// alpha_flags::blend_is against the NiAlphaProperty flags of the vanilla
// meshes behind #128, read from Fallout - Meshes.bsa:
//   creatures\dog\rex_skullcap.nif "##SkullCap:0"            0x1043 (blend, Zero / SrcColor)
//   weapons\2handrifle\plasmarifle02.nif "##PLRGlassTube:0"  0x100D (blend, SrcAlpha / One)
//   creatures\dog\rex.nif "Mouth:0"                          0x12EC (test only, SrcAlpha / InvSrcAlpha unused)
// and alpha_flags::multiply_glass for the dome (help issue 154).
// Builds natively (no Windows headers): see build_test.bat.
#include "../../src/comp/game/alpha_flags.hpp"

#include <cstdio>

namespace af = comp::game::alpha_flags;

namespace
{
	// D3DBLEND values (d3d9types.h).
	constexpr uint32_t ZERO = 1, ONE = 2, SRCCOLOR = 3, SRCALPHA = 5, INVSRCALPHA = 6, DESTCOLOR = 9;

	static_assert(af::blend_is(0x1043, ZERO, SRCCOLOR), "Rex's dome: multiply Zero / SrcColor");
	static_assert(!af::blend_is(0x1043, DESTCOLOR, ZERO), "the other multiply order is not the dome's");
	static_assert(af::blend_is(0x100D, SRCALPHA, ONE), "Q-35 coils: additive SrcAlpha / One");
	static_assert(!af::blend_is(0x100D, ONE, ONE), "an engine One / One light pass is not the coils' blend");
	static_assert(!af::blend_is(0x12EC, SRCALPHA, INVSRCALPHA), "blend bit off: never the geometry's own blend");
	static_assert(af::blend_is(0x00ED, SRCALPHA, INVSRCALPHA), "plain alpha blending");

	// Help issue 154: the dome's own multiply goes out as glass; the coils'
	// additive blend and plain alpha blending do not.
	static_assert(af::multiply(ZERO, SRCCOLOR) && af::multiply(DESTCOLOR, ZERO), "both multiply orders");
	static_assert(af::multiply_glass(true, true, ZERO, SRCCOLOR), "Rex's dome: glass");
	static_assert(!af::multiply_glass(false, true, ZERO, SRCCOLOR), "MultiplyGlass=0");
	static_assert(!af::multiply_glass(true, false, ZERO, SRCCOLOR), "an engine multiply pass is no own blend");
	static_assert(!af::multiply_glass(true, true, SRCALPHA, ONE), "Q-35 coils stay additive");
	static_assert(!af::multiply_glass(true, true, SRCALPHA, INVSRCALPHA), "alpha blending is no multiply");
	static_assert(af::kMultiplyGlassThickness > 0.0f && af::kMultiplyGlassIor >= 1.0f, "a valid thin wall");
	static_assert(!af::blend_is(0x0017, ONE, ONE), "factor 11+ is out of range");   // src 11
}

int main()
{
	int fails = 0;
	auto check = [&](bool ok, const char* what) {
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok) fails++;
	};
	// Every in-range pair maps to exactly one (src, dst).
	for (uint32_t s = 0; s < af::kCount; s++)
		for (uint32_t d = 0; d < af::kCount; d++)
		{
			const uint16_t flags = static_cast<uint16_t>(1u | (s << 1) | (d << 5));
			int hits = 0;
			for (uint32_t a = 1; a <= 11; a++)
				for (uint32_t b = 1; b <= 11; b++) hits += af::blend_is(flags, a, b) ? 1 : 0;
			if (hits != 1) { std::printf("FAIL flags 0x%04X matched %d pairs\n", flags, hits); fails++; }
		}
	check(fails == 0, "every in-range factor pair matches exactly one D3DBLEND pair");
	check(!af::blend_is(0x1042, ZERO, SRCCOLOR), "blend bit off");
	std::printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
	return fails ? 1 : 0;
}
