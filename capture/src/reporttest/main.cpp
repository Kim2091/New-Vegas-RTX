// Test program for the problem report (docs/problem-report.md): plays the game. It has the game's side of the report in it, writes
// logs as the game and its mods do, shows some "frames" and ends in the way that is asked for.
//   report_testgame.exe <how>     how: one of the words in main()
//   report_testgame.exe --window  waits for the reporter's window, prints its texts and closes it
//   report_testgame.exe --wanted  prints whether a report would be made with the environment as it is
//   report_testgame.exe --redirected  finds files in a tree of redirections as Mod Organizer 2's virtual file system prints it
// tools/fnv/test_report.py runs it and looks at what comes out.
#include "../report/report.hpp"
#include "../reporter/reporter.hpp"
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <intrin.h>

namespace
{
	char g_menu[16] = {};      // [7] is not 0 while the "loading screen" shows
	bool g_quit = false;
	std::wstring g_folder;
	HWND g_window = nullptr;

	void write(const wchar_t* name, const char* text)
	{
		if (FILE* f = _wfopen((g_folder + name).c_str(), L"wb")) { fputs(text, f); fclose(f); }
		else printf("ERROR: cannot write %ls\n", name);
	}

	void frames(int count, int wait = 15)
	{
		for (int i = 0; i < count; ++i)
		{
			MSG m;
			while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
			if (report::Session* s = report::on_frame())
			{
				strcpy_s(s->place, "Goodsprings (0010a1b2), outdoors at -18,0 in Mojave Wasteland (000da726), position -70000 2500 8400");
				strcpy_s(s->plugins, "FalloutNV.esm\nDeadMoney.esm\nSome Mod.esp\n");
				GetFullPathNameA("Documents\\Fallout.ini", MAX_PATH, s->settings_files[0], nullptr);
				GetFullPathNameA("Documents\\FalloutPrefs.ini", MAX_PATH, s->settings_files[1], nullptr);
			}
			Sleep(wait);
		}
	}

	// Another mod's handler, which was there before the report's.
	bool g_resume = false;
	LONG WINAPI other_handler(EXCEPTION_POINTERS* e)
	{
		write(L"other-handler.log", "the other handler ran\n");
		if (!g_resume) return EXCEPTION_EXECUTE_HANDLER;
		e->ContextRecord->Eip += 2;  // behind the instruction in store()
		return EXCEPTION_CONTINUE_EXECUTION;
	}

	// Writes to address 0.
	__declspec(naked) void store() { __asm { xor ecx, ecx } __asm { mov [ecx], ecx } __asm { ret } }
	__declspec(noinline) void deep(int n)
	{
		volatile int keep = n;
		if (n) deep(n - 1);
		else store();
		keep = keep + 1;
	}

	BOOL CALLBACK print_child(HWND window, LPARAM)
	{
		char text[2048] = {};
		wchar_t wide[1024] = {};
		SendMessageTimeoutW(window, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(wide), SMTO_ABORTIFHUNG, 1000, nullptr);
		WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof text, nullptr, nullptr);
		if (text[0]) printf("  %s\n", text);
		return TRUE;
	}

	int find_in_tree()
	{
		const std::string tree = " -> \r\n C: ->  \r\n  Games -> \r\n   FNV -> \r\n    rtx-remix -> D:\\MO2\\overwrite\\Root\\rtx-remix\r\n     logs -> D:\\MO2\\overwrite\\Root\\rtx-remix\\logs\r\n"
			"      one.zip -> D:\\MO2\\mods\\a\\one.zip\r\n    Data -> D:\\MO2\\mods\\b\r\n";
		for (const wchar_t* path : { L"C:\\Games\\FNV\\rtx-remix\\logs\\one.zip", L"C:\\games\\fnv\\RTX-Remix\\logs\\archive\\Two.zip", L"C:\\Games\\FNV\\rtx-remix2\\x", L"C:\\Else\\x" })
			printf("%ls\n", reporter::find_redirected(tree, path).c_str());
		return 0;
	}

	int close_window()
	{
		for (int i = 0; i < 300; ++i, Sleep(100))
			if (const HWND window = FindWindowW(L"#32770", L"New Vegas RTX"))
			{
				Sleep(300);
				printf("window:\n");
				EnumChildWindows(window, print_child, 0);
				PostMessageW(window, WM_CLOSE, 0, 0);
				return 0;
			}
		printf("no window\n");
		return 1;
	}
}

// Passes for a mod manager that takes its files out of the game's folder while the renderer still closes.
static int clear_after(DWORD pid)
{
	const HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid);
	WaitForSingleObject(game, 60000);
	Sleep(3000);
	for (const wchar_t* name : { L"d3d9.dll", L"rtx.conf", L"user.conf", L"dxvk.conf", L"VERSION.txt", L"rtx-remix\\logs\\remix-dxvk.log", L"rtx-remix\\logs\\bridge32.log" })
		DeleteFileW((g_folder + name).c_str());
	// The renderer's last line, which only the later look can find.
	if (FILE* f = _wfopen((g_folder + L"rtx-remix\\logs\\bridge64.log").c_str(), L"ab")) { fputs("the renderer's last line\r\n", f); fclose(f); }
	return 0;
}

int main(int count, char** words)
{
	const std::string how = count > 1 ? words[1] : "quit";
	if (how == "--window") return close_window();
	if (how == "--redirected") return find_in_tree();
	if (how == "--wanted") { printf("%s\n", report::wanted() ? "yes" : "no"); return 0; }
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

	wchar_t path[MAX_PATH];
	GetModuleFileNameW(nullptr, path, MAX_PATH);
	g_folder = path;
	g_folder.resize(g_folder.find_last_of(L'\\') + 1);
	SetCurrentDirectoryW(g_folder.c_str());
	if (how == "--clear") return clear_after(strtoul(words[2], nullptr, 10));

	WNDCLASSW kind {};
	kind.lpfnWndProc = DefWindowProcW;
	kind.lpszClassName = L"ReportTestGame";
	RegisterClassW(&kind);
	g_window = CreateWindowW(kind.lpszClassName, L"The game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, nullptr, nullptr);
	SetForegroundWindow(g_window);

	char user[256] = {};
	DWORD size = sizeof user;
	GetUserNameA(user, &size);
	const std::string text = std::string("a line with C:\\Users\\") + user + "\\Documents and /home/" + user + "/games\r\n";
	write(L"report_testgame_trace.log", (text + "the trace\r\n").c_str());
	write(L"nvse.log", text.c_str());
	write(L"Data\\NVSE\\Plugins\\some_mod.log", text.c_str());
	write(L"rtx-remix\\logs\\remix-dxvk.log", text.c_str());
	write(L"rtx-remix\\logs\\bridge32.log", text.c_str());
	write(L"rtx-remix\\logs\\bridge64.log", text.c_str());

	if (how == "quit")
	{
		// A log in UTF-16, and one that is too long to be packed whole.
		const wchar_t mark = 0xFEFF;
		const std::wstring wide = mark + std::wstring(L"C:\\Users\\") + std::wstring(user, user + strlen(user)) + L"\\x\r\n";
		if (FILE* f = _wfopen((g_folder + L"wide.log").c_str(), L"wb")) { fwrite(wide.data(), 2, wide.size(), f); fclose(f); }
		if (FILE* f = _wfopen((g_folder + L"long.log").c_str(), L"wb"))
		{
			fputs("the first line\n", f);
			const std::string block((1 << 20) - 1, '.');
			for (int i = 0; i < 40; ++i) fprintf(f, "%s\n", block.c_str());
			fprintf(f, "the last line, %s", text.c_str());
			fclose(f);
		}
	}

	SetUnhandledExceptionFilter(other_handler);
	report::Game game;
	game.reporter = g_folder + report::kReporter;
	game.folder = g_folder;
	game.loading_flag = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&g_menu[7]));
	game.quitting = [] { return g_quit; };
	game.hang_seconds = 4;
	if (report::wanted()) report::start(game, stdout);

	if (how == "cleared")
	{
		std::wstring line = L"\"" + g_folder + L"report_testgame.exe\" --clear " + std::to_wstring(GetCurrentProcessId());
		STARTUPINFOW start { sizeof start };
		PROCESS_INFORMATION child {};
		CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &child);
	}

	// Time for the reporter to look at the game once.
	frames(200);
	if (how == "crash") deep(5);
	else if (how == "crash-thread") { CreateThread(nullptr, 0, [](void*) -> DWORD { store(); return 0; }, nullptr, 0, nullptr); frames(4000); }
	else if (how == "crash-thrown") throw std::runtime_error("thrown by the test");
	else if (how == "crash-quitting") { g_quit = true; store(); }
	else if (how == "caught") { g_resume = true; store(); frames(120); }
	else if (how == "hang") { Sleep(7000); TerminateProcess(GetCurrentProcess(), 1); }
	else if (how == "loading") { g_menu[7] = 1; Sleep(7000); g_menu[7] = 0; frames(5); }
	else if (how == "behind") { ShowWindow(g_window, SW_HIDE); frames(5); Sleep(7000); frames(5); }
	else if (how == "pause") { Sleep(7000); frames(100); }
	else if (how == "killed") TerminateProcess(GetCurrentProcess(), 1);
	else if (how == "error") { report::on_exit(); ExitProcess(3); }
	else if (how == "failfast") __fastfail(7);
	g_quit = true;
	report::on_exit();
	return 0;
}
