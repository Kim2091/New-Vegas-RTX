// Fallout: New Vegas game settings set in memory, as New Vegas RTX 1.4.0 does (src/comp/game/game_ini.cpp there):
// the game's own shadow maps, water reflections, HDR and multisampling are turned off, since the path tracer replaces them and their passes only cost time (and draw scenes from other cameras).
//
// The game reads both INI files into Setting objects early in WinMain and calls Direct3DCreate9 right after, so
// fnv::apply_game_settings runs from that export. The engine writes the collections back to the INI files, so the
// write routine gets a detour that puts the player's values back around each write: the player's INI files never
// see these values. Without that detour nothing is changed. FNV_PROXY_SETTINGS=0 leaves the game's values alone.
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	enum class Coll : unsigned char { Ini, Renderer };

	// The type follows the first letter of the name, as in the engine: b = byte, i = int, f = float.
	struct Wanted
	{
		const char* name;
		Coll coll;
		double value;
		bool at_least = false;  // a distance: a larger value of the player or of a mod stays
	};

	// The 1.4.0 list, with the differences below. Apart from bUseRefractionShader only drawing code reads these settings
	// (checked in the program), so they cannot switch game logic that a mod relies on.
	// - fDecalLOD1 is not in it: the game has no such setting.
	// - The distances keep a larger value of the player or of a mod.
	// - bStaticMenuBackground is not in it: it is only for 1.4.0's own menu background code.
	// - bUseRefractionShader keeps the player's value. The game asks for it before it marks an actor as invisible
	//   (0x5B9B00), and the Holo Panel Pip-Boy mod draws its panel that way: without it the panel is black and its frame
	//   and labels end up under the blur of the background.
	// - The water's refractions are on: with them the water shader reads a copy of the scene, which tells the runtime
	//   that it is water (rtx.worldSpaceCapture.sceneCopyWater). Without them all it reads is its ripple normal map.
	constexpr Wanted kWanted[] = {
		{ "bDoCanopyShadowPass:Display", Coll::Ini, 0 },
		{ "bDoActorShadows:Display", Coll::Ini, 0 },
		{ "bLoadFaceGenHeadEGTFiles:General", Coll::Ini, 1 },
		// Distant terrain sinks by this much under the loaded cells (GeomorphParams.y of the land LOD shaders). Raster
		// draws the near ground over it, but the path tracer sees every surface, so coarse terrain higher than the near
		// ground could show. A precaution: no picture has shown that case yet. FNV_PROXY_LOD_DROP sets another value.
		{ "fLODLandDropAmount:LOD", Coll::Ini, 1000 },

		{ "bDoHighDynamicRange:BlurShaderHDR", Coll::Renderer, 0 },
		{ "bDrawShadows:Display", Coll::Renderer, 0 },
		{ "bTransparencyMultisampling:Display", Coll::Renderer, 0 },
		{ "fShadowLODStartFade:Display", Coll::Renderer, 100 },
		{ "fSpecularLODStartFade:Display", Coll::Renderer, 200, true },
		{ "iActorShadowCountExt:Display", Coll::Renderer, 0 },
		{ "iActorShadowCountInt:Display", Coll::Renderer, 0 },
		{ "iMaxAnisotropy:Display", Coll::Renderer, 1 },
		{ "iMultiSample:Display", Coll::Renderer, 1 },
		{ "iShadowFilter:Display", Coll::Renderer, 0 },
		{ "iShadowMapResolution:Display", Coll::Renderer, 256 },
		{ "iTexMipMapMinimum:Display", Coll::Renderer, 0 },
		{ "iTexMipMapSkip:Display", Coll::Renderer, 0 },
		{ "fDecalLOD2:Display", Coll::Renderer, 1500, true },
		{ "iWaterMultiSamples:Display", Coll::Renderer, 1 },
		{ "fBlockLoadDistance:TerrainManager", Coll::Renderer, 131072, true },
		{ "bAutoWaterSilhouetteReflections:Water", Coll::Renderer, 1 },
		{ "bForceHighDetailReflections:Water", Coll::Renderer, 0 },
		{ "bUseWaterDepth:Water", Coll::Renderer, 0 },
		{ "bUseWaterDisplacements:Water", Coll::Renderer, 0 },
		{ "bUseWaterReflectionBlur:Water", Coll::Renderer, 0 },
		{ "bUseWaterReflections:Water", Coll::Renderer, 0 },
		{ "bUseWaterRefractions:Water", Coll::Renderer, 1 },
		{ "iWaterReflectHeight:Water", Coll::Renderer, 256 },
		{ "iWaterReflectWidth:Water", Coll::Renderer, 256 },

		// Only with FNV_PROXY_SIZE, which gives their values.
		{ "iSize W:Display", Coll::Renderer, 0 },
		{ "iSize H:Display", Coll::Renderer, 0 },
	};
	constexpr size_t kCount = sizeof kWanted / sizeof kWanted[0];
	constexpr size_t kLodDrop = 3;  // fLODLandDropAmount's index in kWanted
	constexpr size_t kHdr = 4;  // bDoHighDynamicRange's index in kWanted
	constexpr size_t kPictureSize = kCount - 2;  // the index of iSize W, with iSize H after it
	constexpr unsigned kMaxNodes = 8192;  // more than any collection holds: a longer walk is a broken list

	bool copy_unguarded(uintptr_t address, void* out, size_t n)
	{
		std::memcpy(out, reinterpret_cast<const void*>(address), n);
		return true;
	}

	bool read(uintptr_t address, void* out, size_t n)
	{
		if (address < 0x10000) return false;
		__try { return copy_unguarded(address, out, n); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	template <class T> bool get(uintptr_t address, T& out) { return read(address, &out, sizeof(T)); }

	bool write_unguarded(uintptr_t address, const void* in, size_t n)
	{
		std::memcpy(reinterpret_cast<void*>(address), in, n);
		return true;
	}

	bool write(uintptr_t address, const void* in, size_t n)
	{
		__try { return write_unguarded(address, in, n); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	std::string read_name(uintptr_t p)
	{
		char buf[128] = {};
		size_t n = 0;
		for (; n + 1 < sizeof buf; n++)
			if (!get(p + n, buf[n]) || !buf[n]) break;
		return n + 1 >= sizeof buf ? std::string() : std::string(buf, n);
	}

	struct Found
	{
		uintptr_t setting = 0;
		bool duplicate = false;
	};

	// Records the wanted Settings of one collection. Returns the nodes walked, or -1 with `why` set.
	int walk(Coll coll, uintptr_t global, uintptr_t want_vtable, uintptr_t setting_vtable, Found (&found)[kCount],
		std::string& why)
	{
		uintptr_t c = 0, vtable = 0;
		if (!get(global, c) || !c) { why = "no collection"; return -1; }
		if (!get(c, vtable) || vtable != want_vtable) { why = "the collection has another vtable"; return -1; }
		uintptr_t node = c + fnv::addr::kCollectionList;
		int walked = 0;
		while (node)
		{
			if (++walked > static_cast<int>(kMaxNodes)) { why = "the settings list does not end"; return -1; }
			uintptr_t data = 0, next = 0;
			if (!get(node, data) || !get(node + 4, next)) { why = "a list node is unreadable"; return -1; }
			uintptr_t sv = 0, name_ptr = 0;
			if (data && get(data, sv) && sv == setting_vtable && get(data + fnv::addr::kSettingName, name_ptr) && name_ptr)
			{
				const std::string name = read_name(name_ptr);
				for (size_t i = 0; i < kCount; i++)
				{
					if (kWanted[i].coll != coll || _stricmp(name.c_str(), kWanted[i].name) != 0) continue;
					if (found[i].setting && found[i].setting != data) found[i].duplicate = true;
					else found[i].setting = data;
				}
			}
			node = next;
		}
		return walked;
	}

	std::string format_value(char type, uint32_t raw)
	{
		char buf[32];
		if (type == 'b') snprintf(buf, sizeof buf, "%u", raw & 0xFF);
		else if (type == 'f') { float f; std::memcpy(&f, &raw, 4); snprintf(buf, sizeof buf, "%g", f); }
		else snprintf(buf, sizeof buf, "%d", static_cast<int>(raw));
		return buf;
	}

	struct Forced
	{
		uintptr_t address;
		uint32_t original;
		size_t size;
	};
	std::vector<Forced> g_forced;  // filled once, before the game's threads write INI files
	Forced g_player_hdr = {};  // the player's own HDR setting, when it was changed

	using SettingsWrite = bool(__fastcall*)(void* self, void* edx, const char* path);
	SettingsWrite g_write_original = nullptr;  // the trampoline

	FILE* g_settings_log = nullptr;
	volatile LONG g_write_calls = 0;

	bool __fastcall settings_write(void* self, void* edx, const char* path)
	{
		const LONG n = InterlockedIncrement(&g_write_calls);
		if (g_settings_log && n <= 8)
		{
			fprintf(g_settings_log, "FNV game settings: INI write %ld of collection %p to %s (thread %lu), your values put back\n", n,
				self, path ? path : "(null)", GetCurrentThreadId());
			fflush(g_settings_log);
		}
		std::vector<uint32_t> ours(g_forced.size());
		for (size_t i = 0; i < g_forced.size(); i++)
		{
			get(g_forced[i].address, ours[i]);
			write(g_forced[i].address, &g_forced[i].original, g_forced[i].size);
		}
		const bool r = g_write_original(self, edx, path);
		if (g_settings_log && n <= 8) { fprintf(g_settings_log, "FNV game settings: INI write %ld done\n", n); fflush(g_settings_log); }
		for (size_t i = 0; i < g_forced.size(); i++) write(g_forced[i].address, &ours[i], g_forced[i].size);
		return r;
	}

	// A jump at the start of the INI write to settings_write; the trampoline runs the six moved bytes and jumps back.
	bool hook_settings_write(FILE* log)
	{
		using namespace fnv::addr;
		const uintptr_t at = kSettingsWrite.address;
		unsigned char current[sizeof kSettingsWriteCode];
		if (!read(at, current, sizeof current) || std::memcmp(current, kSettingsWriteCode, sizeof current) != 0)
		{
			if (log) fprintf(log, "FNV game settings: the INI write does not start as expected, nothing changed\n");
			return false;
		}
		auto* tramp = static_cast<unsigned char*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!tramp) return false;
		std::memcpy(tramp, kSettingsWriteCode, sizeof kSettingsWriteCode);
		tramp[6] = 0xE9;
		const int32_t back = static_cast<int32_t>(at + sizeof kSettingsWriteCode - (reinterpret_cast<uintptr_t>(tramp) + 11));
		std::memcpy(tramp + 7, &back, 4);
		g_write_original = reinterpret_cast<SettingsWrite>(tramp);

		unsigned char patch[sizeof kSettingsWriteCode] = { 0xE9, 0, 0, 0, 0, 0x90 };
		const int32_t to = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&settings_write) - (at + 5));
		std::memcpy(patch + 1, &to, 4);
		DWORD old = 0;
		if (!VirtualProtect(reinterpret_cast<void*>(at), sizeof patch, PAGE_EXECUTE_READWRITE, &old)) return false;
		std::memcpy(reinterpret_cast<void*>(at), patch, sizeof patch);
		VirtualProtect(reinterpret_cast<void*>(at), sizeof patch, old, &old);
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), sizeof patch);
		return true;
	}
}

bool fnv::wants_original()
{
	const char* v = std::getenv("FNV_PROXY_SETTINGS");
	return v && v[0] && std::strchr("0nNfF", v[0]);
}

void fnv::apply_game_settings(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (wants_original())
	{
		if (log) fprintf(log, "FNV game settings: off (FNV_PROXY_SETTINGS=0), the game's own values are used\n");
		return;
	}

	Found found[kCount] = {};
	std::string why;
	const int ini_nodes = walk(Coll::Ini, kIniSettings.address, kIniSettingsVtable.address, kIniSettingVtable.address,
		found, why);
	const int renderer_nodes = ini_nodes < 0 ? -1 : walk(Coll::Renderer, kRendererSettings.address,
		kRendererSettingsVtable.address, kRendererSettingVtable.address, found, why);
	if (ini_nodes < 0 || renderer_nodes < 0)
	{
		if (log) fprintf(log, "FNV game settings: %s (%s), nothing changed\n", why.c_str(),
			ini_nodes < 0 ? "Fallout.ini" : "FalloutPrefs.ini");
		return;
	}
	// The player's INI files must keep their values: without the detour, change nothing.
	g_settings_log = log;
	if (!hook_settings_write(log)) return;
	if (log)
	{
		fprintf(log, "FNV game settings: INI write detour at %08lx, trampoline %p\n", static_cast<unsigned long>(kSettingsWrite.address),
			reinterpret_cast<void*>(g_write_original));
		fflush(log);
	}
	if (const char* v = std::getenv("FNV_PROXY_SETTINGS"); v && (v[0] == 'h' || v[0] == 'H'))
	{
		if (log) fprintf(log, "FNV game settings: FNV_PROXY_SETTINGS=hook, only the detour, no value changed\n");
		return;
	}

	// FNV_PROXY_SETTINGS_ONLY=name1,name2: only settings whose name contains one of these (for finding a bad value).
	const char* only = std::getenv("FNV_PROXY_SETTINGS_ONLY");
	auto picked = [&](const char* name) {
		if (!only || !*only) return true;
		std::string list = only;
		size_t start = 0;
		while (start <= list.size())
		{
			const size_t end = list.find(',', start);
			const std::string part = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
			if (!part.empty() && std::strstr(name, part.c_str())) return true;
			if (end == std::string::npos) break;
			start = end + 1;
		}
		return false;
	};
	if (only && log) fprintf(log, "FNV game settings: only those matching %s\n", only);

	// FNV_PROXY_SIZE=3840x2160: the size of the game's picture, for screenshots larger than the screen.
	int picture[2] = {};
	const char* const wanted_size = std::getenv("FNV_PROXY_SIZE");
	const bool sized = fnv::picture_size(picture[0], picture[1]);
	if (wanted_size && *wanted_size && !sized && log) fprintf(log, "FNV game settings: FNV_PROXY_SIZE=%s is not a size like 3840x2160\n", wanted_size);

	int changed = 0, same = 0, missing = 0;
	std::string details;
	for (size_t i = 0; i < kCount; i++)
	{
		const Wanted& w = kWanted[i];
		if (i >= kPictureSize ? !sized : !picked(w.name)) continue;
		const char type = w.name[0];
		const uintptr_t at = found[i].setting + kSettingValue;
		uint32_t old_raw = 0;
		if (!found[i].setting || found[i].duplicate || !get(at, old_raw))
		{
			missing++;
			if (log) fprintf(log, "FNV game settings: %s %s, left alone\n", w.name, found[i].duplicate ? "listed twice" : "not found");
			continue;
		}
		uint32_t new_raw = old_raw;
		size_t size = 4;
		if (type == 'b') { new_raw = (old_raw & ~0xFFu) | (w.value != 0 ? 1u : 0u); size = 1; }
		else if (type == 'f')
		{
			const float f = static_cast<float>(i == kLodDrop ? fnv::lod_drop() : w.value);
			float old = 0;
			std::memcpy(&old, &old_raw, 4);
			if (w.at_least && old > f) { same++; continue; }
			std::memcpy(&new_raw, &f, 4);
		}
		else new_raw = static_cast<uint32_t>(i >= kPictureSize ? picture[i - kPictureSize] : static_cast<int32_t>(w.value));
		if (new_raw == old_raw) { same++; continue; }
		if (!write(at, &new_raw, size)) { missing++; continue; }
		changed++;
		g_forced.push_back({ at, old_raw, size });
		if (i == kHdr) g_player_hdr = g_forced.back();
		details += (details.empty() ? "" : ", ") + std::string(w.name) + " " + format_value(type, old_raw) + " -> " +
			format_value(type, new_raw);
	}
	if (log)
	{
		fprintf(log, "FNV game settings set in memory (the INI files keep your values): %d changed, %d already set, "
			"%d left alone (%d + %d settings listed)\n", changed, same, missing, ini_nodes, renderer_nodes);
		if (!details.empty()) fprintf(log, "FNV game settings changed: %s\n", details.c_str());
		fflush(log);
	}
}

void fnv::give_back_hdr_setting()
{
	if (!g_player_hdr.address) return;
	const bool ok = write(g_player_hdr.address, &g_player_hdr.original, g_player_hdr.size);
	g_player_hdr = {};
	if (g_settings_log) fprintf(g_settings_log, "FNV game settings: the renderer runs without HDR, and the setting shows your value again%s\n", ok ? "" : " (NOT written)");
}

bool fnv::picture_size(int& width, int& height)
{
	const char* const v = std::getenv("FNV_PROXY_SIZE");
	return v && sscanf_s(v, "%dx%d", &width, &height) == 2 && width >= 640 && width <= 8192 && height >= 480 && height <= 8192;
}

float fnv::lod_drop()
{
	// Not a number when the game's own settings are kept (FNV_PROXY_SETTINGS=0 or hook).
	static const float value = [] {
		if (const char* v = std::getenv("FNV_PROXY_SETTINGS"); v && std::strchr("0nNfFhH", v[0])) return std::nanf("");
		if (const char* v = std::getenv("FNV_PROXY_LOD_DROP"); v && *v) return static_cast<float>(std::atof(v));
		return static_cast<float>(kWanted[kLodDrop].value);
	}();
	return value;
}

void fnv::leave_out_ground_fade(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (const char* v = std::getenv("FNV_PROXY_GROUND_FADE"); v && v[0] == '1')
	{
		if (log) fprintf(log, "FNV ground: the low detail pass over the loaded ground is kept (FNV_PROXY_GROUND_FADE=1)\n");
		return;
	}
	const uintptr_t at = kLandFadeSet.address;
	unsigned char current[sizeof kLandFadeSetCode];
	if (!read(at, current, sizeof current) || std::memcmp(current, kLandFadeSetCode, sizeof current) != 0)
	{
		if (log) fprintf(log, "FNV ground: the code at %08lx is not the expected one, the low detail pass is kept\n",
			static_cast<unsigned long>(at));
		return;
	}
	void* const value = reinterpret_cast<void*>(at + sizeof kLandFadeSetCode - 1);
	const unsigned char off = 0;
	DWORD old = 0;
	if (!VirtualProtect(value, 1, PAGE_EXECUTE_READWRITE, &old)) return;
	const bool ok = write(at + sizeof kLandFadeSetCode - 1, &off, 1);
	VirtualProtect(value, 1, old, &old);
	FlushInstructionCache(GetCurrentProcess(), value, 1);
	if (log)
	{
		fprintf(log, "FNV ground: the low detail pass over the loaded ground is %s\n", ok ? "left out" : "kept (write failed)");
		fflush(log);
	}
}

namespace
{
	template <size_t N>
	bool code_is(const fnv::addr::Address& at, const unsigned char (&expected)[N])
	{
		unsigned char current[N];
		return read(at.address, current, N) && std::memcmp(current, expected, N) == 0;
	}

	template <size_t N>
	bool replace_code(const fnv::addr::Address& at, const unsigned char (&code)[N])
	{
		void* const target = reinterpret_cast<void*>(at.address);
		DWORD old = 0;
		if (!VirtualProtect(target, N, PAGE_EXECUTE_READWRITE, &old)) return false;
		std::memcpy(target, code, N);
		VirtualProtect(target, N, old, &old);
		FlushInstructionCache(GetCurrentProcess(), target, N);
		return true;
	}
}

void fnv::draw_far_water_as_near(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (const char* v = std::getenv("FNV_PROXY_FAR_WATER"); v && v[0] == '1')
	{
		if (log) fprintf(log, "FNV water: distant water keeps its own passes (FNV_PROXY_FAR_WATER=1)\n");
		return;
	}
	// Both or none, also when another mod has changed one of the two.
	const bool expected = code_is(kFarWaterColoured, kFarWaterColouredCode) && code_is(kFarWaterPlain, kFarWaterPlainCode);
	const bool changed = expected && replace_code(kFarWaterColoured, kFarWaterColouredNear) &&
		replace_code(kFarWaterPlain, kFarWaterPlainNear);
	if (log)
	{
		fprintf(log, "FNV water: distant water %s\n", changed ? "takes the near water passes"
			: expected ? "keeps its own passes (write failed)" : "keeps its own passes (the code is not the expected one)");
		fflush(log);
	}
}

void fnv::refract_all_water(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (const char* v = std::getenv("FNV_PROXY_WATER_FLAG"); v && v[0] == '1')
	{
		if (log) fprintf(log, "FNV water: each water form keeps its refraction flag (FNV_PROXY_WATER_FLAG=1)\n");
		return;
	}
	const bool expected = code_is(kWaterRefractionFlag, kWaterRefractionFlagCode);
	const bool changed = expected && replace_code(kWaterRefractionFlag, kWaterRefractionFlagUnread);
	if (log)
	{
		fprintf(log, "FNV water: %s\n", changed ? "all water refracts"
			: expected ? "each water form keeps its refraction flag (write failed)"
			: "each water form keeps its refraction flag (the code is not the expected one)");
		fflush(log);
	}
}

namespace
{
	// Takes the place of the engine's call to kRippleFormsClear, on the thread and at the point of the frame where the
	// engine draws the ripple maps itself.
	void __fastcall clear_ripple_forms(void* forms, void* edx)
	{
		using namespace fnv::addr;
		using Clear = void(__fastcall*)(void* forms, void* edx);
		using Update = void(__fastcall*)(void* system, void* edx, void* group);
		reinterpret_cast<Clear>(kRippleFormsClear.address)(forms, edx);
		auto* const system = static_cast<unsigned char*>(forms) - kWaterSystemRippleForms;
		auto* const far_group = *reinterpret_cast<unsigned char**>(system + kWaterSystemFarGroup);
		if (far_group && far_group[kWaterGroupInView])
			reinterpret_cast<Update>(kRippleMapUpdate.address)(system, edx, far_group);
	}
}

void fnv::ripple_far_water(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (const char* v = std::getenv("FNV_PROXY_FAR_CALM"); v && v[0] == '1')
	{
		if (log) fprintf(log, "FNV water: distant water stays calm (FNV_PROXY_FAR_CALM=1)\n");
		return;
	}
	const bool expected = code_is(kRippleFormsClearCall, kRippleFormsClearCallCode);
	unsigned char call[sizeof kRippleFormsClearCallCode] = { 0xE8 };
	const int32_t to = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&clear_ripple_forms) - (kRippleFormsClearCall.address + sizeof call));
	std::memcpy(call + 1, &to, sizeof to);
	const bool changed = expected && replace_code(kRippleFormsClearCall, call);
	if (log)
	{
		fprintf(log, "FNV water: distant water %s\n", changed ? "gets a ripple map"
			: expected ? "stays calm (write failed)" : "stays calm (the code is not the expected one)");
		fflush(log);
	}
}

void fnv::leave_out_sun_check(FILE* log)
{
	using namespace fnv::addr;
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	if (const char* v = std::getenv("FNV_PROXY_SUN_CHECK"); v && v[0] == '1')
	{
		if (log) fprintf(log, "FNV sun: the test of how much of the sun can be seen is kept (FNV_PROXY_SUN_CHECK=1)\n");
		return;
	}
	const bool expected = code_is(kSunCheckWanted, kSunCheckWantedCode) && code_is(kSunHiddenShare, kSunHiddenShareCode);
	// The answer first: without a test the engine takes the sun as fully seen and draws its glare over the scene.
	const bool changed = expected && replace_code(kSunHiddenShare, kSunAllHidden) && replace_code(kSunCheckWanted, kSunCheckNotWanted);
	if (log)
	{
		fprintf(log, "FNV sun: the test of how much of the sun can be seen is %s\n", changed ? "left out, and the sun's glare with it"
			: expected ? "kept (write failed)" : "kept (the code is not the expected one)");
		fflush(log);
	}
}
