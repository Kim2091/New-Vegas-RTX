// Fallout: New Vegas: the weapon in the player's hands always has a field of view of its own. See docs/how-it-works.md,
// "The weapon in the player's hands".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace
{
	// In degrees. The runtime takes two cameras for one when their fields of view differ by less than 0.06.
	constexpr float kApart = 0.25f;

	// Stands in for PlayerCharacter::Get1stPersonFOV, which only the drawing of the world and the weapon calls. The player's
	// own values stay as they are.
	float __fastcall held_field_of_view(uintptr_t player)
	{
		const float world = *reinterpret_cast<const float*>(player + fnv::addr::kPlayerWorldFov);
		const float held = *reinterpret_cast<const float*>(player + fnv::addr::kPlayerHeldFov);
		return std::fabs(held - world) < kApart ? world + kApart : held;
	}
}

void fnv::tell_held_objects_apart(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	if (!known_exe()) return;
	const auto say = [log](const char* what) { if (log) { std::fprintf(log, "FNV held objects: %s\n", what); std::fflush(log); } };
	const char* wanted = std::getenv("FNV_PROXY_HELD_FOV");
	if (wanted ? !std::strcmp(wanted, "game") : wants_original()) return say("drawn with the game's field of view");
	auto* const code = reinterpret_cast<unsigned char*>(addr::kHeldFov.address);
	if (std::memcmp(code, addr::kHeldFovCode, sizeof addr::kHeldFovCode)) return say("left alone (another mod changed the function for their field of view)");
	unsigned char jump[5] = { 0xE9 };
	const auto way = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&held_field_of_view) - (addr::kHeldFov.address + sizeof jump));
	std::memcpy(jump + 1, &way, sizeof way);
	DWORD before;
	if (!VirtualProtect(code, sizeof jump, PAGE_EXECUTE_READWRITE, &before)) return say("left alone (write failed)");
	std::memcpy(code, jump, sizeof jump);
	VirtualProtect(code, sizeof jump, before, &before);
	FlushInstructionCache(GetCurrentProcess(), code, sizeof jump);
	say("their field of view always differs from the world's (FNV_PROXY_HELD_FOV=game leaves it as it is)");
}
