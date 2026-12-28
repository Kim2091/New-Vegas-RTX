// Fallout: New Vegas camera position. The engine draws relative to the camera: SetupCamera stores the camera's world
// position (fnv::addr::kCameraPosition), the engine subtracts it from every world and bone matrix it uploads, and
// Direct3D gets a view matrix that only rotates. The capture would then see a camera fixed at the origin and a world
// that slides past it. Here the view matrix of SetupCamera gets the position back, so the camera moves and the
// world stays put. World transforms set under that view get the position added, so fixed-function draws land where
// they did. The game's own memory is only read.
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace
{
	FILE* g_log = nullptr;
	bool g_game = false;     // the exe matches the address table
	bool g_enabled = false;  // the correction is on
	bool g_call_site_intact = false;  // SetupCamera and its view call are as in the address table

	// The camera position put into the current view, while the current view is the corrected one.
	bool g_view_corrected = false;
	D3DMATRIX g_last_view = {}, g_last_projection = {};  // as passed on, for dumps
	double g_camera[3] = {};

	struct Stats
	{
		unsigned views_engine = 0, views_corrected = 0, views_other = 0, worlds_corrected = 0;
	} g_stats;
	unsigned g_logged_views = 0, g_logged_other = 0;

	bool readable(uintptr_t address, size_t size)
	{
		MEMORY_BASIC_INFORMATION mbi{};
		if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi)) return false;
		if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
		return address + size <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
	}

	bool code_matches(uintptr_t address, const unsigned char* code, size_t size)
	{
		return readable(address, size) && std::memcmp(reinterpret_cast<const void*>(address), code, size) == 0;
	}

	bool module_of(uintptr_t address, char* out, size_t size);

	// A view that only rotates: rows 0-2 orthonormal, no translation. The engine's camera-relative views look so.
	bool rotation_only(const D3DMATRIX& m)
	{
		for (int j = 0; j < 3; ++j)
			if (std::fabs(m.m[3][j]) > 1e-3f) return false;
		for (int i = 0; i < 3; ++i)
		{
			if (std::fabs(m.m[i][3]) > 1e-4f) return false;
			for (int k = 0; k < 3; ++k)
			{
				const float d = m.m[i][0] * m.m[k][0] + m.m[i][1] * m.m[k][1] + m.m[i][2] * m.m[k][2];
				if (std::fabs(d - (i == k ? 1.f : 0.f)) > 1e-3f) return false;
			}
		}
		return std::fabs(m.m[3][3] - 1.f) < 1e-4f;
	}

	// Camera positions seen in a report period, so the main camera shows next to the others (menus, local map).
	struct Seen
	{
		float pos[3];
		unsigned count;
	};
	Seen g_seen[6] = {};
	bool g_seen_more = false;

	void note_camera(const float* c)
	{
		for (Seen& p : g_seen)
			if (p.count && std::fabs(p.pos[0] - c[0]) < 64.f && std::fabs(p.pos[1] - c[1]) < 64.f && std::fabs(p.pos[2] - c[2]) < 64.f)
			{
				p.count++;
				return;
			}
		for (Seen& p : g_seen)
			if (!p.count)
			{
				p = Seen{ { c[0], c[1], c[2] }, 1 };
				return;
			}
		g_seen_more = true;
	}

	bool switched_off(const char* name)
	{
		const char* v = std::getenv(name);
		return v && (v[0] == '0' || v[0] == 'n' || v[0] == 'N' || v[0] == 'f' || v[0] == 'F');
	}
}

namespace
{
	uint32_t exe_time_stamp()
	{
		const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
		if (!base || !readable(reinterpret_cast<uintptr_t>(base), 0x40)) return 0;
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
		const uintptr_t nt = reinterpret_cast<uintptr_t>(base) + dos->e_lfanew;
		if (!readable(nt, sizeof(IMAGE_NT_HEADERS32))) return 0;
		const auto* h = reinterpret_cast<const IMAGE_NT_HEADERS32*>(nt);
		return h->Signature == IMAGE_NT_SIGNATURE ? h->FileHeader.TimeDateStamp : 0;
	}
}

void fnv::init(FILE* log)
{
	using namespace fnv::addr;
	g_log = log;
	// The exe is known by its link time stamp; the code bytes only decide how the engine's view is recognised, so a
	// mod that hooks SetupCamera does not switch the correction off.
	g_game = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) == 0x00400000 && exe_time_stamp() == kExeTimeStamp &&
		readable(kCameraPosition.address, 12);
	g_call_site_intact = g_game && code_matches(kSetupCamera.address, kSetupCameraCode, sizeof kSetupCameraCode) &&
		code_matches(kSetViewCall, kSetViewCallCode, sizeof kSetViewCallCode);
	g_enabled = g_game && !switched_off("FNV_PROXY_CAMERA");
	if (!log) return;
	if (!g_game)
		fprintf(log, "Fallout: New Vegas camera position: off, the exe is not FalloutNV.exe %s\n", kSetupCamera.version);
	else
		fprintf(log, "Fallout: New Vegas camera position: FalloutNV.exe %s found, correction %s; %s\n", kSetupCamera.version,
			g_enabled ? "on" : "off (FNV_PROXY_CAMERA=0)",
			g_call_site_intact ? "the camera routine is unchanged, its view call is recognised by where it comes from"
			                   : "the camera routine was changed by another mod: a view that only rotates while the engine "
			                     "has a camera position is taken as the engine's");
	fflush(log);
}

bool fnv::known_exe() { return g_game; }

namespace
{
	const D3DMATRIX* on_set_transform_impl(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m, const void* caller,
		D3DMATRIX* storage);
}

const D3DMATRIX* fnv::on_set_transform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m, const void* caller,
	D3DMATRIX* storage)
{
	const D3DMATRIX* passed = on_set_transform_impl(state, m, caller, storage);
	if (g_game && passed)
	{
		if (state == D3DTS_VIEW) g_last_view = *passed;
		else if (state == D3DTS_PROJECTION) g_last_projection = *passed;
	}
	return passed;
}

void fnv::dump_draw(FILE* log, uint64_t vs_hash, const float (*c)[4])
{
	if (!g_game || !log) return;
	fprintf(log, "    fnv vs %016llx", static_cast<unsigned long long>(vs_hash));
	for (int r = 0; r < 24; ++r) fprintf(log, " c%d(%.9g %.9g %.9g %.9g)", r, c[r][0], c[r][1], c[r][2], c[r][3]);
	const D3DMATRIX& v = g_last_view;
	const D3DMATRIX& p = g_last_projection;
	fprintf(log, "\n    fnv view");
	for (int r = 0; r < 4; ++r) fprintf(log, " (%.9g %.9g %.9g %.9g)", v.m[r][0], v.m[r][1], v.m[r][2], v.m[r][3]);
	fprintf(log, " projection");
	for (int r = 0; r < 4; ++r) fprintf(log, " (%.9g %.9g %.9g %.9g)", p.m[r][0], p.m[r][1], p.m[r][2], p.m[r][3]);
	fprintf(log, " camera (%.3f %.3f %.3f)\n", g_camera[0], g_camera[1], g_camera[2]);
}

namespace
{
const D3DMATRIX* on_set_transform_impl(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m, const void* caller,
	D3DMATRIX* storage)
{
	using namespace fnv::addr;
	if (!g_enabled || !m) return m;

	if (state == D3DTS_VIEW)
	{
		const uintptr_t from = reinterpret_cast<uintptr_t>(caller);
		// Inside SetupCamera: the engine's view, also when another mod's detour runs before the routine's own body.
		bool engine = from > kSetupCamera.address && from < kSetupCameraEnd.address;
		if (!engine && !g_call_site_intact)
		{
			// The routine was rewritten by another mod, so its calls come from elsewhere. The engine's convention still
			// holds: its views only rotate and the camera position is stored in the global.
			engine = rotation_only(*m);
		}
		if (!engine)
		{
			// Not the engine's camera: the camera position says nothing about this view, and world transforms under it
			// are left alone.
			g_view_corrected = false;
			g_stats.views_other++;
			if (g_log && g_logged_other < 4)
			{
				g_logged_other++;
				char where[MAX_PATH + 32];
				if (!module_of(from, where, sizeof where)) snprintf(where, sizeof where, "no module");
				fprintf(g_log, "FNV: a view matrix set from %p (%s), outside the engine's camera routine, passed on unchanged; "
					"translation (%.2f %.2f %.2f)%s\n", caller, where, m->m[3][0], m->m[3][1], m->m[3][2],
					rotation_only(*m) ? ", only rotates" : "");
				fflush(g_log);
			}
			return m;
		}
		g_stats.views_engine++;
		// The engine keeps its own copy of fLODLandDropAmount, taken once while the scene graph is built, which can
		// come after the settings were set, so the copy is kept at the proxy's value.
		if (const float drop = fnv::lod_drop(); std::isfinite(drop))
		{
			float* copy = reinterpret_cast<float*>(kLodLandDrop.address);
			if (*copy != drop) *copy = drop;
		}
		float c[3];
		std::memcpy(c, reinterpret_cast<const void*>(kCameraPosition.address), sizeof c);
		if (!std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2]) || (c[0] == 0.f && c[1] == 0.f && c[2] == 0.f))
		{
			// The engine drew this camera in absolute coordinates, or the position is not usable.
			g_view_corrected = false;
			return m;
		}
		for (int i = 0; i < 3; ++i) g_camera[i] = c[i];
		note_camera(c);

		// view' = translate(-camera) * view, with row vectors: the rotation rows stay, the translation row moves.
		*storage = *m;
		for (int j = 0; j < 3; ++j)
			storage->m[3][j] = static_cast<float>(m->m[3][j] - (g_camera[0] * m->m[0][j] + g_camera[1] * m->m[1][j] + g_camera[2] * m->m[2][j]));
		g_view_corrected = true;
		g_stats.views_corrected++;
		if (g_log && g_logged_views < 3)
		{
			g_logged_views++;
			fprintf(g_log, "FNV: camera at (%.2f %.2f %.2f): view translation (%.3f %.3f %.3f) -> (%.3f %.3f %.3f)\n", c[0], c[1],
				c[2], m->m[3][0], m->m[3][1], m->m[3][2], storage->m[3][0], storage->m[3][1], storage->m[3][2]);
			fflush(g_log);
		}
		return storage;
	}

	if (state == D3DTS_WORLD && g_view_corrected)
	{
		// world' = world * translate(camera), so world' * view' equals the game's world * view.
		*storage = *m;
		for (int j = 0; j < 3; ++j) storage->m[3][j] = static_cast<float>(m->m[3][j] + g_camera[j] * m->m[3][3]);
		g_stats.worlds_corrected++;
		return storage;
	}
	return m;
}
}

void fnv::report(FILE* log, unsigned frames)
{
	if (!g_game || !log) return;
	const double f = frames ? frames : 1;
	fprintf(log, "FNV camera position: views/frame from the engine's camera %.1f (corrected %.1f), from other code %.1f; "
		"world transforms corrected/frame %.1f; camera positions:",
		g_stats.views_engine / f, g_stats.views_corrected / f, g_stats.views_other / f, g_stats.worlds_corrected / f);
	for (const Seen& p : g_seen)
		if (p.count) fprintf(log, " (%.1f %.1f %.1f) x%u", p.pos[0], p.pos[1], p.pos[2], p.count);
	fprintf(log, "%s\n", g_seen_more ? " and others" : "");
	g_stats = Stats{};
	for (Seen& p : g_seen) p = Seen{};
	g_seen_more = false;
}

// ---------------------------------------------------------------- crash log
namespace
{
	FILE* g_crash_log = nullptr;
	LONG g_crashes = 0;

	// Writes "module.dll+0x1234" for an address inside a loaded module.
	bool module_of(uintptr_t address, char* out, size_t size)
	{
		HMODULE mod = nullptr;
		if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(address), &mod) || !mod)
			return false;
		char path[MAX_PATH] = {};
		GetModuleFileNameA(mod, path, MAX_PATH);
		const char* name = std::strrchr(path, '\\');
		snprintf(out, size, "%s+0x%lx", name ? name + 1 : path, static_cast<unsigned long>(address - reinterpret_cast<uintptr_t>(mod)));
		return true;
	}

	bool executable(uintptr_t address)
	{
		MEMORY_BASIC_INFORMATION mbi{};
		if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi)) return false;
		return mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE &&
			(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
	}

	LONG CALLBACK on_exception(EXCEPTION_POINTERS* info)
	{
		const EXCEPTION_RECORD* r = info->ExceptionRecord;
		const DWORD code = r->ExceptionCode;
		const bool fatal = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION ||
			code == EXCEPTION_PRIV_INSTRUCTION || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW ||
			code == EXCEPTION_IN_PAGE_ERROR || code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
		if (!fatal || !g_crash_log || InterlockedIncrement(&g_crashes) > 8) return EXCEPTION_CONTINUE_SEARCH;

		FILE* log = g_crash_log;
		const CONTEXT* c = info->ContextRecord;
		char where[MAX_PATH + 32];
		if (!module_of(reinterpret_cast<uintptr_t>(r->ExceptionAddress), where, sizeof where)) snprintf(where, sizeof where, "no module");
		fprintf(log, "\n==== exception %08lx at %p (%s), thread %lu ====\n", code, r->ExceptionAddress, where, GetCurrentThreadId());
		if (code == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
			fprintf(log, "  %s address %08lx\n",
				r->ExceptionInformation[0] == 0 ? "reading" : r->ExceptionInformation[0] == 1 ? "writing" : "executing",
				static_cast<unsigned long>(r->ExceptionInformation[1]));
		fprintf(log, "  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx\n", c->Eax, c->Ebx,
			c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
		fprintf(log, "  A handled exception also shows here. A crash is the last one in the file.\n  Return addresses on the stack:\n");
		if (code != EXCEPTION_STACK_OVERFLOW)
		{
			MEMORY_BASIC_INFORMATION mbi{};
			uintptr_t sp = c->Esp & ~static_cast<uintptr_t>(3);
			if (VirtualQuery(reinterpret_cast<const void*>(sp), &mbi, sizeof mbi) && mbi.State == MEM_COMMIT &&
				!(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
			{
				const uintptr_t end = (std::min)(reinterpret_cast<uintptr_t>(mbi.BaseAddress) + static_cast<uintptr_t>(mbi.RegionSize), sp + static_cast<uintptr_t>(4096));
				int shown = 0;
				for (; sp + 4 <= end && shown < 32; sp += 4)
				{
					const uintptr_t v = *reinterpret_cast<const uintptr_t*>(sp);
					if (v < 0x10000 || !executable(v) || !module_of(v, where, sizeof where)) continue;
					fprintf(log, "    [esp+%03lx] %08lx %s\n", static_cast<unsigned long>(sp - c->Esp), static_cast<unsigned long>(v), where);
					shown++;
				}
			}
		}
		fflush(log);
		return EXCEPTION_CONTINUE_SEARCH;
	}
}

void crashlog::install(FILE* log)
{
	if (!log || g_crash_log) return;
	g_crash_log = log;
	AddVectoredExceptionHandler(1, on_exception);
}
