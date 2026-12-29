// Fallout: New Vegas: Print Screen takes one screenshot, the renderer's. See docs/how-it-works.md, "Screenshots".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cstdlib>
#include <cstring>

namespace
{
	void __cdecl take_nothing(const char*) {}
}

void fnv::leave_screenshots_to_remix(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	if (!known_exe()) return;
	const auto say = [log](const char* what) { if (log) { std::fprintf(log, "FNV screenshots: %s\n", what); std::fflush(log); } };
	const char* wanted = std::getenv("FNV_PROXY_SCREENSHOT");
	if (wanted ? !std::strcmp(wanted, "game") : wants_original()) return say("Print Screen also saves the game's ScreenShot<n>.bmp");
	void* next = nullptr;
	const auto put = [&next](void* what) { return replace_call(addr::kScreenshotKeyCall, what, &next); };
	if (!put(reinterpret_cast<void*>(&take_nothing))) return say("the game's own stay on (another mod changed the call for the key)");
	if (next != reinterpret_cast<void*>(addr::kSaveScreenshot.address))
	{
		// Another mod's function takes them, so it keeps the key.
		put(next);
		return say("the function of another mod keeps the key as well");
	}
	say("the game's own is off, Remix's takes the key (FNV_PROXY_SCREENSHOT=game keeps both)");
}
