// Fallout: New Vegas: flat cards that imitate light and fog. The game's renderer has neither light in the air nor a lamp's
// glow, so its models carry glow, flare and beam cards and drifting fog cards. The path tracer makes both itself, and a card
// on top would be a second, wrong light. As in New Vegas RTX 1.4.0 they are left out, by what the engine knows about a shape
// and not by its model or texture, so those of mods are covered too. See docs/how-it-works.md, "Light and fog cards".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cstdlib>
#include <cstring>
#include <unordered_set>

namespace
{
	enum class Cards { Keep, LeaveLight, Leave };

	using FindReference = uintptr_t(__cdecl*)(uintptr_t object);

	FILE* g_log = nullptr;
	Cards g_cards = Cards::Keep;
	std::unordered_set<uint32_t> g_told;  // forms already named in the log

	constexpr size_t kMostTold = 64;
	constexpr unsigned kMostParents = 32, kMostControllers = 16;

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	const char* name_of(uintptr_t object)
	{
		const uintptr_t name = read<uintptr_t>(object + fnv::addr::kObjectName);
		return name >= 0x10000 ? reinterpret_cast<const char*>(name) : "";
	}

	bool faces_camera(uintptr_t object)
	{
		using namespace fnv::addr;
		for (unsigned depth = 0; depth < kMostParents && pointer(object); ++depth)
		{
			if (read<uintptr_t>(object) == kBillboardVtable.address) return true;
			object = read<uintptr_t>(object + kNodeParent);
		}
		return false;
	}

	// Whether a controller of this object, a shape or one of its properties, moves a texture.
	bool moves_texture(uintptr_t object)
	{
		using namespace fnv::addr;
		uintptr_t controller = read<uintptr_t>(object + kObjectController);
		for (unsigned i = 0; i < kMostControllers && pointer(controller); ++i)
		{
			const uintptr_t table = read<uintptr_t>(controller);
			if (table == kTextureTransformVtable.address || table == kTextureCoordinatesVtable.address) return true;
			controller = read<uintptr_t>(controller + kControllerNext);
		}
		return false;
	}

	bool texture_moves(uintptr_t shape)
	{
		using namespace fnv::addr;
		if (moves_texture(shape)) return true;
		for (uintptr_t at = shape + kShapeAlpha; at <= shape + kShapeLastProperty; at += 4)
			if (const uintptr_t property = read<uintptr_t>(at); pointer(property) && moves_texture(property)) return true;
		return false;
	}

	void tell(const char* what, uintptr_t shape, uint32_t reference, uint32_t form)
	{
		if (!g_log || g_told.size() >= kMostTold || !g_told.insert(form).second) return;
		std::fprintf(g_log, "FNV cards: %s left out: object %08x (form %08x), shape \"%.60s\"\n", what, reference, form, name_of(shape));
		std::fflush(g_log);
	}
}

bool fnv::left_out(uintptr_t shape)
{
	using namespace fnv::addr;
	if (g_cards == Cards::Keep) return false;
	const uintptr_t table = read<uintptr_t>(shape);
	if (table != kTriShapeVtable.address && table != kTriStripsVtable.address) return false;
	const uintptr_t shader = read<uintptr_t>(shape + kShapeShader), alpha = read<uintptr_t>(shape + kShapeAlpha);
	if (!pointer(shader) || !pointer(alpha) || read<uint32_t>(shader + kShaderKind) != kUnlitShader) return false;
	const uint16_t blend = read<uint16_t>(alpha + kAlphaFlags);
	if (!(blend & 1)) return false;
	const unsigned source = blend >> 1 & 15, target = blend >> 5 & 15;

	const bool adds = target == kBlendOne;
	const bool covers = (source == kBlendAlpha && target == kBlendInverseAlpha) || (source == kBlendInverseAlpha && target == kBlendAlpha);
	if (adds && !std::strncmp(name_of(shape), kPipBoyLightShell, sizeof kPipBoyLightShell - 1))
		return tell("the shell of the Pip-Boy's light", shape, 0, 0), true;
	const uint32_t flags = read<uint32_t>(shader + kShaderFlags);
	if (adds ? !(flags & kFollowsDaylight) && !faces_camera(shape) :
		!covers || g_cards != Cards::Leave || !(flags & kFadesFromTheSide) || !texture_moves(shape)) return false;

	const uintptr_t reference = reinterpret_cast<FindReference>(kFindReference.address)(shape);
	if (!pointer(reference) || read<uint8_t>(reference + kFormType) != kPlacedObject) return false;
	const uintptr_t base = read<uintptr_t>(reference + kReferenceBase);
	if (!pointer(base)) return false;
	// Light beams that a script switches with the hour are activators, as are neon, lasers and force fields. Only beams and
	// glows both follow the daylight and fade from the side.
	const uint8_t form = read<uint8_t>(base + kFormType);
	const bool beam = form == kActivatorForm && (flags & kFollowsDaylight) && (flags & kFadesFromTheSide);
	const bool still = form == kStaticForm || form == kStaticCollectionForm;
	if (adds && !still && !beam) return false;
	tell(adds ? "light card" : "fog card", shape, read<uint32_t>(reference + kFormId), read<uint32_t>(base + kFormId));
	return true;
}

bool fnv::set_cards(const char* word)
{
	const Cards wanted = !std::strcmp(word, "leave") ? Cards::Leave : !std::strcmp(word, "light") ? Cards::LeaveLight : Cards::Keep;
	if (wanted == Cards::Keep && std::strcmp(word, "keep")) return false;
	if (wanted != Cards::Keep && (!known_exe() || !take_over_collection())) return false;
	g_cards = wanted;
	if (g_log) { std::fprintf(g_log, "FNV cards: %s\n", word); std::fflush(g_log); }
	return true;
}

void fnv::leave_out_cards(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	const char* word = std::getenv("FNV_PROXY_CARDS");
	if (!word) word = wants_original() ? "keep" : "leave";
	if (!set_cards(word) && log) std::fprintf(log, "FNV cards: %s is not taken\n", word);
}
