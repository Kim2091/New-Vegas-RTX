// Fallout: New Vegas: a clock that is fine enough for frames shorter than a tick of the system. See docs/how-it-works.md, "The clock".
#include "fnv.hpp"
#include <cstdlib>
#include <cstring>

namespace
{
	DWORD g_first_ms;
	LARGE_INTEGER g_first, g_rate;

	// GetTickCount in steps of one millisecond instead of 15.6.
	DWORD WINAPI fine_tick_count()
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return g_first_ms + static_cast<DWORD>((now.QuadPart - g_first.QuadPart) * 1000 / g_rate.QuadPart);
	}

	// The exe's pointer to a function of another module, or null when the exe does not import it by name.
	uintptr_t* import_slot(const char* module, const char* function)
	{
		auto* const base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
		const auto& where = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (!where.VirtualAddress) return nullptr;
		for (auto* from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + where.VirtualAddress); from->Name; ++from)
		{
			if (_stricmp(reinterpret_cast<const char*>(base + from->Name), module) != 0 || !from->OriginalFirstThunk) continue;
			const auto* name = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + from->OriginalFirstThunk);
			auto* slot = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + from->FirstThunk);
			for (; name->u1.AddressOfData; ++name, ++slot)
				if (!IMAGE_SNAP_BY_ORDINAL32(name->u1.Ordinal) &&
					!std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name, function))
					return reinterpret_cast<uintptr_t*>(&slot->u1.Function);
		}
		return nullptr;
	}
}

void fnv::use_fine_clock(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	if (!fnv::known_exe()) return;
	const auto say = [log](const char* what) { if (log) { fprintf(log, "FNV clock: %s\n", what); fflush(log); } };
	if (const char* v = std::getenv("FNV_PROXY_CLOCK"); v && v[0] == '0')
		return say("the game keeps the system's coarse clock (FNV_PROXY_CLOCK=0)");

	uintptr_t* const slot = import_slot("KERNEL32.dll", "GetTickCount");
	if (!slot) return say("the game keeps its own (GetTickCount is not among its imports)");
	if (*slot != reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTickCount")))
		return say("another mod already gives the game a clock, and it stays");

	DWORD before;
	if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &before)) return say("the game keeps its own (write failed)");
	QueryPerformanceFrequency(&g_rate);
	QueryPerformanceCounter(&g_first);
	g_first_ms = GetTickCount();
	*slot = reinterpret_cast<uintptr_t>(&fine_tick_count);
	VirtualProtect(slot, sizeof *slot, before, &before);

	// Sleep and timeGetTime follow the system's timer, whose step is a whole tick unless a program asks for less.
	using Period = UINT(WINAPI*)(UINT);
	const HMODULE winmm = LoadLibraryW(L"winmm.dll");
	const auto begin = winmm ? reinterpret_cast<Period>(GetProcAddress(winmm, "timeBeginPeriod")) : nullptr;
	say(begin && begin(1) == 0 ? "in steps of one millisecond" : "in steps of one millisecond, but Sleep stays coarse");
}
