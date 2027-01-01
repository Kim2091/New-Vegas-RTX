// Fallout: New Vegas: shapes that stand still are drawn only every few frames. A wall that has not moved is in the path
// tracer's scene already, and drawing it once more costs time in the game, in the bridge and in the runtime. The runtime keeps
// such a shape between two draws (rtx.antiCulling.object.framesToKeepStillObjects). See docs/how-it-works.md, "Still shapes".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace fnv::addr;
	using IsActive = int(__fastcall*)(uintptr_t effect, void*);

	// Frames from one draw of a still shape to the next, at most, and how long the runtime is asked to keep it.
	constexpr uint32_t kEvery = 8, kKept = 10;
	// A shape is drawn in this many frames in a row before it takes turns.
	constexpr uint32_t kSettled = 10;
	// This many still shapes are drawn in every frame. The runtime finds the camera by the draws of the scene, and the weapon in
	// the player's hands has a camera of its own, so the scene has to be in the majority.
	constexpr uint32_t kDrawnAtOnce = 100;
	// After the blur of distance was last seen, which reads the depth of the scene that the game draws.
	constexpr uint32_t kDepthFrames = 30;
	constexpr uint32_t kReportEvery = 600;
	constexpr unsigned kMostParents = 32;
	constexpr size_t kMostListed = 25;
	// Without an answer from the runtime for this long, the log says so once.
	constexpr uint32_t kNoAnswer = 3000;
	// The runtime ends the scene of the last view when the camera jumps by rtx.uniqueObjectDistance (300). Until it knows the
	// new scene, everything is drawn.
	constexpr float kJump = 100.0f;
	constexpr uint32_t kJumpFrames = kSettled;

	struct Seen
	{
		uint32_t place = 0, look = 0;        // hashes of where it stands and of its properties
		uint32_t since = 0, last = 0, drawn = 0;  // frames: of its last change, last on its way to the draw list, last drawn
		const char* unfit = "new";           // why it is drawn in every frame, null when it can take turns
		const char* changed = "new";         // what its last change was
	};

	FILE* g_log = nullptr;
	IsActive g_next_active = nullptr;
	bool g_wanted = false;
	uint32_t g_kept = 0;       // frames the runtime keeps a still shape, 0 while its picture is not path traced
	uint32_t g_frame = 1000;   // shown pictures
	uint32_t g_depth_read = 0, g_jumped = 0, g_collected = 0;
	uint32_t g_every = 1, g_still = 0;
	float g_eye[3] = {};
	std::unordered_map<uintptr_t, Seen> g_seen;

	struct Counts { uint32_t frames = 0, all = 0; uint64_t offered = 0, still = 0, left = 0, every = 0; } g_counts;

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	bool on() { return g_wanted && g_kept > kEvery; }

	void say(const char* text)
	{
		if (!g_log) return;
		std::fprintf(g_log, "FNV still shapes: %s\n", text);
		std::fflush(g_log);
	}

	void log_counts()
	{
		if (g_counts.frames && g_log)
		{
			const double n = g_counts.frames;
			std::fprintf(g_log, "FNV still shapes: %u frames, each: %.0f shapes, %.0f of them stand still, %.0f not drawn, one draw in %.1f frames; "
				"everything drawn in %u frames\n", g_counts.frames, g_counts.offered / n, g_counts.still / n, g_counts.left / n, g_counts.every / n,
				g_counts.all);
			std::fflush(g_log);
		}
		g_counts = Counts{};
	}

	uint32_t hash_of(uintptr_t from, uintptr_t to, uint32_t hash = 0x811C9DC5u)
	{
		for (uintptr_t at = from; at <= to; at += 4)
		{
			hash = (hash ^ read<uint32_t>(at)) * 0x01000193u;
			hash ^= hash >> 15;
		}
		return hash;
	}

	uint32_t look_of(uintptr_t shape)
	{
		const uint32_t hash = hash_of(shape + kShapeAlpha, shape + kShapeLastProperty);
		const uintptr_t shader = read<uintptr_t>(shape + kShapeShader);
		return pointer(shader) ? hash_of(shader + kShaderFade, shader + kShaderFade, hash) : hash;
	}

	// Whether the shape hangs below a bone of a person or a creature, as hair, weapons, hats and the Pip-Boy do. Its owner starts
	// to move farther in a frame than the runtime follows a still shape, and then the runtime needs the shape's draw of the frame
	// before to know it again. The bones of the game's skeletons are named "Bip01 ...".
	bool worn_or_held(uintptr_t object)
	{
		for (unsigned depth = 0; depth < kMostParents && pointer(object); ++depth, object = read<uintptr_t>(object + kNodeParent))
			if (const uintptr_t name = read<uintptr_t>(object + kObjectName); name >= 0x10000 && !std::strncmp(reinterpret_cast<const char*>(name), "Bip01", 5)) return true;
		return false;
	}

	// Why a shape is drawn in every frame, or null. Only solid shapes take turns, with nothing that changes their look or their
	// shape from frame to frame: no animation on the shape or on one of its properties, and no fade. The runtime does not keep a
	// see-through shape. An unlit shape that fades from the side is one also without the blend bit in its alpha property
	// (0x00BC8ED0 blends for all of its passes, 74 to 81). The ground, near and distant, is left out: the runtime paints it into
	// one texture, and paints that anew when a part of it is not drawn. So are decals, whose order among each other counts.
	const char* unfit(uintptr_t shape)
	{
		const uintptr_t table = read<uintptr_t>(shape);
		if (table != kTriShapeVtable.address && table != kTriStripsVtable.address && table != kSegmentedShapeVtable.address) return "another kind of shape";
		if (read<uintptr_t>(shape + kShapeSkin)) return "skin";
		if (read<uintptr_t>(shape + kObjectController)) return "animated shape";
		if (const uintptr_t alpha = read<uintptr_t>(shape + kShapeAlpha); pointer(alpha) && (read<uint16_t>(alpha + kAlphaFlags) & 1)) return "see-through";
		const uintptr_t shader = read<uintptr_t>(shape + kShapeShader);
		if (!pointer(shader)) return "no shader";
		if (!(read<float>(shader + kShaderOpacity) >= 1.0f) || !(read<float>(shader + kShaderFade) >= 1.0f)) return "fades";
		const uint32_t kind = read<uint32_t>(shader + kShaderKind);
		if (kind != kLitShader && kind != kUnlitShader) return "another shader";
		if (kind == kLitShader && read<uint16_t>(shader + kShaderTextureRoom) >= kGroundTextureRoom) return "ground";
		const uint32_t flags = read<uint32_t>(shader + kShaderFlags);
		if (flags & (kRefracts | kRefractsLikeFire)) return "refracts";
		if (flags & (kDecal | kDynamicDecal)) return "decal";
		if (kind == kUnlitShader && (flags & kFadesFromTheSide)) return "fades from the side";
		if (read<uint32_t>(shader + kShaderMoreFlags) & kDistantLand) return "distant land";
		for (uintptr_t at = shape + kShapeAlpha; at <= shape + kShapeLastProperty; at += 4)
			if (const uintptr_t property = read<uintptr_t>(at); pointer(property) && read<uintptr_t>(property + kObjectController)) return "animated property";
		if (worn_or_held(shape)) return "worn or held";
		return nullptr;
	}

	// The names of a shape and of the nodes above it, the uppermost first.
	std::string path_of(uintptr_t object)
	{
		std::string path;
		for (unsigned depth = 0; depth < kMostParents && pointer(object); ++depth, object = read<uintptr_t>(object + kNodeParent))
		{
			const uintptr_t name = read<uintptr_t>(object + kObjectName);
			if (name >= 0x10000 && *reinterpret_cast<const char*>(name)) path = std::string(reinterpret_cast<const char*>(name), strnlen(reinterpret_cast<const char*>(name), 40)) + (path.empty() ? "" : "/") + path;
		}
		return path;
	}

	// For tests: the shapes of the last frame that do not take turns, by reason and name.
	void list_others()
	{
		if (!g_log) return;
		struct Group { unsigned count = 0; float place[3] = {}; };
		std::map<std::string, std::map<std::string, Group>> reasons;
		for (const auto& [shape, s] : g_seen)
		{
			if (s.last + 1 < g_frame || (!s.unfit && s.last - s.since >= kSettled)) continue;
			Group& group = reasons[s.unfit ? s.unfit : std::string("changed: ") + s.changed][path_of(shape)];
			if (!group.count++)
				for (unsigned i = 0; i < 3; ++i) group.place[i] = read<float>(shape + kNodeWorldPlace + 4 * i);
		}
		for (const auto& [reason, groups] : reasons)
		{
			unsigned all = 0;
			std::vector<std::pair<std::string, Group>> most(groups.begin(), groups.end());
			for (const auto& g : most) all += g.second.count;
			std::sort(most.begin(), most.end(), [](const auto& a, const auto& b) { return a.second.count > b.second.count; });
			std::fprintf(g_log, "FNV still shapes: in every frame, %s: %u\n", reason.c_str(), all);
			for (size_t i = 0; i < most.size() && i < kMostListed; ++i)
				std::fprintf(g_log, "FNV still shapes:   %u x %s, one at %.0f %.0f %.0f\n", most[i].second.count, most[i].first.c_str(),
					most[i].second.place[0], most[i].second.place[1], most[i].second.place[2]);
		}
		std::fflush(g_log);
	}

	int __fastcall blur_active(uintptr_t effect, void* unused)
	{
		const int active = g_next_active(effect, unused);
		if (active & 0xFF) g_depth_read = g_frame;
		return active;
	}

	void ask_runtime()
	{
		static bool sent = false;
		static uint32_t asked = 0;
		static fnv::MenuValue answer { "__world.framesToKeepStillObjects" };
		if (!g_kept && ++asked == kNoAnswer) say(sent ? "no answer from the runtime yet, so everything is drawn" : "the runtime does not take the option, so everything is drawn");
		if (!sent)
		{
			char frames[16];
			std::snprintf(frames, sizeof frames, "%u", kKept);
			sent = fnv::set_option("rtx.antiCulling.object.framesToKeepStillObjects", frames);
			if (!sent) return;
		}
		char value[16];
		if (!answer.read(value, sizeof value)) return;
		const uint32_t kept = std::strtoul(value, nullptr, 10);
		// 0 can be a frame without a scene, so the question stays open.
		answer.known = kept != 0;
		if (kept == g_kept) return;
		g_kept = kept;
		g_seen.clear();
		say(on() ? "the runtime keeps them, so they are drawn in turns" : "the runtime does not keep them now, so everything is drawn");
	}
}

void fnv::begin_still_shapes(uintptr_t camera)
{
	if (!on()) return;
	float eye[3];
	for (unsigned i = 0; i < 3; ++i) eye[i] = read<float>(camera + kNodeWorldPlace + 4 * i);
	const float x = eye[0] - g_eye[0], y = eye[1] - g_eye[1], z = eye[2] - g_eye[2];
	if (!(x * x + y * y + z * z < kJump * kJump)) g_jumped = g_frame;
	std::memcpy(g_eye, eye, sizeof g_eye);
	if (g_collected == g_frame) return;
	g_collected = g_frame;
	const bool all = g_frame - g_jumped < kJumpFrames || (g_depth_read && g_frame - g_depth_read < kDepthFrames);
	g_every = all ? 1 : (std::clamp)(g_still / kDrawnAtOnce, 1u, kEvery);
	g_still = 0;
	++g_counts.frames;
	g_counts.all += all;
	g_counts.every += g_every;
	if (g_counts.frames == kReportEvery) log_counts();
	// Shapes of a place the player has left.
	if (g_frame % 1024 == 0) std::erase_if(g_seen, [](const auto& s) { return g_frame - s.second.last > kReportEvery; });
}

bool fnv::rests(uintptr_t shape)
{
	if (!on()) return false;
	Seen& s = g_seen[shape];
	if (s.last == g_frame) return s.drawn != g_frame;
	const uint32_t place = hash_of(shape + kNodeWorldTurn, shape + kNodeWorldScale), look = look_of(shape);
	const bool follows = s.last + 1 == g_frame, same = follows && s.place == place && s.look == look;
	s.last = g_frame;
	++g_counts.offered;
	if (!same)
	{
		s.changed = !follows ? "came into view" : s.place != place ? "place" : "properties";
		s.place = place;
		s.look = look;
		s.since = g_frame;
	}
	else if (!s.unfit && g_frame - s.since >= kSettled)
	{
		++g_still;
		++g_counts.still;
		const uint32_t place_in_line = static_cast<uint32_t>(shape >> 4) * 0x9E3779B1u >> 16;
		if (g_frame - s.drawn < g_every && (g_frame + place_in_line) % g_every) return ++g_counts.left, true;
	}
	s.unfit = unfit(shape);
	s.drawn = g_frame;
	return false;
}

bool fnv::still_shapes_take_turns() { return on(); }

void fnv::end_still_frame()
{
	++g_frame;
	if (g_wanted) ask_runtime();
}

bool fnv::set_still_shapes(const char* word)
{
	if (!std::strcmp(word, "list")) return list_others(), true;
	const bool wanted = !std::strcmp(word, "turns");
	if (!wanted && std::strcmp(word, "every")) return false;
	if (wanted && (!known_exe() || !take_over_collection())) return false;
	if (wanted && !g_next_active && !replace_slot(kBlurActive, reinterpret_cast<void*>(blur_active), reinterpret_cast<void**>(&g_next_active))) return false;
	log_counts();
	g_wanted = wanted;
	g_seen.clear();
	say(wanted ? "in turns, once the runtime keeps them" : "in every frame");
	return true;
}

void fnv::draw_still_shapes_in_turns(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	const char* word = std::getenv("FNV_PROXY_STILL_SHAPES");
	if (!word) word = wants_original() ? "every" : "turns";
	if (!set_still_shapes(word) && log) std::fprintf(log, "FNV still shapes: %s is not taken\n", word);
}
