// Fallout: New Vegas settings for the player: they stand in the runtime's menu (Alt+X, General, Game Settings) and are kept
// in NewVegasRTX.ini next to the game. See docs/how-it-works.md, "The player's settings".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#define REMIX_ALLOW_X86
#include "../../external/remix/remix_c.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

namespace
{
	FILE* g_log = nullptr;
	PFN_remixapi_SetHostSettingValue g_show = nullptr;
	PFN_remixapi_PollHostSettings g_poll = nullptr;

	struct PlayerSetting
	{
		const char* key;
		const char* label;
		const char* tooltip;
		remixapi_HostSettingType type;
		double standard, least, most, step;
		bool (*apply)(double value);
		double value = 0.0;
	};

	PlayerSetting g_settings[] = {
		{ "RoomBrightness", "Room Brightness",
			"Makes the inside of buildings and caves darker or brighter. 0 is the brightness made for this game. Each step of 1 doubles or halves the light.\n"
			"Night Brightness does the same for nights outdoors.",
			REMIXAPI_HOST_SETTING_TYPE_FLOAT, 0.0, -3.0, 3.0, 0.05,
			[](double v) { fnv::set_room_brightness(static_cast<float>(v)); return true; } },
		{ "LivePipBoyBackground", "Live World Behind the Pip-Boy",
			"The world goes on behind the open Pip-Boy, and the Pip-Boy is lit by it.\n"
			"Off shows a still picture, as the original game does. That can run a little faster while the Pip-Boy is open.",
			REMIXAPI_HOST_SETTING_TYPE_BOOL, 1.0, 0.0, 1.0, 0.0,
			[](double v) { return fnv::set_live_pipboy(v != 0.0); } },
		{ "GameLightBeams", "The Game's Painted Light Beams",
			"The original game paints light beams, halos and patches of fog onto flat cards. They are left out, since the ray traced light makes its own.\n"
			"Turn this on to have them back.",
			REMIXAPI_HOST_SETTING_TYPE_BOOL, 0.0, 0.0, 1.0, 0.0,
			[](double v) { return fnv::set_cards(v != 0.0 ? "keep" : "leave"); } },
		{ "WholeRooms", "Keep Rooms Whole",
			"Keeps the walls and ceilings behind you, so that no daylight falls into rooms through them.\n"
			"Off can run faster in very large rooms, with wrong light in some of them.",
			REMIXAPI_HOST_SETTING_TYPE_BOOL, 1.0, 0.0, 1.0, 0.0,
			[](double v) { return fnv::set_rooms(v != 0.0 ? "whole" : "off"); } },
		{ "DrawEverything", "Draw Every Object in Every Frame",
			"Objects that stand still are drawn only every few frames, which saves a lot of time in busy places.\n"
			"Turn this on if a mod makes objects flicker or go missing.",
			REMIXAPI_HOST_SETTING_TYPE_BOOL, 0.0, 0.0, 1.0, 0.0,
			[](double v) { return fnv::set_still_shapes(v != 0.0 ? "every" : "turns"); } },
	};
	constexpr size_t kSettings = std::size(g_settings);
	remixapi_HostSettingHandle g_handles[kSettings] = {};

	const std::wstring& file()
	{
		static const std::wstring path = [] {
			wchar_t exe[1024];
			const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
			std::wstring text(exe, length < std::size(exe) ? length : 0);
			return text.substr(0, text.find_last_of(L'\\') + 1) + L"NewVegasRTX.ini";
		}();
		return path;
	}

	bool take(PlayerSetting& s, double value)
	{
		if (!std::isfinite(value)) return false;
		value = (std::clamp)(s.type == REMIXAPI_HOST_SETTING_TYPE_BOOL ? (value != 0.0 ? 1.0 : 0.0) : value, s.least, s.most);
		if (value == s.value) return false;
		const bool taken = s.apply(value);
		if (taken) s.value = value;
		if (g_log)
		{
			std::fprintf(g_log, "FNV player settings: %s = %g%s\n", s.key, value, taken ? "" : " cannot be used here (another mod changed that part of the game)");
			std::fflush(g_log);
		}
		return taken;
	}

	// The file holds only what the player has changed, so that later versions can come with better standards.
	void read_file()
	{
		FILE* in = _wfopen(file().c_str(), L"r");
		if (!in) return;
		char line[256];
		while (std::fgets(line, sizeof line, in))
		{
			char key[64];
			double value;
			if (std::sscanf(line, " %63[A-Za-z] = %lf", key, &value) != 2) continue;
			for (PlayerSetting& s : g_settings)
				if (!_stricmp(s.key, key)) take(s, value);
		}
		std::fclose(in);
	}

	void write_file()
	{
		const bool changed = std::any_of(std::begin(g_settings), std::end(g_settings), [](const PlayerSetting& s) { return s.value != s.standard; });
		if (!changed)
		{
			DeleteFileW(file().c_str());
			return;
		}
		FILE* out = _wfopen(file().c_str(), L"w");
		if (!out)
		{
			if (g_log) { std::fprintf(g_log, "FNV player settings: NewVegasRTX.ini cannot be written, so the changes last until the game closes\n"); std::fflush(g_log); }
			return;
		}
		std::fprintf(out, "; What you changed under Game Settings in the Alt+X menu. Delete this file to go back to the standard settings.\n");
		for (const PlayerSetting& s : g_settings)
			if (s.value != s.standard) std::fprintf(out, "%s = %g\n", s.key, s.value);
		std::fclose(out);
	}
}

void fnv::offer_player_settings(FILE* log, HMODULE bridge)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	if (!known_exe() || wants_original()) return;
	for (PlayerSetting& s : g_settings) s.value = s.standard;
	read_file();
	const auto offer = bridge ? reinterpret_cast<PFN_remixapi_RegisterHostSetting>(GetProcAddress(bridge, "remixapi_RegisterHostSetting")) : nullptr;
	const auto poll = bridge ? reinterpret_cast<PFN_remixapi_PollHostSettings>(GetProcAddress(bridge, "remixapi_PollHostSettings")) : nullptr;
	g_show = bridge ? reinterpret_cast<PFN_remixapi_SetHostSettingValue>(GetProcAddress(bridge, "remixapi_SetHostSettingValue")) : nullptr;
	bool offered = offer && poll && g_show;
	for (size_t i = 0; offered && i < kSettings; ++i)
	{
		const PlayerSetting& s = g_settings[i];
		remixapi_HostSettingInfo info {};
		info.structSize = sizeof info;
		info.key = s.key;
		info.label = s.label;
		info.section = "Game Settings";
		info.tooltip = s.tooltip;
		info.type = s.type;
		info.flags = REMIXAPI_HOST_SETTING_FLAG_USER_MENU;
		info.minValue = s.least;
		info.maxValue = s.most;
		info.step = s.step;
		info.defaultValue = s.standard;
		info.currentValue = s.value;
		offered = offer(&info, &g_handles[i]) == REMIXAPI_ERROR_CODE_SUCCESS;
	}
	if (offered) g_poll = poll;
	if (log)
	{
		std::fprintf(log, offered ? "FNV player settings: %u in the menu\n" : "FNV player settings: not in the menu (d3d9_remix.dll cannot show them)\n", static_cast<unsigned>(kSettings));
		std::fflush(log);
	}
}

void fnv::follow_player_settings()
{
	// The values change only in the menu, and the last change can arrive shortly after it was closed.
	constexpr unsigned kFramesAfterMenu = 60;
	static unsigned left = 0;
	static uint64_t generation = ~0ull;
	if (!g_poll) return;
	if (runtime_menu_open()) left = kFramesAfterMenu;
	else if (!left || !--left) return;
	double values[kSettings];
	uint64_t now = generation;
	std::fill(std::begin(values), std::end(values), std::nan(""));
	if (g_poll(generation, &now, values, g_handles, static_cast<uint32_t>(kSettings)) != REMIXAPI_ERROR_CODE_SUCCESS || now == generation) return;
	generation = now;
	bool changed = false;
	for (size_t i = 0; i < kSettings; ++i)
	{
		PlayerSetting& s = g_settings[i];
		if (!std::isfinite(values[i]) || values[i] == s.value) continue;
		if (take(s, values[i])) changed = true;
		else g_show(g_handles[i], s.value);
	}
	if (changed) write_file();
}

bool fnv::set_player_setting(const char* key, double value)
{
	for (size_t i = 0; i < kSettings; ++i)
	{
		PlayerSetting& s = g_settings[i];
		if (_stricmp(s.key, key)) continue;
		if (!g_poll || !take(s, value)) return false;
		g_show(g_handles[i], s.value);
		write_file();
		return true;
	}
	return false;
}
