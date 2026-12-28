// Looks into the game from outside: its modules, its addresses, and at a crash the registers and the calls that led there.
#include "reporter.hpp"
#include <algorithm>
#include <dbghelp.h>
#include <psapi.h>

using reporter::format;

namespace
{
	template <typename T> bool peek(const reporter::Game& game, uint32_t at, T& out)
	{
		return ReadProcessMemory(game.process, reinterpret_cast<const void*>(uintptr_t { at }), &out, sizeof out, nullptr) != FALSE;
	}

	const reporter::Module* module_at(const reporter::Game& game, uint32_t address)
	{
		for (const auto& m : game.modules)
			if (address - m.base < m.size) return &m;
		return nullptr;
	}

	// "FalloutNV.exe+0x5a1234", or the bare address outside every module.
	std::string place(const reporter::Game& game, uint32_t address)
	{
		const auto* m = module_at(game, address);
		return m ? format("%s+0x%x", m->name.c_str(), address - m->base) : format("%08x (in no module)", address);
	}

	// Whether the bytes before `address` are a call, so that a function returns there: E8 with a distance, or FF /2 in its lengths.
	bool after_a_call(const reporter::Game& game, uint32_t address)
	{
		unsigned char c[7];
		if (!module_at(game, address) || !peek(game, address - 7, c)) return false;
		const auto indirect = [&c](int length) { return c[7 - length] == 0xFF && (c[8 - length] & 0x38) == 0x10; };
		return c[2] == 0xE8 || indirect(2) || indirect(3) || indirect(4) || indirect(6) || indirect(7);
	}

	// A C++ exception carries its types. The first one is what was thrown.
	std::string thrown(const reporter::Game& game, const EXCEPTION_RECORD& r)
	{
		uint32_t types = 0, first = 0, type = 0;
		char name[128] = {};
		if (r.NumberParameters < 3 || !peek(game, static_cast<uint32_t>(r.ExceptionInformation[2]) + 12, types) || !peek(game, types + 4, first) ||
			!peek(game, first + 4, type) || !peek(game, type + 8, name))
			return {};
		name[sizeof name - 1] = 0;
		return format(": %s", name);
	}

	void add_calls(std::string& out, const reporter::Game& game, const CONTEXT& c)
	{
		out += "\n[Call stack] by frame pointers, newest first. Code without them is missing here\n  " + place(game, c.Eip) + "\n";
		uint32_t frame[2] = { c.Ebp, 0 };
		for (int n = 0; n < 48; ++n)
		{
			const uint32_t at = frame[0];
			if (at & 3 || !peek(game, at, frame) || !module_at(game, frame[1])) break;
			out += "  " + place(game, frame[1]) + "\n";
			if (frame[0] <= at) break;
		}

		out += "\n[Stack] everything that looks like a return address. Some of these calls ended long ago\n";
		int shown = 0;
		for (uint32_t offset = 0; offset < 0x4000 && shown < 60; offset += 4)
		{
			uint32_t value = 0;
			if (!peek(game, c.Esp + offset, value)) break;
			if (!after_a_call(game, value)) continue;
			out += format("  esp+%04x  ", offset) + place(game, value) + "\n";
			++shown;
		}
	}
}

void reporter::look_at(Game& game)
{
	HMODULE handles[1024];
	DWORD size = 0;
	if (EnumProcessModules(game.process, handles, sizeof handles, &size))
	{
		std::vector<Module> modules;
		for (DWORD i = 0; i < (std::min)(size / static_cast<DWORD>(sizeof(HMODULE)), static_cast<DWORD>(std::size(handles))); ++i)
		{
			MODULEINFO info {};
			wchar_t path[MAX_PATH] = {};
			if (!GetModuleInformation(game.process, handles[i], &info, sizeof info) || !GetModuleFileNameExW(game.process, handles[i], path, MAX_PATH)) continue;
			Module m;
			m.base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(info.lpBaseOfDll));
			m.size = info.SizeOfImage;
			m.path = path;
			m.name = utf8(m.path.substr(m.path.find_last_of(L'\\') + 1));
			modules.push_back(std::move(m));
		}
		if (!modules.empty()) game.modules = std::move(modules);
	}

	uint64_t used = 0, free = 0, largest = 0;
	MEMORY_BASIC_INFORMATION piece {};
	for (const char* at = nullptr; VirtualQueryEx(game.process, at, &piece, sizeof piece) == sizeof piece;)
	{
		if (piece.State != MEM_FREE) used += piece.RegionSize;
		else
		{
			free += piece.RegionSize;
			largest = (std::max)(largest, uint64_t { piece.RegionSize });
		}
		const char* const next = static_cast<const char*>(piece.BaseAddress) + piece.RegionSize;
		if (next <= at) break;
		at = next;
	}
	if (used) game.addresses = { static_cast<unsigned>(used >> 20), static_cast<unsigned>((used + free) >> 20), static_cast<unsigned>(largest >> 20) };
}

std::string reporter::exception_name(uint32_t code)
{
	const char* what = "";
	switch (code)
	{
	case 0xC0000005: what = " (it used memory that is not there)"; break;
	case 0xC00000FD: what = " (stack overflow)"; break;
	case 0xC0000374: what = " (damaged heap)"; break;
	case 0xC0000409: what = " (it stopped itself after an internal error)"; break;
	case 0xC0000017: what = " (out of memory)"; break;
	case 0xC000001D: what = " (illegal instruction)"; break;
	case 0xC0000094: what = " (division by zero)"; break;
	case 0xC0000142: what = " (a DLL could not start)"; break;
	case 0x80000003: what = " (breakpoint)"; break;
	case 0xE06D7363: what = " (C++ exception)"; break;
	}
	return format("%08x%s", code, what);
}

std::string reporter::describe_crash(const Game& game)
{
	const auto& s = *game.session;
	std::string out = "New Vegas RTX crash report, " + local_time(now()) + "\n\n";
	EXCEPTION_POINTERS pointers {};
	EXCEPTION_RECORD r {};
	CONTEXT c {};
	if (!peek(game, s.crash_pointers, pointers) || !peek(game, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pointers.ExceptionRecord)), r) ||
		!peek(game, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pointers.ContextRecord)), c))
		return out + "The crash could not be read from the game's memory.\n";

	const auto where = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(r.ExceptionAddress));
	out += "Exception: " + exception_name(r.ExceptionCode);
	if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
		out += format(", %s address %08x", r.ExceptionInformation[0] == 0 ? "reading" : r.ExceptionInformation[0] == 1 ? "writing" : "executing",
			static_cast<uint32_t>(r.ExceptionInformation[1]));
	if (r.ExceptionCode == 0xE06D7363) out += thrown(game, r);
	out += format("\nAddress: %08x, ", where) + place(game, where);
	out += format("\nThread: %u, after %u frames%s\n", s.crash_thread, s.frames, s.quitting ? ", while the game was closing" : "");
	out += format("Address space: %u of %u MB in use, %u MB left, the largest free piece has %u MB\n", game.addresses.used, game.addresses.total,
		game.addresses.total - game.addresses.used, game.addresses.largest_free);
	out += format("\n[Registers]\n  eax %08x  ebx %08x  ecx %08x  edx %08x\n  esi %08x  edi %08x  ebp %08x  esp %08x\n", c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi, c.Ebp, c.Esp);
	add_calls(out, game, c);

	out += "\n[Modules] address, size, file\n";
	std::vector<Module> modules = game.modules;
	std::sort(modules.begin(), modules.end(), [](const Module& a, const Module& b) { return a.base < b.base; });
	for (const Module& m : modules) out += format("  %08x %7x  ", m.base, m.size) + utf8(m.path) + "\n";
	return out;
}

bool reporter::write_dump(const Game& game, const std::wstring& path, DWORD thread, uint32_t pointers)
{
	static const auto write = [] {
		const HMODULE m = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		return m ? reinterpret_cast<decltype(&MiniDumpWriteDump)>(GetProcAddress(m, "MiniDumpWriteDump")) : nullptr;
	}();
	if (!write) return false;
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) return false;
	MINIDUMP_EXCEPTION_INFORMATION crash { thread, reinterpret_cast<EXCEPTION_POINTERS*>(uintptr_t { pointers }), TRUE };
	// The stacks and what the threads are doing, but not the memory they use: a few MB at most.
	const auto kind = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithProcessThreadData);
	const bool written = write(game.process, game.pid, file, kind, pointers ? &crash : nullptr, nullptr, nullptr) != FALSE;
	CloseHandle(file);
	if (!written) DeleteFileW(path.c_str());
	return written;
}
