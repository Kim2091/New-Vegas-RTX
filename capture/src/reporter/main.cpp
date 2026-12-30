// The order of things: started by the game's side (src/report) with the game's process id. While the game runs it looks once a second
// whether frames still come, and writes down a crash or a hang when there is one. When the game has ended, however it ended, it packs
// the zip, and after a crash or a hang it shows where the zip is.
//
//   NewVegasRTX-Reporter.exe --pid <process id> --created <its creation time> --game <the game's folder>
#include "reporter.hpp"
#include <algorithm>
#include <shellapi.h>
#include <tlhelp32.h>

using namespace reporter;

namespace
{
	constexpr DWORD kPoll = 1000, kLook = 60000, kRendererWait = 10000;  // milliseconds
	constexpr unsigned kMostCrashes = 3, kMostHangs = 3;

	struct Seen
	{
		unsigned crashes = 0, hangs = 0;
		uint32_t crash_frames = 0;      // frames when the last crash had been written down
		bool crashed = false, hung = false;
		std::string last_crash;         // the names of its files
		std::string pauses;             // one line per hang
		uint64_t last_frame = 0, looked = 0;
		std::vector<std::wstring> files;  // written by this program, and deleted once they are in the zip
	};

	bool open_game(Game& game, HANDLE& crash, HANDLE& done)
	{
		int count = 0;
		wchar_t** const words = CommandLineToArgvW(GetCommandLineW(), &count);
		for (int i = 1; words && i + 1 < count; i += 2)
		{
			const std::wstring key = words[i], value = words[i + 1];
			if (key == L"--pid") game.pid = wcstoul(value.c_str(), nullptr, 10);
			else if (key == L"--created") game.created = _wcstoui64(value.c_str(), nullptr, 10);
			else if (key == L"--game") game.folder = value + L"\\";
		}
		LocalFree(words);
		if (!game.pid || game.folder.size() < 2) return false;
		game.logs = game.folder + L"rtx-remix\\logs\\";

		wchar_t name[96];
		report::object_name(name, L"memory", game.pid, game.created);
		const HANDLE memory = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
		report::object_name(name, L"crash", game.pid, game.created);
		crash = OpenEventW(SYNCHRONIZE, FALSE, name);
		report::object_name(name, L"done", game.pid, game.created);
		done = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
		game.process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, game.pid);
		if (!memory || !crash || !done || !game.process || report::created_at(game.process) != game.created) return false;
		game.session = static_cast<const report::Session*>(MapViewOfFile(memory, FILE_MAP_READ, 0, 0, sizeof(report::Session)));
		return game.session && game.session->size == sizeof(report::Session);
	}

	bool write_file(const std::wstring& path, const std::string& data)
	{
		const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
		DWORD n = 0;
		const bool written = file != INVALID_HANDLE_VALUE && WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &n, nullptr) && n == data.size();
		if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
		return written;
	}

	void look_again(Game& game, Seen& seen)
	{
		look_at(game);
		seen.looked = now();
	}

	void on_crash(Game& game, Seen& seen)
	{
		if (seen.crashes++ >= kMostCrashes) return;
		look_again(game, seen);
		const std::string name = "crash-" + local_time(now(), true) + (seen.crashes > 1 ? format("-%u", seen.crashes) : "");
		const std::wstring path = game.logs + std::wstring(name.begin(), name.end());
		seen.last_crash = name + ".txt";
		if (write_file(path + L".txt", describe_crash(game))) seen.files.push_back(path + L".txt");
		if (write_dump(game, path + L".dmp", game.session->crash_thread, game.session->crash_pointers)) seen.files.push_back(path + L".dmp");
	}

	void on_hang(Game& game, Seen& seen)
	{
		seen.pauses += "No picture for " + std::to_string(game.session->hang_seconds) + " s at " + local_time(now()) + " with the game in front";
		if (seen.hangs++ >= kMostHangs) { seen.pauses += "\n"; return; }
		look_again(game, seen);
		const std::string name = "hang-" + local_time(now(), true) + ".dmp";
		const std::wstring path = game.logs + std::wstring(name.begin(), name.end());
		const bool written = write_dump(game, path, 0, 0);
		if (written) seen.files.push_back(path);
		seen.pauses += written ? ": see " + name + "\n" : "\n";
	}

	// The window with the keyboard is the game's, or the pale copy that Windows shows of a window that does not answer.
	bool in_front(const Game& game)
	{
		const HWND window = GetForegroundWindow();
		DWORD pid = 0;
		wchar_t kind[16] = {};
		if (window) GetWindowThreadProcessId(window, &pid);
		return pid == game.pid || (window && GetClassNameW(window, kind, 16) && !wcscmp(kind, L"Ghost"));
	}

	// The game can be loading for minutes, or stand in a debugger.
	bool busy(const Game& game)
	{
		unsigned char loading = 0;
		BOOL debugged = FALSE;
		if (const uintptr_t flag = game.session->loading_flag) ReadProcessMemory(game.process, reinterpret_cast<const void*>(flag), &loading, 1, nullptr);
		return loading || (CheckRemoteDebuggerPresent(game.process, &debugged) && debugged);
	}

	void watch(Game& game, Seen& seen, HANDLE crash, HANDLE done)
	{
		uint32_t frames = 0;
		const ULONGLONG start = GetTickCount64();
		ULONGLONG still = 0, last = start, next_look = start;
		const HANDLE wait[] = { game.process, crash };
		for (;;)
		{
			const DWORD woken = WaitForMultipleObjects(2, wait, FALSE, kPoll);
			if (woken == WAIT_OBJECT_0 + 1)
			{
				on_crash(game, seen);
				seen.crashed = true;
				seen.crash_frames = game.session->frames;
				SetEvent(done);
			}
			else if (woken != WAIT_TIMEOUT) return;

			const ULONGLONG tick = GetTickCount64(), passed = (std::min)(tick - last, ULONGLONG { 2 * kPoll });
			last = tick;
			if (const uint32_t frames_now = game.session->frames; frames_now != frames)
			{
				if (seen.hung) seen.pauses += "Pictures came again at " + local_time(now()) + "\n";
				frames = frames_now;
				seen.hung = false;
				seen.last_frame = now();
				still = 0;
			}
			else if (!seen.hung)
			{
				// Only time that the game spends in front counts: behind other windows it draws nothing.
				const bool crashed_here = seen.crashed && seen.crash_frames == frames;
				still = frames && !crashed_here && in_front(game) && !busy(game) ? still + passed : 0;
				if (still >= game.session->hang_seconds * 1000ull)
				{
					seen.hung = true;
					on_hang(game, seen);
				}
			}
			if (tick >= next_look)
			{
				// More often at the start, when most of the modules come in.
				next_look = tick + (tick - start < kLook ? kLook / 12 : kLook);
				look_again(game, seen);
			}
		}
	}

	// The renderer writes the last lines of its logs after the game is gone.
	void wait_for_renderer(const Game& game)
	{
		std::vector<HANDLE> children;
		const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		PROCESSENTRY32W p {};
		p.dwSize = sizeof p;
		for (BOOL more = Process32FirstW(all, &p); more && children.size() < MAXIMUM_WAIT_OBJECTS; more = Process32NextW(all, &p))
		{
			if (p.th32ParentProcessID != game.pid || p.th32ProcessID == GetCurrentProcessId()) continue;
			const HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.th32ProcessID);
			// An older process has a parent that had the same id before the game.
			if (child && report::created_at(child) >= game.created) children.push_back(child);
			else if (child) CloseHandle(child);
		}
		CloseHandle(all);
		if (!children.empty()) WaitForMultipleObjects(static_cast<DWORD>(children.size()), children.data(), TRUE, kRendererWait);
	}

	struct Ending
	{
		std::string text;
		const wchar_t* heading;  // of the window, or null for none
	};

	// Crash Logger takes a crash before this program hears of it, writes its own log and ends the game with exit code 0.
	std::string crash_logger_file(const std::vector<Entry>& logs)
	{
		for (const Entry& e : logs)
			if (e.name.starts_with("crash-logs/") && e.data.find("Exception: EXCEPTION_") != std::string::npos) return e.name;
		return {};
	}

	Ending how_it_ended(const Game& game, const Seen& seen, DWORD code, const std::string& other_log)
	{
		const bool closing = game.session->quitting != 0, exited = game.session->exited != 0;
		// -1 is what PowerShell's Stop-Process and other programs that end the game leave behind.
		const bool exception = code >= 0xC0000000 && code != 0xFFFFFFFF;
		// Another mod's handler can bring the game back after a crash. Then it went on drawing and ended like any other time.
		const bool went_on = exited && !code && game.session->frames > seen.crash_frames + 60;
		if (seen.crashed && !went_on)
		{
			if (closing) return { "It crashed while it was closing: see " + seen.last_crash, nullptr };
			return { "It crashed: see " + seen.last_crash, L"New Vegas RTX crashed." };
		}
		if (!seen.crashed && !closing && !other_log.empty()) return { "It crashed: see " + other_log, L"New Vegas RTX crashed." };
		if (seen.hung) return { "It no longer responded and was ended", L"New Vegas RTX stopped responding." };
		if (!exception && (closing || !code)) return { seen.crashed ? "It was closed normally, after a crash that another mod caught: see " + seen.last_crash : "It was closed normally", nullptr };
		if (closing) return { "It crashed while it was closing, too suddenly for a crash report", nullptr };
		if (exception) return { "It crashed, too suddenly for a crash report", L"New Vegas RTX crashed." };
		if (exited) return { "It ended itself with an error", L"New Vegas RTX closed unexpectedly." };
		return { "It was ended from outside, for example with the Task Manager", L"New Vegas RTX closed unexpectedly." };
	}

	std::string version(const std::vector<Entry>& files)
	{
		// The first line of VERSION.txt: "New Vegas RTX, <version>. ..."
		const auto file = std::find_if(files.begin(), files.end(), [](const Entry& e) { return e.name == "VERSION.txt"; });
		std::string line = file == files.end() ? std::string() : file->data;
		line.resize((std::min)(line.find_first_of("\r\n"), line.size()));
		return line.empty() ? "unknown, there is no VERSION.txt" : line;
	}

	std::string session_text(const Game& game, const Seen& seen, const Ending& ending, DWORD code, uint64_t ended, const std::string& system, const std::string& installed, const std::vector<Entry>& files)
	{
		const auto& s = *game.session;
		const uint64_t seconds = (ended - game.created) / 10000000;
		std::string out = "New Vegas RTX problem report\n\nVersion: " + version(files);
		out += "\nHow the game ended: " + ending.text + "\nExit code: " + (code > 0xFFFF ? exception_name(code) : std::to_string(code));
		out += "\nStart: " + local_time(game.created) + "\nEnd: " + local_time(ended) + format(" (after %llu min %llu s)", seconds / 60, seconds % 60);
		out += format("\nFrames: %u", s.frames) + (seen.last_frame ? ", the last one at " + local_time(seen.last_frame) : "");
		const std::string place = utf8(const_cast<const char*>(s.place));
		out += "\nLast place: " + (place.empty() ? "none, no game was loaded" : place) + "\n" + seen.pauses;
		out += "\n" + system;
		MEMORYSTATUSEX m { sizeof m };
		GlobalMemoryStatusEx(&m);
		out += format("Memory: %llu MB, %llu MB of it free after the game\n", m.ullTotalPhys >> 20, m.ullAvailPhys >> 20);
		if (seen.looked) out += format("The game's own address space: %u of %u MB in use, the largest free piece has %u MB, seen at ", game.addresses.used,
			game.addresses.total, game.addresses.largest_free) + local_time(seen.looked) + "\n";
		out += format("Mod Organizer 2's virtual file system: %s\n", GetModuleHandleW(L"usvfs_x86.dll") ? "yes" : "no");
		return out + "\nInstalled files:\n" + installed;
	}

	int run()
	{
		// The mods beside the game that get loaded by the name of a Windows DLL stay out of this program.
		SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
		Game game;
		HANDLE crash = nullptr, done = nullptr;
		if (!open_game(game, crash, done))
		{
			if (!game.pid) MessageBoxW(nullptr, L"The game starts this program by itself and it makes a report when the game ends. You do not need to open it.", L"New Vegas RTX", MB_ICONINFORMATION);
			return 1;
		}
		CreateDirectoryW((game.folder + L"rtx-remix").c_str(), nullptr);
		CreateDirectoryW(game.logs.c_str(), nullptr);
		const std::string system = system_facts(), installed = installed_files(game);
		std::vector<Entry> logs, settings, remix;
		add_settings(settings, game);
		Seen seen;
		watch(game, seen, crash, done);

		DWORD code = 0;
		GetExitCodeProcess(game.process, &code);
		const uint64_t ended = now();
		// The game's logs first, before a new start of the game can empty them.
		add_game_logs(logs, game);
		// Mod Organizer 2's Root Builder can take its files out of the game's folder while the renderer still closes.
		const auto look = [&] {
			std::vector<Entry> set, log;
			add_settings(set, game);
			take_newer(settings, std::move(set));
			add_remix_logs(log, game);
			take_newer(remix, std::move(log));
		};
		look();
		wait_for_renderer(game);
		look();
		for (auto* more : { &remix, &settings }) logs.insert(logs.end(), std::make_move_iterator(more->begin()), std::make_move_iterator(more->end()));

		const Ending ending = how_it_ended(game, seen, code, crash_logger_file(logs));
		std::vector<Entry> zip { { "session.txt", session_text(game, seen, ending, code, ended, system, installed, logs), ended }, { "loadorder.txt", load_order(game), ended } };
		zip.insert(zip.end(), std::make_move_iterator(logs.begin()), std::make_move_iterator(logs.end()));
		const auto names = user_names();
		for (Entry& e : zip)
		{
			hide_names(e.data, names, e.name.ends_with(".dmp"));
			hide_names(e.name, names, true);
		}

		const std::wstring archive = game.logs + L"archive\\";
		CreateDirectoryW(archive.c_str(), nullptr);
		const std::string name = "NewVegasRTX-report_" + local_time(game.created, true) + ".zip";
		const std::wstring path = archive + std::wstring(name.begin(), name.end());
		if (!write_zip(path, zip)) return 2;
		delete_old_zips(archive);
		for (const std::wstring& file : seen.files) DeleteFileW(file.c_str());
		if (ending.heading && !GetSystemMetrics(SM_SHUTTINGDOWN)) show_window(ending.heading, path);
		return 0;
	}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, wchar_t*, int) { return run(); }
