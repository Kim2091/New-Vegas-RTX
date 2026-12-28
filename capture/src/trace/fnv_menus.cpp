// Fallout: New Vegas: the world behind the open Pip-Boy stays live. See docs/how-it-works.md, "The Pip-Boy".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cstdlib>
#include <cstring>

namespace
{
	using ScreenDraw = void(__thiscall*)(void* main);
	ScreenDraw g_screen_draw;   // what the engine's call reached before the guard
	bool g_ready, g_live;

	template <class T> T* at(const fnv::addr::Address& a) { return reinterpret_cast<T*>(a.address); }

	// Stands in for the engine's call that draws the Pip-Boy's screen (thiscall without arguments). With the Pip-Boy up it
	// waits for the interface's update, which needs the lock that this thread holds while it draws the picture behind the
	// menus: the wait never ends. The engine draws the screen again right after that picture, without the lock.
	void __fastcall draw_screen_without_lock(void* main, void*)
	{
		const auto* lock = at<const volatile CRITICAL_SECTION>(fnv::addr::kInterfaceLock);
		if (lock->OwningThread == reinterpret_cast<HANDLE>(static_cast<uintptr_t>(GetCurrentThreadId()))) return;
		g_screen_draw(main);
	}
}

void fnv::keep_world_behind_pipboy(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	if (!known_exe()) return;
	const auto say = [log](const char* what) { if (log) { fprintf(log, "FNV Pip-Boy: %s\n", what); fflush(log); } };
	if (!replace_call(addr::kPipBoyScreenCall, reinterpret_cast<void*>(&draw_screen_without_lock), reinterpret_cast<void**>(&g_screen_draw)))
		return say("the picture behind it stays the saved one (another mod changed the call that draws its screen)");
	g_ready = true;
	const char* wanted = std::getenv("FNV_PROXY_PIPBOY");
	set_live_pipboy(wanted ? std::strcmp(wanted, "saved") != 0 : !wants_original());
	say(g_live ? "the world behind it stays live (FNV_PROXY_PIPBOY=saved shows the saved picture, as the game does)" : "the picture behind it stays the saved one, as in the game");
}

bool fnv::set_live_pipboy(bool live)
{
	g_live = live && g_ready;
	return g_live == live;
}

void fnv::ask_for_world_behind_pipboy()
{
	if (!g_live) return;
	const auto manager = *at<const uintptr_t>(addr::kInterfaceManager);
	if (!manager || *reinterpret_cast<const uint32_t*>(manager + addr::kPipBoyState) == addr::kPipBoyClosed) return;
	// Outside of menus the engine draws the world itself, and would then draw it a second time over the ray traced picture.
	if (reinterpret_cast<bool(__cdecl*)()>(addr::kIsInMenuMode.address)()) *at<unsigned char>(addr::kMenuBackgroundWanted) = 1;
}
