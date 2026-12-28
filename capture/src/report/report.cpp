#include "report.hpp"
#include <cstdlib>
#include <cstring>

namespace
{
	constexpr DWORD kCrashWait = 20000;        // milliseconds a crashed game waits for its report
	constexpr ULONGLONG kUpdateEvery = 5000;

	report::Session* g_session = nullptr;
	HANDLE g_crash = nullptr, g_done = nullptr;
	HANDLE g_reporter = nullptr;
	FILE* g_log = nullptr;
	bool (*g_quitting)() = nullptr;
	LPTOP_LEVEL_EXCEPTION_FILTER g_next_filter = nullptr;
	volatile LONG g_reporting = 0;

	struct Start { std::wstring reporter, folder, command; };

	bool quitting() { return g_quitting && g_quitting(); }

	// Runs first when nobody handled an exception. The report is written from outside, since a 32-bit game that crashes often has
	// no memory left. The handler that was there before, of another mod or of the game, runs afterwards as if this one were not there.
	LONG WINAPI on_crash(EXCEPTION_POINTERS* e)
	{
		if (g_reporter && InterlockedExchange(&g_reporting, 1) == 0)
		{
			g_session->crash_thread = GetCurrentThreadId();
			g_session->crash_pointers = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(e));
			g_session->quitting = quitting();
			ResetEvent(g_done);
			SetEvent(g_crash);
			const HANDLE either[] = { g_done, g_reporter };
			WaitForMultipleObjects(2, either, FALSE, kCrashWait);
			InterlockedExchange(&g_reporting, 0);
		}
		return g_next_filter ? g_next_filter(e) : EXCEPTION_CONTINUE_SEARCH;
	}

	// Some launchers take a game for running as long as anything in its job runs. The reporter leaves the job where that is allowed,
	// but not under Mod Organizer 2, whose virtual file system it needs.
	DWORD out_of_job()
	{
		BOOL in_job = FALSE;
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
		if (GetModuleHandleW(L"usvfs_x86.dll") || !IsProcessInJob(GetCurrentProcess(), nullptr, &in_job) || !in_job) return 0;
		if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &limits, sizeof limits, nullptr)) return 0;
		return limits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_BREAKAWAY_OK ? CREATE_BREAKAWAY_FROM_JOB : 0;
	}

	DWORD WINAPI start_reporter(void* what)
	{
		Start* const s = static_cast<Start*>(what);
		STARTUPINFOW si {};
		si.cb = sizeof si;
		PROCESS_INFORMATION pi {};
		const DWORD flags = CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS;
		const auto create = [&](DWORD more) {
			return CreateProcessW(s->reporter.c_str(), s->command.data(), nullptr, nullptr, FALSE, flags | more, nullptr, s->folder.c_str(), &si, &pi) != FALSE; };
		const DWORD leave = out_of_job();
		const bool started = (leave && create(leave)) || create(0);
		if (started)
		{
			CloseHandle(pi.hThread);
			g_reporter = pi.hProcess;
		}
		if (g_log)
		{
			if (started) fprintf(g_log, "Problem report: made by process %lu when the game ends\n", pi.dwProcessId);
			else fprintf(g_log, "Problem report: none, the reporter did not start (error %lu)\n", GetLastError());
			fflush(g_log);
		}
		delete s;
		return 0;
	}
}

bool report::wanted()
{
	const char* const own = std::getenv("FNV_PROXY_REPORTER");
	if (own && (*own == '0' || *own == '1')) return *own == '1';
	const char* const commands = std::getenv("FNV_PROXY_COMMANDS");
	return !commands || *commands != '1';
}

void report::start(const Game& game, FILE* log)
{
	if (g_session) return;
	const DWORD pid = GetCurrentProcessId();
	const uint64_t created = created_at(GetCurrentProcess());
	wchar_t name[96];
	object_name(name, L"memory", pid, created);
	const HANDLE memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Session), name);
	object_name(name, L"crash", pid, created);
	g_crash = CreateEventW(nullptr, FALSE, FALSE, name);
	object_name(name, L"done", pid, created);
	g_done = CreateEventW(nullptr, FALSE, FALSE, name);
	Session* const s = memory && g_crash && g_done ? static_cast<Session*>(MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Session))) : nullptr;
	if (!s) return;
	s->hang_seconds = game.hang_seconds;
	s->loading_flag = game.loading_flag;
	s->size = sizeof(Session);
	g_quitting = game.quitting;
	g_log = log;
	g_session = s;

	// The folder ends without its backslash, which would take the quotation mark behind it along.
	std::wstring folder = game.folder;
	while (!folder.empty() && folder.back() == L'\\') folder.pop_back();
	auto* const what = new Start { game.reporter, game.folder, L"\"" + game.reporter + L"\" --pid " + std::to_wstring(pid) + L" --created " +
		std::to_wstring(created) + L" --game \"" + folder + L"\"" };
	if (const HANDLE thread = CreateThread(nullptr, 0, start_reporter, what, 0, nullptr)) CloseHandle(thread);
	else delete what;
}

report::Session* report::on_frame()
{
	if (!g_session) return nullptr;
	// Set at the first frame, after the script extender and its plugins have set theirs, so that this one runs before them.
	if (++g_session->frames == 1) g_next_filter = SetUnhandledExceptionFilter(on_crash);
	static ULONGLONG next = 0;
	const ULONGLONG now = GetTickCount64();
	if (now < next) return nullptr;
	next = now + kUpdateEvery;
	return g_session;
}

void report::on_exit()
{
	if (!g_session) return;
	g_session->quitting |= quitting();
	g_session->exited = 1;
}
