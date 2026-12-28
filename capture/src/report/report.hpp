// The problem report, the game's side: starts NewVegasRTX-Reporter.exe, counts frames for it and hands crashes over to it.
// The reporter does all the work in a process of its own (src/reporter). See docs/problem-report.md.
#pragma once
#include "session.hpp"
#include <string>

namespace report
{
	// FNV_PROXY_REPORTER=1 or 0 decides. Without it, no report in automated test runs (FNV_PROXY_COMMANDS=1).
	bool wanted();

	struct Game
	{
		std::wstring reporter;           // the program's full path
		std::wstring folder;             // the game's folder, with a backslash at the end
		uint32_t loading_flag = 0;       // Session::loading_flag
		bool (*quitting)() = nullptr;    // whether the game is closing. Asked at a crash and at the end
		uint32_t hang_seconds = 60;
	};

	// Once. Makes the shared memory and starts the reporter from a thread of its own, so the game does not wait.
	void start(const Game& game, FILE* log);

	// At the end of every frame. Gives the session every few seconds, for the place and the plugins to be written down.
	Session* on_frame();

	// When the process ends by itself. Safe in DllMain.
	void on_exit();
}
