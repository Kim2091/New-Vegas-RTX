// Fallout: New Vegas: whole rooms for the path tracer. The game draws only what the camera sees, so a wall behind the player
// neither stops the daylight nor shows in a mirror. After the engine has collected the shapes of a frame, this file lets it
// collect the rest of the player's room as well, through the engine's own functions, so shaders and models of mods stay as
// they are. It also leaves out the passes in which the engine only adds more lamps to a shape. See docs/how-it-works.md,
// "Whole rooms" and "Passes for lamps alone".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	enum class Rooms { Off, Count, Whole, Every };
	enum class Step { None, Game, Rest };

	using CullScene = void(__fastcall*)(uintptr_t culler, void*, uintptr_t camera, uintptr_t scene, uintptr_t visible);
	using CullShape = void(__fastcall*)(uintptr_t culler, void*, uintptr_t shape);
	using CullObject = void(__fastcall*)(uintptr_t culler, void*, uintptr_t object);
	using CellCall = void(__fastcall*)(uintptr_t cell);
	using AddPass = void(__fastcall*)(uintptr_t renderer, void*, uintptr_t pass, uint32_t number);

	FILE* g_log = nullptr;
	Rooms g_rooms = Rooms::Off;
	Step g_step = Step::None;
	uintptr_t g_culler = 0;
	DWORD g_thread = 0;
	CullScene g_next_scene = nullptr;
	CullShape g_next_shape = nullptr;
	AddPass g_next_pass = nullptr;
	bool g_light_passes = true;  // whether the engine may draw them
	bool g_world = false;        // the world's shapes are being collected

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	template <typename T> void write(uintptr_t address, T value) { *reinterpret_cast<volatile T*>(address) = value; }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	// The shapes on this frame's draw list. A shape that is on it twice would be drawn twice.
	class Taken
	{
	public:
		void begin()
		{
			if (++m_frame == 0) { m_slots.assign(m_slots.size(), {}); m_frame = 1; }
			m_used = 0;
		}

		// False when the shape is in already.
		bool insert(uintptr_t shape)
		{
			if (2 * (m_used + 1) > m_slots.size()) grow();
			Slot& s = find(shape);
			if (s.frame == m_frame) return false;
			s = { shape, m_frame };
			++m_used;
			return true;
		}

	private:
		struct Slot { uintptr_t shape = 0; uint32_t frame = 0; };

		Slot& find(uintptr_t shape)
		{
			size_t i = (shape >> 4) * 0x9E3779B1u;
			for (;; ++i)
			{
				Slot& s = m_slots[i & (m_slots.size() - 1)];
				if (s.frame != m_frame || s.shape == shape) return s;
			}
		}

		void grow()
		{
			std::vector<Slot> before(m_slots.empty() ? 4096 : 2 * m_slots.size());
			before.swap(m_slots);
			for (const Slot& s : before)
				if (s.frame == m_frame) find(s.shape) = s;
		}

		std::vector<Slot> m_slots;
		size_t m_used = 0;
		uint32_t m_frame = 1;
	};

	Taken g_taken;
	std::vector<uintptr_t> g_roots;
	unsigned g_lamps = 0;  // of the room, among its placed objects

	// In a very large room the objects out of sight take turns: each is drawn in two frames in a row out of kTurns, and the
	// runtime keeps it in between (rtx.antiCulling.object.enable). It keeps only what it has seen in two frames in a row,
	// and the record that makes an unchanged draw cheap lives 16 frames.
	constexpr size_t kManyUnseen = 500, kFewUnseen = 400;
	constexpr uint32_t kTurns = 14, kMovingFrames = 300;
	bool g_in_turns = false;
	uint32_t g_frame = 0;
	uintptr_t g_root = 0;  // the object whose shapes are being collected
	std::unordered_map<uintptr_t, uint64_t> g_places;  // of each shape out of sight, a hash of where it stood
	std::unordered_map<uintptr_t, uint32_t> g_moving;  // objects that move, and the frame up to which they are drawn in every one

	// What the camera sees, as a cone around its view, with room to spare: the runtime drops a kept object that is in view and
	// was not drawn, and the game leaves out some that are in view behind a wall.
	class View
	{
	public:
		explicit View(uintptr_t camera)
		{
			using namespace fnv::addr;
			for (unsigned i = 0; i < 3; ++i)
			{
				m_place[i] = read<float>(camera + kNodeWorldPlace + 4 * i);
				m_ahead[i] = read<float>(camera + kNodeWorldTurn + 12 * i);
			}
			float side[4];
			for (unsigned i = 0; i < 4; ++i) side[i] = std::fabs(read<float>(camera + kCameraSides + 4 * i));
			const float widest = std::hypot((std::max)(side[0], side[1]), (std::max)(side[2], side[3]));
			const float angle = (std::min)(1.2f * std::atan(widest), 1.4f);
			m_sin = std::sin(angle);
			m_cos = std::cos(angle);
		}

		bool holds(uintptr_t object) const
		{
			using namespace fnv::addr;
			const uintptr_t bound = read<uintptr_t>(object + kNodeBound);
			if (!pointer(bound)) return true;
			// The runtime tests the box of a mesh, whose corners reach out of the sphere around it.
			const float reach = 1.75f * read<float>(bound + 12) + 64.0f;
			float along = 0.0f, square = 0.0f;
			for (unsigned i = 0; i < 3; ++i)
			{
				const float d = read<float>(bound + 4 * i) - m_place[i];
				along += d * m_ahead[i];
				square += d * d;
			}
			if (!(square > reach * reach)) return true;
			return std::sqrt((std::max)(square - along * along, 0.0f)) * m_cos - along * m_sin <= reach;
		}

	private:
		float m_place[3], m_ahead[3], m_sin, m_cos;
	};

	// Since the last report.
	struct Counts
	{
		unsigned passes = 0, busy = 0;
		uint64_t objects = 0, lamps = 0, hidden = 0, elsewhere = 0, spanning = 0, by_game = 0, rest = 0, unseen = 0, waiting = 0, moving = 0, blended = 0, skinned = 0, other = 0, unlit = 0, drawn = 0, light = 0;
		uint64_t kinds[40] = {};  // of the rest, by the kind of their shader
		int64_t ticks = 0;
	} g_counts;
	uintptr_t g_room = 0;

	void write_counts()
	{
		if (!g_counts.passes || !g_log) return;
		LARGE_INTEGER rate;
		QueryPerformanceFrequency(&rate);
		const double n = g_counts.passes;
		std::fprintf(g_log, "FNV rooms (%s): room %08x, %u passes, each: %.0f lamps, %.0f placed objects (%.0f hidden, %.0f not in the scene, %.0f across portals), shapes: "
			"%.0f taken by the game, %.0f left out by it, and also left out: %.0f see-through, %.0f with a skin, %.0f of other classes, "
			"%.0f without a shader; %.0f objects out of sight, %.0f of them moving, %.0f waiting for their turn; %.0f render passes, "
			"and %.0f for lamps alone left out; %.3f ms; list busy %u times; shader kinds of those left out:",
			g_rooms == Rooms::Count ? "count" : g_rooms == Rooms::Every ? "every" : g_in_turns ? "whole, in turns" : "whole", g_room ? read<uint32_t>(g_room + fnv::addr::kFormId) : 0, g_counts.passes,
			g_counts.lamps / n, g_counts.objects / n, g_counts.hidden / n, g_counts.elsewhere / n, g_counts.spanning / n, g_counts.by_game / n, g_counts.rest / n, g_counts.blended / n,
			g_counts.skinned / n, g_counts.other / n, g_counts.unlit / n, g_counts.unseen / n, g_counts.moving / n,
			g_counts.waiting / n, g_counts.drawn / n, g_counts.light / n, 1000.0 * g_counts.ticks / rate.QuadPart / n, g_counts.busy);
		for (unsigned i = 0; i < 40; ++i)
			if (g_counts.kinds[i]) std::fprintf(g_log, " %u: %.0f", i, g_counts.kinds[i] / n);
		std::fprintf(g_log, "\n");
		std::fflush(g_log);
		g_counts = Counts{};
	}

	// Test command "rooms remember", then "rooms missing" after a look around: the shapes that the game has drawn since, and that
	// neither the game nor this file draws in the frame of the second command.
	struct Seen
	{
		uint32_t frame;
		uintptr_t kind;  // its class, to know it again
		std::string text;
	};
	bool g_remember = false, g_tell_missing = false;
	uint32_t g_seen_frame = 0;
	std::unordered_map<uintptr_t, Seen> g_seen;

	std::string describe(uintptr_t shape)
	{
		using namespace fnv::addr;
		const auto name = [](uintptr_t object)
		{
			const uintptr_t text = pointer(object) ? read<uintptr_t>(object + kObjectName) : 0;
			return pointer(text) ? std::string(reinterpret_cast<const char*>(text)).substr(0, 60) : std::string("?");
		};
		const uintptr_t bound = read<uintptr_t>(shape + kNodeBound), alpha = read<uintptr_t>(shape + kShapeAlpha), shader = read<uintptr_t>(shape + kShapeShader);
		const uintptr_t parent = read<uintptr_t>(shape + kNodeParent), above = pointer(parent) ? read<uintptr_t>(parent + kNodeParent) : 0;
		char numbers[220];
		std::snprintf(numbers, sizeof numbers, " | class %08x skin %d alpha %04x shader kind %d flags %08x | at %.0f %.0f %.0f reach %.0f",
			read<uintptr_t>(shape), read<uintptr_t>(shape + kShapeSkin) != 0, pointer(alpha) ? read<uint16_t>(alpha + kAlphaFlags) : 0,
			pointer(shader) ? read<uint32_t>(shader + kShaderKind) : -1, pointer(shader) ? read<uint32_t>(shader + kShaderFlags) : 0,
			pointer(bound) ? read<float>(bound) : 0.0f, pointer(bound) ? read<float>(bound + 4) : 0.0f,
			pointer(bound) ? read<float>(bound + 8) : 0.0f, pointer(bound) ? read<float>(bound + 12) : 0.0f);
		return name(above) + " / " + name(parent) + " / " + name(shape) + numbers;
	}

	void remember(uintptr_t shape, bool by_game)
	{
		const auto known = g_seen.find(shape);
		if (known != g_seen.end()) known->second.frame = g_seen_frame;
		else if (by_game) g_seen.emplace(shape, Seen { g_seen_frame, read<uintptr_t>(shape), describe(shape) });
	}

	// The nodes above a shape, each with its class and flags.
	std::string chain(uintptr_t object)
	{
		using namespace fnv::addr;
		std::string text;
		for (unsigned depth = 0; depth < 32 && pointer(object); ++depth, object = read<uintptr_t>(object + kNodeParent))
		{
			const uintptr_t name = read<uintptr_t>(object + kObjectName);
			char part[120];
			std::snprintf(part, sizeof part, " < %.40s [%08x %08x]", pointer(name) ? reinterpret_cast<const char*>(name) : "?", read<uintptr_t>(object),
				read<uint32_t>(object + kNodeFlags));
			text += part;
		}
		return text;
	}

	void tell_missing()
	{
		if (!g_tell_missing || !g_log) return;
		g_tell_missing = g_remember = false;
		unsigned missing = 0;
		for (const auto& [shape, seen] : g_seen)
			if (seen.frame != g_seen_frame)
				std::fprintf(g_log, "FNV rooms missing: %s%s\n", (++missing, seen.text.c_str()), read<uintptr_t>(shape) == seen.kind ? chain(shape).c_str() : "");
		std::fprintf(g_log, "FNV rooms missing: %u of %zu shapes seen\n", missing, g_seen.size());
		std::fflush(g_log);
		g_seen.clear();
	}

	// Solid still shapes only. People, smoke and glass outside the view are not worth a wrong picture.
	bool wanted(uintptr_t shape)
	{
		using namespace fnv::addr;
		const uintptr_t table = read<uintptr_t>(shape);
		if (table != kTriShapeVtable.address && table != kTriStripsVtable.address && table != kSegmentedShapeVtable.address)
			return ++g_counts.other, false;
		if (read<uintptr_t>(shape + kShapeSkin)) return ++g_counts.skinned, false;
		if (const uintptr_t alpha = read<uintptr_t>(shape + kShapeAlpha); pointer(alpha) && (read<uint16_t>(alpha + kAlphaFlags) & 1))
			return ++g_counts.blended, false;
		const uintptr_t shader = read<uintptr_t>(shape + kShapeShader);
		if (!pointer(shader)) return ++g_counts.unlit, false;
		const uint32_t kind = read<uint32_t>(shader + kShaderKind);
		++g_counts.kinds[kind < 39 ? kind : 39];
		++g_counts.rest;
		return true;
	}

	// A shape that stands elsewhere than when it was last drawn moves, and with it the object it belongs to.
	void watch(uintptr_t shape)
	{
		using namespace fnv::addr;
		uint64_t hash = 0xCBF29CE484222325u;
		for (uintptr_t at = shape + kNodeWorldTurn; at <= shape + kNodeWorldScale; at += 4) hash = (hash ^ read<uint32_t>(at)) * 0x100000001B3u;
		const auto [entry, first] = g_places.try_emplace(shape, hash);
		if (first || entry->second == hash) return;
		entry->second = hash;
		g_moving[g_root] = g_frame + kMovingFrames;
	}

	void __fastcall take_shape(uintptr_t culler, void* unused, uintptr_t shape)
	{
		if (fnv::left_out(shape)) return;
		if (g_world && culler == g_culler && GetCurrentThreadId() == g_thread)
		{
			if (g_step != Step::None)
			{
				const bool first = g_taken.insert(shape);
				if (g_step == Step::Game) g_counts.by_game += first;
				else if (!first || !wanted(shape) || g_rooms == Rooms::Count) return;
				else if (g_in_turns) watch(shape);
				if (g_remember) remember(shape, g_step == Step::Game);
			}
			if (fnv::rests(shape)) return;
		}
		g_next_shape(culler, unused, shape);
	}

	// The engine draws a shape once more for the lamps that its first pass has no room for, and once more for its fog. The path
	// tracer lights the shape and has a fog itself, so such a pass would only cost time.
	void __fastcall add_pass(uintptr_t renderer, void* unused, uintptr_t pass, uint32_t number)
	{
		using namespace fnv::addr;
		if (!g_light_passes && g_world && GetCurrentThreadId() == g_thread && pointer(pass))
		{
			const uint32_t kind = number ? number : read<uint16_t>(pass + kPassNumber);
			if (!read<uint8_t>(pass + kPassFirst) && ((kind >= kMoreLampsFirst && kind <= kMoreLampsLast) ||
				(kind >= kHighlightsFirst && kind <= kHighlightsLast) || (kind >= kFogFirst && kind <= kFogLast)))
			{
				g_counts.light += g_step != Step::None;
				return;
			}
			g_counts.drawn += g_step != Step::None;
		}
		g_next_pass(renderer, unused, pass, number);
	}

	// Whether the engine draws the object from its portals' list instead of from the scene.
	bool on_portal_list(uintptr_t object)
	{
		using namespace fnv::addr;
		const uintptr_t lights = read<uintptr_t>(kLightScene.address), portals = pointer(lights) ? read<uintptr_t>(lights + kScenePortals) : 0;
		if (!pointer(portals)) return false;
		const uintptr_t list = read<uintptr_t>(portals + kPortalsAlways);
		const unsigned count = pointer(list) ? read<uint16_t>(portals + kPortalsAlwaysCount) : 0;
		for (unsigned i = 0; i < count; ++i)
			if (read<uintptr_t>(list + 4 * i) == object) return true;
		return false;
	}

	// Whether the object is part of the scene, with nothing above it hidden.
	bool shown(uintptr_t object, uintptr_t scene)
	{
		using namespace fnv::addr;
		if (!read<uintptr_t>(object + kNodeParent) && !(read<uint32_t>(object + kNodeFlags) & 1) && on_portal_list(object)) return ++g_counts.spanning, true;
		for (unsigned depth = 0; depth < 32 && pointer(object); ++depth)
		{
			if (read<uint32_t>(object + kNodeFlags) & 1) return ++g_counts.hidden, false;
			if (object == scene) return true;
			object = read<uintptr_t>(object + kNodeParent);
		}
		return ++g_counts.elsewhere, false;
	}

	// The models of the room's placed objects, and how many of them are lamps. False when another thread is changing the list.
	bool list_models(uintptr_t room)
	{
		using namespace fnv::addr;
		g_roots.clear();
		g_lamps = 0;
		const DWORD owner = read<DWORD>(room + kCellLock);
		if (owner && owner != g_thread) return false;
		reinterpret_cast<CellCall>(kLockCell.address)(room);
		for (uintptr_t entry = room + kCellObjects; pointer(entry); entry = read<uintptr_t>(entry + 4))
		{
			const uintptr_t object = read<uintptr_t>(entry);
			if (!pointer(object) || read<uint8_t>(object + kFormType) != kPlacedObject) continue;
			const uintptr_t model = read<uintptr_t>(object + kReferenceModel);
			const uintptr_t root = pointer(model) ? read<uintptr_t>(model + kModelRoot) : 0;
			if (!pointer(root)) continue;
			g_roots.push_back(root);
			const uintptr_t base = read<uintptr_t>(object + kReferenceBase);
			g_lamps += pointer(base) && read<uint8_t>(base + kFormType) == kLampForm;
		}
		reinterpret_cast<CellCall>(kUnlockCell.address)(room);
		return true;
	}

	void set_turns(bool on)
	{
		if (on == g_in_turns || !fnv::set_option("rtx.antiCulling.object.enable", on ? "True" : "False")) return;
		g_in_turns = on;
		g_places.clear();
		g_moving.clear();
	}

	// Whether an object out of sight is drawn in this frame.
	bool has_turn(uintptr_t root)
	{
		if (const auto moving = g_moving.find(root); moving != g_moving.end())
		{
			if (static_cast<int32_t>(moving->second - g_frame) > 0) return ++g_counts.moving, true;
			g_moving.erase(moving);
		}
		const uint32_t turn = (static_cast<uint32_t>(root >> 4) * 0x9E3779B1u >> 16) % kTurns;
		const uint32_t since = (g_frame + kTurns - turn) % kTurns;
		return since < 2 || (++g_counts.waiting, false);
	}

	void take_rest(uintptr_t culler, uintptr_t camera, uintptr_t scene, uintptr_t room)
	{
		using namespace fnv::addr;
		if (!list_models(room)) { ++g_counts.busy; return; }
		g_counts.objects += g_roots.size();
		g_counts.lamps += g_lamps;
		// The game lights a cave without a lamp evenly, which a path tracer has no source for. Closed off from the sky it would be black.
		if (!g_lamps && g_rooms == Rooms::Whole) return set_turns(false);
		// With still shapes drawn in turns everywhere, those out of sight need no turns of their own.
		const bool turns = fnv::still_shapes_take_turns();
		if (turns) set_turns(false);
		const uint32_t mode = read<uint32_t>(culler + kCullerMode), planes = read<uint32_t>(culler + kCullerPlanes);
		write<uint32_t>(culler + kCullerMode, kCullerTakeAll);
		write<uint32_t>(culler + kCullerPlanes, 0);
		const auto cull_object = reinterpret_cast<CullObject>(read<uintptr_t>(kCullObject.address));
		const View view(camera);
		size_t unseen = 0;
		++g_frame;
		for (const uintptr_t root : g_roots)
		{
			if (!shown(root, scene)) continue;
			const bool seen = view.holds(root);
			unseen += !seen;
			if (!seen && g_in_turns && !has_turn(root)) continue;
			g_root = root;
			cull_object(culler, nullptr, root);
		}
		g_counts.unseen += unseen;
		write<uint32_t>(culler + kCullerMode, mode);
		write<uint32_t>(culler + kCullerPlanes, planes);
		if (!turns) set_turns(g_rooms == Rooms::Whole && unseen > (g_in_turns ? kFewUnseen : kManyUnseen));
	}

	void __fastcall cull_scene(uintptr_t culler, void* unused, uintptr_t camera, uintptr_t scene, uintptr_t visible)
	{
		using namespace fnv::addr;
		// Not the scenes that the engine draws while it collects the world's, nor those of its menus.
		const bool world = !g_world && pointer(scene) && scene == read<uintptr_t>(kWorldView.address) &&
			culler == read<uintptr_t>(scene + kViewCuller) && !read<uint8_t>(kTwoThreadDrawing.address);
		if (!world) return g_next_scene(culler, unused, camera, scene, visible);
		g_world = true;
		g_thread = GetCurrentThreadId();
		g_culler = culler;
		fnv::begin_still_shapes(camera);
		uintptr_t room = 0;
		if (g_rooms != Rooms::Off)
		{
			if (const uintptr_t place = read<uintptr_t>(kWorld.address); pointer(place)) room = read<uintptr_t>(place + kWorldRoom);
			if (!pointer(room)) set_turns(false);
		}
		if (!pointer(room))
		{
			g_next_scene(culler, unused, camera, scene, visible);
			g_world = false;
			return;
		}

		if (room != g_room)
		{
			write_counts();
			g_room = room;
			g_places.clear();
			g_moving.clear();
		}
		g_taken.begin();
		++g_seen_frame;
		g_step = Step::Game;
		g_next_scene(culler, unused, camera, scene, visible);
		LARGE_INTEGER from, to;
		QueryPerformanceCounter(&from);
		g_step = Step::Rest;
		take_rest(culler, camera, scene, room);
		g_step = Step::None;
		tell_missing();
		g_world = false;
		QueryPerformanceCounter(&to);
		g_counts.ticks += to.QuadPart - from.QuadPart;
		if (++g_counts.passes == 600) write_counts();
	}

	// Another mod's function in the table is called in place of the engine's.
	template <typename F> bool replace_slot(const fnv::addr::Address& slot, F ours, F& next)
	{
		return fnv::replace_slot(slot, reinterpret_cast<void*>(ours), reinterpret_cast<void**>(&next));
	}

	bool install()
	{
		static bool done = false, worked = false;
		if (done) return worked;
		done = true;
		worked = replace_slot<CullShape>(fnv::addr::kCullShape, take_shape, g_next_shape) &&
			replace_slot<CullScene>(fnv::addr::kCullScene, cull_scene, g_next_scene) &&
			replace_slot<AddPass>(fnv::addr::kAddPass, add_pass, g_next_pass);
		if (g_log)
		{
			if (worked) std::fprintf(g_log, "FNV rooms: collection taken over, the game's functions at %08x and %08x\n",
				reinterpret_cast<unsigned>(g_next_scene), reinterpret_cast<unsigned>(g_next_shape));
			else std::fprintf(g_log, "FNV rooms: left to the game (write failed)\n");
			std::fflush(g_log);
		}
		return worked;
	}
}

bool fnv::replace_slot(const addr::Address& slot, void* ours, void** next)
{
	auto* const at = reinterpret_cast<void**>(slot.address);
	DWORD before;
	if (!VirtualProtect(at, sizeof *at, PAGE_READWRITE, &before)) return false;
	*next = *at;
	*at = ours;
	VirtualProtect(at, sizeof *at, before, &before);
	return true;
}

bool fnv::replace_call(const addr::Address& site, void* ours, void** next)
{
	auto* const call = reinterpret_cast<unsigned char*>(site.address);
	if (*call != 0xE8) return false;
	int32_t way;
	std::memcpy(&way, call + 1, 4);
	*next = reinterpret_cast<void*>(site.address + 5 + way);
	way = static_cast<int32_t>(reinterpret_cast<uintptr_t>(ours) - (site.address + 5));
	DWORD before;
	if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &before)) return false;
	std::memcpy(call + 1, &way, 4);
	VirtualProtect(call, 5, before, &before);
	FlushInstructionCache(GetCurrentProcess(), call, 5);
	return true;
}

bool fnv::take_over_collection() { return install(); }

bool fnv::set_rooms(const char* word)
{
	if (!std::strcmp(word, "remember")) return g_seen.clear(), g_remember = true;
	if (!std::strcmp(word, "missing")) return g_tell_missing = g_remember;
	const Rooms wanted = !std::strcmp(word, "whole") ? Rooms::Whole : !std::strcmp(word, "every") ? Rooms::Every :
		!std::strcmp(word, "count") ? Rooms::Count : Rooms::Off;
	if (wanted == Rooms::Off && std::strcmp(word, "off")) return false;
	if (!known_exe() || (wanted != Rooms::Off && !install())) return false;
	write_counts();
	g_counts = Counts{};
	g_rooms = wanted;
	if (wanted == Rooms::Off) set_turns(false);
	if (g_log) { std::fprintf(g_log, "FNV rooms: %s\n", word); std::fflush(g_log); }
	return true;
}

bool fnv::set_light_passes(const char* word)
{
	const bool leave = !std::strcmp(word, "leave");
	if (!leave && std::strcmp(word, "keep")) return false;
	if (!known_exe() || (leave && !install())) return false;
	write_counts();
	g_light_passes = !leave;
	if (g_log) { std::fprintf(g_log, "FNV light passes: %s\n", word); std::fflush(g_log); }
	return true;
}

void fnv::draw_whole_rooms(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	const char* word = std::getenv("FNV_PROXY_ROOMS");
	if (!word) word = wants_original() ? "off" : "whole";
	if (!set_rooms(word) && log) std::fprintf(log, "FNV rooms: %s is not taken\n", word);
	const char* passes = std::getenv("FNV_PROXY_LIGHT_PASSES");
	if (!passes) passes = wants_original() ? "keep" : "leave";
	if (!set_light_passes(passes) && log) std::fprintf(log, "FNV light passes: %s is not taken\n", passes);
}
