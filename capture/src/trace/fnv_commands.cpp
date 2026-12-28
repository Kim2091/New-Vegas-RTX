// Fallout: New Vegas console commands from a file, for automated test runs (FNV_PROXY_COMMANDS=1).
// The game's main loop empties its message queue at the start of every pass, before it updates the world. A timer of the
// thread is run there by DispatchMessage, so a command runs at the same place as one typed into the console.
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
	FILE* g_log = nullptr;
	std::wstring g_path;
	bool g_live_background = false;
	bool g_display_hidden = false;
	float g_turn_step = 0.0f;  // radians per frame
	int g_turn_frames = 0;
	bool g_crash = false;

	// "stayactive on": the game does not hear that its window lost the keyboard. It opens its pause menu otherwise.
	WNDPROC g_game_window_proc = nullptr;
	bool g_stay_active = false;
	LRESULT CALLBACK stay_active_proc(HWND window, UINT message, WPARAM w, LPARAM l)
	{
		const bool leaving = (message == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) || (message == WM_ACTIVATEAPP && !w) || message == WM_KILLFOCUS;
		return g_stay_active && leaving ? 0 : CallWindowProcA(g_game_window_proc, window, message, w, l);
	}
	bool stay_active(bool on)
	{
		if (on && !g_game_window_proc)
		{
			// The commands run on the thread of the game's window, so its active window is the game's.
			const HWND window = GetActiveWindow();
			if (!window) return false;
			g_game_window_proc = reinterpret_cast<WNDPROC>(SetWindowLongA(window, GWL_WNDPROC, reinterpret_cast<LONG>(stay_active_proc)));
			if (!g_game_window_proc) return false;
		}
		g_stay_active = on;
		return true;
	}

	template <typename Fn> Fn at(const fnv::addr::Address& a) { return reinterpret_cast<Fn>(a.address); }

	// Notes which of the console's own calls a mod has redirected. The commands still call the game's functions, which such a mod leaves in place.
	void log_redirected_calls(FILE* log)
	{
		for (const auto& c : fnv::addr::kConsoleLineCalls)
		{
			const auto* code = reinterpret_cast<const unsigned char*>(c[0]);
			int32_t distance;
			std::memcpy(&distance, code + 1, sizeof distance);
			if (code[0] != 0xE8 || c[0] + 5 + distance != c[1])
				std::fprintf(log, "Test commands: a mod changed the console's call at %08X to %08X\n", unsigned(c[0]), unsigned(c[1]));
		}
	}

	void run_line(const char* line)
	{
		using Simple = void(__thiscall*)(void*);
		using SetText = void(__thiscall*)(void*, const char*);
		using RunLine = void(__thiscall*)(void*, void*, int, void*);
		void** const console = at<void**(__cdecl*)(bool)>(fnv::addr::kConsole)(true);
		void* const picked = at<void*(__thiscall*)(void*)>(fnv::addr::kPickedReference)(at<void*(__cdecl*)()>(fnv::addr::kInterface)());
		alignas(8) unsigned char script[0x54] = {};
		at<Simple>(fnv::addr::kScriptInit)(script);
		at<Simple>(fnv::addr::kScriptUntracked)(script);
		at<SetText>(fnv::addr::kScriptSetText)(script, line);
		at<RunLine>(fnv::addr::kScriptRunLine)(script, *console, 1, picked);
		at<Simple>(fnv::addr::kScriptDone)(script);
	}

	// Windows swallows an error inside a timer's call, so it is written down here, with the calls that led to it.
	int log_fault(const EXCEPTION_POINTERS* fault)
	{
		const CONTEXT& c = *fault->ContextRecord;
		std::fprintf(g_log, "test: FAULT %08lX at %08lX, called from", fault->ExceptionRecord->ExceptionCode, c.Eip);
		const auto* frame = reinterpret_cast<const uintptr_t*>(c.Ebp);
		for (int n = 0; n < 16 && !IsBadReadPtr(frame, 8); ++n, frame = reinterpret_cast<const uintptr_t*>(frame[0])) std::fprintf(g_log, " %08X", unsigned(frame[1]));
		std::fprintf(g_log, "\n");
		return EXCEPTION_EXECUTE_HANDLER;
	}

	void run_line_guarded(const char* line)
	{
		__try { run_line(line); }
		__except (log_fault(GetExceptionInformation())) {}
	}

	uintptr_t read_pointer(uintptr_t address) { return *reinterpret_cast<const uintptr_t*>(address); }

	uintptr_t last_answer()
	{
		return read_pointer(reinterpret_cast<uintptr_t>(at<void*(__cdecl*)(bool)>(fnv::addr::kConsole)(true)) + fnv::addr::kConsoleLastLine);
	}

	// Writes what the console printed after the line `before`. A long answer can push that line out of the list. Then all is new.
	void write_answers(uintptr_t before)
	{
		const uintptr_t first = read_pointer(reinterpret_cast<uintptr_t>(at<void*(__cdecl*)(bool)>(fnv::addr::kConsole)(true)) + fnv::addr::kConsoleLines);
		uintptr_t line = first;
		for (uintptr_t old = first; old; old = read_pointer(old))
			if (old == before) { line = read_pointer(old); break; }
		constexpr unsigned kMostLines = 40;
		for (unsigned n = 0; line && n < kMostLines; line = read_pointer(line), ++n)
			if (const auto text = reinterpret_cast<const char*>(read_pointer(line + fnv::addr::kConsoleLineText))) std::fprintf(g_log, "  answer: %s\n", text);
	}

	// Keeps what needs a player at the keyboard out of the pictures: the tips, which wait for a key, and the idle camera.
	void run_unattended()
	{
		auto* const tips = reinterpret_cast<uint32_t*>(at<uintptr_t(__cdecl*)()>(fnv::addr::kInterface)() + fnv::addr::kInterfaceTips);
		for (unsigned tip = 0; tip < fnv::addr::kTipCount; ++tip) tips[tip] |= fnv::addr::kTipSeen;
		const uintptr_t setting = fnv::addr::kNoIdleCamera.address;
		const char* const name = *reinterpret_cast<const char* const*>(setting + fnv::addr::kSettingName);
		const bool found = name && !std::strncmp(name, fnv::addr::kNoIdleCamera.name, std::strlen(fnv::addr::kNoIdleCamera.name));
		if (found) *reinterpret_cast<uint32_t*>(setting + fnv::addr::kSettingValue) = 1;
		std::fprintf(g_log, "test: tips off, idle camera %s\n", found ? "off" : "NOT found");
	}

	// The player's height above its place now. Without collision (tcl) it stays there.
	void lift(float units)
	{
		const auto player = *at<const uintptr_t*>(fnv::addr::kPlayer);
		if (!player) return;
		char line[64];
		std::snprintf(line, sizeof line, "player.setpos z %.0f", *reinterpret_cast<const float*>(player + fnv::addr::kReferencePlace + 8) + units);
		run_line(line);
		std::fprintf(g_log, "test: lift, %s\n", line);
	}

	// "rtx.<option> = <value>", as a line of rtx.conf.
	void change_option(const std::string& line)
	{
		const size_t equals = line.find('=');
		std::string name = line.substr(0, equals), value = equals == std::string::npos ? "" : line.substr(equals + 1);
		name.erase(name.find_last_not_of(' ') + 1);
		value.erase(0, value.find_first_not_of(' '));
		const bool taken = !value.empty() && fnv::set_option(name.c_str(), value.c_str());
		std::fprintf(g_log, "test: %s = %s%s\n", name.c_str(), value.c_str(), taken ? "" : " NOT TAKEN");
	}

	// The console's switches flip a state, so a list that sends one twice, or once too few, runs the wrong way round without a word.
	// "god on" and the like set it: the switch is used only when the game says otherwise, and the answer is what the game says after it.
	struct Switch
	{
		const char* name;
		const char* command;
		uintptr_t address;
		bool on_is_zero;
	};
	constexpr Switch kSwitches[] = {
		{ "interface", "tm", fnv::addr::kMenusOn.address, false },
		{ "god", "tgm", fnv::addr::kGodMode.address, false },
		{ "ai", "tai", fnv::addr::kThinking.address, false },
		{ "collision", "tcl", fnv::addr::kNoCollision.address, true },
	};
	bool is_on(const Switch& s) { return (*reinterpret_cast<const unsigned char*>(s.address) != 0) != s.on_is_zero; }

	// The node of the display with health, compass and ammunition. The other menus have roots of their own.
	uint32_t* display_flags()
	{
		const uintptr_t display = *at<const uintptr_t*>(fnv::addr::kDisplay);
		const uintptr_t tile = display ? *reinterpret_cast<const uintptr_t*>(display + fnv::addr::kMenuTile) : 0;
		const uintptr_t node = tile ? *reinterpret_cast<const uintptr_t*>(tile + fnv::addr::kTileNode) : 0;
		return node ? reinterpret_cast<uint32_t*>(node + fnv::addr::kNodeFlags) : nullptr;
	}

	// "<name> on" or "<name> off". False when the line is something else.
	bool set_switch(const std::string& line)
	{
		const size_t space = line.find(' ');
		const std::string name = line.substr(0, space), wanted = space == std::string::npos ? "" : line.substr(space + 1);
		if (wanted != "on" && wanted != "off") return false;
		const bool on = wanted == "on";
		if (name == "hud")
		{
			g_display_hidden = !on;
			uint32_t* const flags = display_flags();
			if (flags) *flags = on ? *flags & ~1u : *flags | 1u;
			std::fprintf(g_log, "test: hud %s%s\n", wanted.c_str(), flags ? "" : " (not there yet)");
			return true;
		}
		if (name == "freeze")
		{
			const uintptr_t engine = *at<const uintptr_t*>(fnv::addr::kEngine);
			if (engine) *reinterpret_cast<unsigned char*>(engine + fnv::addr::kWorldFrozen) = on;
			std::fprintf(g_log, "test: freeze %s%s\n", wanted.c_str(), engine ? "" : " NOT TAKEN");
			return true;
		}
		for (const Switch& s : kSwitches)
		{
			if (name != s.name) continue;
			const bool before = is_on(s);
			if (before != on) run_line_guarded(s.command);
			std::fprintf(g_log, "test: %s %s, was %s%s\n", s.name, is_on(s) ? "on" : "off", before ? "on" : "off", is_on(s) == on ? "" : ", NOT TAKEN");
			return true;
		}
		return false;
	}

	// The state a picture depends on, behind the menus and the cell on the same line.
	void write_state(uintptr_t player)
	{
		const uint32_t* const flags = display_flags();
		std::fprintf(g_log, " | hud %s", !flags ? "none" : *flags & 1 ? "off" : "on");
		for (const Switch& s : kSwitches) std::fprintf(g_log, " %s %s", s.name, is_on(s) ? "on" : "off");
		const uintptr_t engine = *at<const uintptr_t*>(fnv::addr::kEngine);
		std::fprintf(g_log, " freeze %s speed %.3g", engine && *reinterpret_cast<const unsigned char*>(engine + fnv::addr::kWorldFrozen) ? "on" : "off",
			*at<const float*>(fnv::addr::kGameSpeed));
		const auto world = *at<const uintptr_t*>(fnv::addr::kWorld);
		if (const uintptr_t sky = world ? *reinterpret_cast<const uintptr_t*>(world + fnv::addr::kWorldSky) : 0)
		{
			const uintptr_t weather = *reinterpret_cast<const uintptr_t*>(sky + fnv::addr::kSkyWeather);
			std::fprintf(g_log, " hour %.2f weather %08x share %.2f", *reinterpret_cast<const float*>(sky + fnv::addr::kSkyHour),
				weather ? *reinterpret_cast<const uint32_t*>(weather + fnv::addr::kFormId) : 0u, *reinterpret_cast<const float*>(sky + fnv::addr::kSkyWeatherShare));
		}
		constexpr float kDegrees = 57.29577951f;
		const auto* place = reinterpret_cast<const float*>(player + fnv::addr::kReferencePlace);
		std::fprintf(g_log, " place %.0f,%.0f,%.0f look %.1f,%.1f %s\n", place[0], place[1], place[2],
			*reinterpret_cast<const float*>(player + fnv::addr::kReferencePitch) * kDegrees, *reinterpret_cast<const float*>(player + fnv::addr::kReferenceTurn) * kDegrees,
			*reinterpret_cast<const unsigned char*>(player + fnv::addr::kPlayerThirdPerson) ? "third person" : "first person");
	}

	void write_status()
	{
		std::fprintf(g_log, "test status: menus");
		const auto* shown = at<const unsigned char*>(fnv::addr::kMenuShown);
		for (unsigned menu = fnv::addr::kFirstMenu; menu <= fnv::addr::kLastMenu; ++menu)
			if (shown[menu]) std::fprintf(g_log, " %u", menu);
		const auto player = *at<const uintptr_t*>(fnv::addr::kPlayer);
		const auto cell = player ? *reinterpret_cast<const uintptr_t*>(player + fnv::addr::kReferenceCell) : 0;
		if (cell)
		{
			std::fprintf(g_log, " | cell %08x %s", *reinterpret_cast<const uint32_t*>(cell + fnv::addr::kFormId),
				(*reinterpret_cast<const unsigned char*>(cell + fnv::addr::kCellFlags) & 1) ? "indoors" : "outdoors");
			write_state(player);
		}
		else
			std::fprintf(g_log, " | no cell\n");
	}

	void CALLBACK on_timer(HWND, UINT, UINT_PTR, DWORD)
	{
		// A command can bring up a loop of its own that empties the message queue, such as a loading screen's.
		static bool busy = false;
		if (busy || !read_pointer(fnv::addr::kFonts.address) || GetFileAttributesW(g_path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
		std::string text;
		if (FILE* f = _wfopen(g_path.c_str(), L"r"))
		{
			char line[512];
			while (std::fgets(line, sizeof line, f)) text += line;
			std::fclose(f);
		}
		if (!DeleteFileW(g_path.c_str())) return;  // still being written
		busy = true;
		for (size_t from = 0; from < text.size();)
		{
			size_t to = text.find('\n', from);
			if (to == std::string::npos) to = text.size();
			std::string line = text.substr(from, to - from);
			from = to + 1;
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
			if (line.empty()) continue;
			if (line == "status") write_status();
			else if (set_switch(line)) {}
			else if (line == "gamescreenshot")
			{
				at<void(__cdecl*)(const char*)>(fnv::addr::kSaveScreenshot)("FalloutNV_trace_screenshot.bmp");
				std::fprintf(g_log, "test: %s\n", line.c_str());
			}
			else if (line == "savepicture")
			{
				int width = 512, height = 512;  // as the game asks for on a wide screen
				at<void*(__cdecl*)(int*, int*, const char*)>(fnv::addr::kTakeSavePicture)(&width, &height, "FalloutNV_trace_savepicture.bmp");
				std::fprintf(g_log, "test: %s, %d x %d\n", line.c_str(), width, height);
			}
			else if (line == "unattended") run_unattended();
			else if (line == "boxes off" || line == "boxes on") at<void(__cdecl*)(bool)>(fnv::addr::kNoMessageBoxes)(line.back() == 'f');
			else if (line.rfind("rtx.", 0) == 0) change_option(line);
			else if (line.rfind("lift ", 0) == 0) lift(static_cast<float>(std::atof(line.c_str() + 5)));
			else if (line.rfind("turn ", 0) == 0)
			{
				float degrees = 0.0f;
				if (std::sscanf(line.c_str(), "turn %f %d", &degrees, &g_turn_frames) != 2) g_turn_frames = 0;
				g_turn_step = degrees * 0.01745329252f;
				std::fprintf(g_log, "test: %s\n", line.c_str());
			}
			else if (line == "livebackground on" || line == "livebackground off") g_live_background = line.back() == 'n';
			else if (line == "livepipboy on" || line == "livepipboy off")
			{
				if (!fnv::set_live_pipboy(line.back() == 'n')) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line == "stayactive on" || line == "stayactive off")
			{
				if (!stay_active(line.back() == 'n')) std::fprintf(g_log, "test: %s NOT TAKEN, no window of the game\n", line.c_str());
			}
			else if (line.rfind("rooms ", 0) == 0)
			{
				if (!fnv::set_rooms(line.c_str() + 6)) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("lightpasses ", 0) == 0)
			{
				if (!fnv::set_light_passes(line.c_str() + 12)) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("grading ", 0) == 0)
			{
				if (!fnv::set_grading(line.c_str() + 8)) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("still ", 0) == 0)
			{
				if (!fnv::set_still_shapes(line.c_str() + 6)) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("setting ", 0) == 0)
			{
				char key[64];
				double value;
				if (std::sscanf(line.c_str(), "setting %63s %lf", key, &value) != 2 || !fnv::set_player_setting(key, value))
					std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("cards ", 0) == 0)
			{
				if (!fnv::set_cards(line.c_str() + 6)) std::fprintf(g_log, "test: %s NOT TAKEN\n", line.c_str());
			}
			else if (line.rfind("hang ", 0) == 0)
			{
				std::fprintf(g_log, "test: %s\n", line.c_str());
				std::fflush(g_log);
				Sleep(1000u * static_cast<unsigned>((std::max)(std::atoi(line.c_str() + 5), 0)));
			}
			else if (line == "crash")
			{
				std::fprintf(g_log, "test: %s\n", line.c_str());
				std::fflush(g_log);
				g_crash = true;  // in the next frame: Windows swallows faults in window messages, where this runs
			}
			else if (line.rfind("dump ", 0) == 0) dump_frames(static_cast<unsigned>(std::atoi(line.c_str() + 5)));
			else
			{
				std::fprintf(g_log, "test command: %s\n", line.c_str());
				std::fflush(g_log);
				const uintptr_t before = last_answer();
				run_line_guarded(line.c_str());
				write_answers(before);
			}
		}
		std::fflush(g_log);
		busy = false;
	}
}

void fnv::run_frame_commands()
{
	if (g_crash) *reinterpret_cast<volatile int*>(0x10) = 0;
	if (g_turn_frames > 0)
	{
		if (const auto player = *at<const uintptr_t*>(fnv::addr::kPlayer))
		{
			constexpr float kFullTurn = 6.283185307f;
			float& angle = *reinterpret_cast<float*>(player + fnv::addr::kReferenceTurn);
			angle += g_turn_step;
			if (angle >= kFullTurn) angle -= kFullTurn;
			else if (angle < 0.0f) angle += kFullTurn;
		}
		if (--g_turn_frames == 0) { std::fprintf(g_log, "test: turn done\n"); std::fflush(g_log); }
	}
	// The engine shows the display again after a load or a menu, so it is hidden in every frame.
	if (g_display_hidden)
		if (uint32_t* const flags = display_flags()) *flags |= 1u;
	if (!g_live_background) return;
	const auto* shown = at<const unsigned char*>(fnv::addr::kMenuShown);
	for (unsigned menu = fnv::addr::kFirstMenu; menu <= fnv::addr::kLastMenu; ++menu)
		if (shown[menu] && menu != fnv::addr::kHudMenu && menu != fnv::addr::kLoadingMenu) { *at<unsigned char*>(fnv::addr::kMenuBackgroundWanted) = 1; return; }
}

void fnv::run_command_file(FILE* log, const wchar_t* path)
{
	static bool done = false;
	const char* wanted = std::getenv("FNV_PROXY_COMMANDS");
	if (done || !log || !wanted || *wanted != '1') return;
	done = true;
	if (!known_exe())
	{
		std::fprintf(log, "Test commands: the address table does not cover this exe, so none are run\n");
		return;
	}
	log_redirected_calls(log);
	g_log = log;
	g_path = path;
	DeleteFileW(path);
	SetTimer(nullptr, 0, 100, on_timer);
	std::fprintf(log, "Test commands: taken from %ls\n", path);
}
