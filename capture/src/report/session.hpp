// What the game's side (report.cpp, part of d3d9.dll) and NewVegasRTX-Reporter.exe share: a small piece of memory and two events.
// The memory stays readable after the game is gone, however it ended, because the reporter has it open too.
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdio>

namespace report
{
	constexpr wchar_t kReporter[] = L"NewVegasRTX-Reporter.exe";

	struct Session
	{
		uint32_t size;           // sizeof(Session). Any other value: the two files are not from the same version
		uint32_t hang_seconds;   // so long without a frame is a hang
		uint32_t loading_flag;   // where the game keeps a byte that is not 0 on its loading screen, or 0
		uint32_t frames;
		// A crash. The thread that crashed fills these in, sets the event "crash" and waits for the event "done".
		uint32_t crash_thread, crash_pointers;  // crash_pointers: the EXCEPTION_POINTERS in the game
		uint32_t quitting;       // the game was closing already
		uint32_t exited;         // the process ended by itself and was not stopped from outside
		// Text in the code page of the game.
		char place[512];
		char settings_files[2][MAX_PATH];
		char plugins[32768];     // file names in load order, one per line
	};

	// The name of a shared object of the game with this process id and creation time. `what`: "memory", "crash" or "done".
	inline void object_name(wchar_t (&out)[96], const wchar_t* what, DWORD pid, uint64_t created)
	{
		swprintf_s(out, L"Local\\NewVegasRTX-Report-%lu-%llu-%s", pid, created, what);
	}

	inline uint64_t number(const FILETIME& t) { return uint64_t { t.dwHighDateTime } << 32 | t.dwLowDateTime; }

	// When a process was created, 0 when Windows does not say.
	inline uint64_t created_at(HANDLE process)
	{
		FILETIME created, ended, kernel, user;
		return GetProcessTimes(process, &created, &ended, &kernel, &user) ? number(created) : 0;
	}
}
