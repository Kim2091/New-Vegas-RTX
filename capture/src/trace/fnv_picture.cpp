// Fallout: New Vegas: the game's colour pass over the finished picture (ISCinematic). It was made for a picture in which
// lamps are far brighter than white, so its night tint leaves them white. The ray traced picture arrives finished, with
// white as its brightest colour, and the same tint turned every lamp and sign blue and a third darker. The pass gets a
// shader of the same rules here that lets the brightest colours through. See docs/how-it-works.md, "White stays white".
#include "fnv.hpp"
#include <algorithm>
#include <cstdlib>
#include <iterator>

namespace
{
	bool g_on;
	FILE* g_log;

	constexpr DWORD kComment = 0xfffe, kEnd = 0x0000ffff, kVersion = 0xffff0201;

	// The game's shader without its comments, the same in all of its shader packages. A mod's own version differs and stays.
	// c0 = saturation, middle, contrast, brightness. c1 = tint and its share. c2 = fade colour and its share.
	constexpr DWORD kGame[] = {
		kVersion,
		0x05000051, 0xa00f0003, 0x3e991687, 0x3f1645a2, 0x3de978d5, 0x00000000, // def c3, 0.299, 0.587, 0.114, 0
		0x0200001f, 0x80000000, 0xb0030000,                                     // dcl t0.xy
		0x0200001f, 0x90000000, 0xa00f0800,                                     // dcl_2d s0
		0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800,                         // texld r0, t0, s0
		0x03000008, 0x80080001, 0x80e40000, 0xa0e40003,                         // dp3 r1.w, r0, c3
		0x04000012, 0x800f0002, 0xa0000000, 0x80e40000, 0x80ff0001,             // lrp r2, c0.x, r0, r1.w
		0x04000004, 0x800f0000, 0x80ff0001, 0xa0e40001, 0x81e40002,             // mad r0, r1.w, c1, -r2
		0x04000004, 0x800f0000, 0xa0ff0001, 0x80e40000, 0x80e40002,             // mad r0, c1.w, r0, r2
		0x04000012, 0x800f0001, 0xa0ff0002, 0xa0e40002, 0x80e40000,             // lrp r1, c2.w, c2, r0
		0x04000004, 0x800f0000, 0xa0ff0000, 0x80e40001, 0xa1550000,             // mad r0, c0.w, r1, -c0.y
		0x04000004, 0x800f0000, 0xa0aa0000, 0x80e40000, 0xa0550000,             // mad r0, c0.z, r0, c0.y
		0x02000001, 0x800f0800, 0x80e40000,                                     // mov oC0, r0
		kEnd };
	constexpr size_t kGameBody = 7;                      // where the declarations begin
	constexpr size_t kGameOut = std::size(kGame) - 4;    // where the result is written

	// More constants, and what comes before the result is written. Colours from 0.6 of white on go over to the picture without
	// tint and contrast, which the fade still covers and a brightness below one half still darkens. No colour gets darker by it.
	constexpr DWORD kNumbers[] = {
		0x05000051, 0xa00f0004, 0x40200000, 0xbfc00000, 0x40000000, 0x00000000, // def c4, 2.5, -1.5, 2, 0
	};
	constexpr DWORD kWhites[] = {
		0x03000042, 0x800f0005, 0xb0e40000, 0xa0e40800,                         // texld r5, t0, s0
		0x0300000b, 0x80010003, 0x80000005, 0x80550005,                         // max r3.x, r5.x, r5.y
		0x0300000b, 0x80010003, 0x80000003, 0x80aa0005,                         // max r3.x, r3.x, r5.z
		0x04000004, 0x80110003, 0x80000003, 0xa0000004, 0xa0550004,             // mad_sat r3.x, r3.x, c4.x, c4.y
		0x03000005, 0x80010003, 0x80000003, 0x80000003,                         // mul r3.x, r3.x, r3.x
		0x04000012, 0x800f0001, 0xa0ff0002, 0xa0e40002, 0x80e40002,             // lrp r1, c2.w, c2, r2
		0x03000005, 0x80120003, 0xa0ff0000, 0xa0aa0004,                         // mul_sat r3.y, c0.w, c4.z
		0x03000005, 0x800f0001, 0x80e40001, 0x80550003,                         // mul r1, r1, r3.y
		0x04000012, 0x800f0004, 0x80000003, 0x80e40001, 0x80e40000,             // lrp r4, r3.x, r1, r0
		0x0300000b, 0x80070000, 0x80e40000, 0x80e40004,                         // max r0.xyz, r0, r4
	};

	DWORD comment_length(DWORD token) { return (token & 0xffff) == kComment ? 1 + ((token >> 16) & 0x7fff) : 0; }

	bool is_colour_pass(const DWORD* code)
	{
		if (code[0] != kVersion) return false;
		const DWORD* at = code;
		for (const DWORD wanted : kGame)
		{
			while (const DWORD n = comment_length(*at)) at += n;
			if (*at++ != wanted) return false;
		}
		return true;
	}
}

void fnv::keep_whites(FILE* log)
{
	static bool done = false;
	if (done || !known_exe()) return;
	done = true;
	g_log = log;
	const char* wanted = std::getenv("FNV_PROXY_WHITES");
	g_on = wanted ? wanted[0] != '0' : !wants_original();
	if (log && !g_on) { std::fprintf(log, "FNV picture: the game's colour pass stays as it is\n"); std::fflush(log); }
}

bool fnv::keeps_whites()
{
	return g_on;
}

std::vector<DWORD> fnv::colour_pass_with_whites(const DWORD* code)
{
	std::vector<DWORD> out;
	if (!g_on || !code || !is_colour_pass(code)) return out;
	// The comments at the start hold the names of the constants, by which the runtime knows them.
	const DWORD* at = code + 1;
	while (const DWORD n = comment_length(*at)) at += n;
	const auto add = [&out](const DWORD* from, const DWORD* to) { out.insert(out.end(), from, to); };
	add(code, at);
	add(kGame + 1, kGame + kGameBody);
	add(std::begin(kNumbers), std::end(kNumbers));
	add(kGame + kGameBody, kGame + kGameOut);
	add(std::begin(kWhites), std::end(kWhites));
	add(kGame + kGameOut, std::end(kGame));
	if (g_log) { std::fprintf(g_log, "FNV picture: white stays white in the game's colour pass\n"); std::fflush(g_log); }
	return out;
}
