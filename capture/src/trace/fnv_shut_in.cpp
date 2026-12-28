// Fallout: New Vegas: lamps that hang inside solid things. The game's lamps throw no shadows, so many were placed inside the
// model they belong to: in a lamp's housing, a barrel, a sign or a block of the ceiling. Path traced, such a lamp lights nothing
// but the inside of its box. This file finds them by the shapes around them and tells how far out their light has to begin.
// See docs/how-it-works.md, "Lamps shut in".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace fnv::addr;

	constexpr unsigned kDirections = 96;
	// How far around a lamp shapes are looked at, in game units (70 are a metre). A wider box is a niche or a crawlspace, which the
	// lamp is meant to light.
	constexpr float kNear = 70.0f;
	// The share of the directions that have to be blocked, and the share blocked from the inside or by a small shape. A lamp in
	// the middle of a narrow room is surrounded too, but by the front of its large walls.
	constexpr float kShut = 0.9f, kInside = 0.45f;
	constexpr float kSmall = 200.0f;     // radius of a shape's bounds
	constexpr float kMargin = 5.0f;      // beyond the shapes
	constexpr float kMostOfReach = 0.7f; // of the lamp's own reach
	// A lamp that has stood still for this many frames is looked at. By then what is around it has been loaded.
	constexpr uint32_t kStands = 30, kForget = 600;
	// The game moves a flickering lamp a little in every frame (fFlickerMovement). Within this distance of its first place it stands still.
	constexpr float kSway = 25.0f;
	constexpr double kFrameTime = 0.0003, kFirstFrameTime = 0.003;  // seconds
	constexpr uint32_t kFirstFrames = 90;
	constexpr size_t kMostTriangles = 200000;
	constexpr unsigned kMostDepth = 64, kMostTold = 40;

	enum class State { Waits, Open, Shut };

	struct Known
	{
		float place[3] = {}, reach = 0.0f;
		uint32_t since = 0, last = 0;
		State state = State::Waits;
		float radius = 0.0f, sway = 0.0f;  // the sway is the greatest distance from the first place seen so far
	};

	struct Triangle { float corner[3][3]; bool little; };

	FILE* g_log = nullptr;
	bool g_on = false;
	uint32_t g_frame = 0, g_told = 0, g_new = 0;
	float g_direction[3][kDirections];
	std::unordered_map<uintptr_t, Known> g_lamps;
	struct Counts
	{
		unsigned looked = 0, shut = 0, failed = 0;
		unsigned hidden = 0, shapes = 0, clear = 0, others = 0, empty = 0, triangles = 0;  // what was near the lamps
		unsigned most = 0, most_inside = 0;  // directions blocked around the lamp nearest to being shut in
		double longest = 0.0, all = 0.0;
	} g_counts;  // since the last report

	// The lamp being looked at.
	uintptr_t g_lamp = 0;
	std::vector<Triangle> g_triangles;
	std::vector<float> g_corners;     // of the shape being read
	std::vector<uint16_t> g_indices;
	size_t g_next = 0;
	float g_distance[kDirections];
	uint8_t g_from_inside[kDirections];

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	double now()
	{
		static const double period = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1.0 / static_cast<double>(f.QuadPart); }();
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return period * static_cast<double>(t.QuadPart);
	}

	// Evenly spread over the sphere.
	void lay_out_directions()
	{
		for (unsigned i = 0; i < kDirections; ++i)
		{
			const float z = 1.0f - (2.0f * i + 1.0f) / kDirections, level = std::sqrt(1.0f - z * z), turn = 2.39996323f * i;
			g_direction[0][i] = level * std::cos(turn);
			g_direction[1][i] = level * std::sin(turn);
			g_direction[2][i] = z;
		}
	}

	// Whether the bounds of an object come nearer to the place than kNear, and their radius.
	bool near_to(uintptr_t object, const float (&place)[3], float& radius)
	{
		const uintptr_t bound = read<uintptr_t>(object + kNodeBound);
		radius = 0.0f;
		if (!pointer(bound)) return false;
		float apart = 0.0f;
		for (unsigned i = 0; i < 3; ++i)
		{
			const float d = read<float>(bound + 4 * i) - place[i];
			apart += d * d;
		}
		radius = read<float>(bound + 12);
		return std::sqrt(apart) < radius + kNear;
	}

	// The triangles of a solid shape near the place, relative to it.
	void take_triangles(uintptr_t shape, const float (&place)[3], bool little)
	{
		++g_counts.shapes;
		if (read<uintptr_t>(shape + kShapeSkin)) return void(++g_counts.others);
		// Light passes glass. A shape with an alpha test counts as solid: the housings of many lamps have one for a few small holes.
		constexpr uint16_t kBlends = 1u, kTests = 1u << 9;
		if (const uintptr_t alpha = read<uintptr_t>(shape + kShapeAlpha); pointer(alpha) && (read<uint16_t>(alpha + kAlphaFlags) & (kBlends | kTests)) == kBlends) return void(++g_counts.clear);
		const uintptr_t shader = read<uintptr_t>(shape + kShapeShader), data = read<uintptr_t>(shape + kShapeData);
		if (!pointer(shader) || !pointer(data)) return void(++g_counts.empty);
		const uint32_t kind = read<uint32_t>(shader + kShaderKind);
		if (kind != kLitShader && kind != kUnlitShader) return void(++g_counts.others);
		// The engine keeps the vertices and triangles of a shape that changes. Of a still one there is a copy.
		const float* vertices = reinterpret_cast<const float*>(read<uintptr_t>(data + kDataVertices));
		unsigned count = read<uint16_t>(data + kDataVertexCount);
		bool copied = false, strips = read<uintptr_t>(shape) == kTriStripsVtable.address;
		const bool whole = vertices && read<uintptr_t>(data + (strips ? kDataStrips : kDataTriangles));
		if (!whole && fnv::kept_shape(data, g_corners, g_indices, strips))
		{
			copied = true;
			if (!g_corners.empty())
			{
				vertices = g_corners.data();
				count = static_cast<unsigned>(g_corners.size() / 3);
			}
			if (!vertices) return void(++g_counts.empty);
		}
		else if (!whole) return void(++g_counts.empty);

		float turn[9], at[3];
		const float scale = read<float>(shape + kNodeWorldScale);
		for (unsigned i = 0; i < 9; ++i) turn[i] = scale * read<float>(shape + kNodeWorldTurn + 4 * i);
		for (unsigned i = 0; i < 3; ++i) at[i] = read<float>(shape + kNodeWorldPlace + 4 * i) - place[i];
		const auto add = [&](unsigned a, unsigned b, unsigned c)
		{
			if (a >= count || b >= count || c >= count || a == b || b == c || a == c || g_triangles.size() >= kMostTriangles) return;
			Triangle t;
			t.little = little;
			const unsigned index[3] = { a, b, c };
			for (unsigned k = 0; k < 3; ++k)
			{
				const float* v = vertices + 3 * index[k];
				for (unsigned row = 0; row < 3; ++row) t.corner[k][row] = turn[3 * row] * v[0] + turn[3 * row + 1] * v[1] + turn[3 * row + 2] * v[2] + at[row];
			}
			for (unsigned axis = 0; axis < 3; ++axis)
			{
				const float x = t.corner[0][axis], y = t.corner[1][axis], z = t.corner[2][axis];
				if ((x > kNear && y > kNear && z > kNear) || (x < -kNear && y < -kNear && z < -kNear)) return;
			}
			g_triangles.push_back(t);
		};
		const auto add_strip = [&](const uint16_t* indices, unsigned length)
		{
			for (unsigned i = 0; i + 2 < length; ++i)
				if (i & 1) add(indices[i + 1], indices[i], indices[i + 2]);
				else add(indices[i], indices[i + 1], indices[i + 2]);
		};
		const auto add_list = [&](const uint16_t* indices, unsigned length)
		{
			for (unsigned i = 0; indices && i + 2 < length; i += 3) add(indices[i], indices[i + 1], indices[i + 2]);
		};
		if (copied && strips)
		{
			for (auto from = g_indices.begin(); from != g_indices.end();)
			{
				const auto to = std::find(from, g_indices.end(), uint16_t(0xFFFF));
				add_strip(&*from, static_cast<unsigned>(to - from));
				from = to == g_indices.end() ? to : to + 1;
			}
		}
		else if (copied) add_list(g_indices.data(), static_cast<unsigned>(g_indices.size()));
		else if (strips)
		{
			const auto* lengths = reinterpret_cast<const uint16_t*>(read<uintptr_t>(data + kDataStripLengths));
			const auto* indices = reinterpret_cast<const uint16_t*>(read<uintptr_t>(data + kDataStrips));
			for (unsigned s = 0, many = read<uint16_t>(data + kDataStripCount); lengths && indices && s < many; indices += lengths[s++]) add_strip(indices, lengths[s]);
		}
		else add_list(reinterpret_cast<const uint16_t*>(read<uintptr_t>(data + kDataTriangles)), read<uint32_t>(data + kDataTriangleIndices));
	}

	// The nodes that hold the rooms and the land have no bounds: a radius of 1 or less.
	void collect(uintptr_t object, const float (&place)[3], unsigned depth)
	{
		float radius = 0.0f;
		if (!pointer(object) || depth > kMostDepth) return;
		const bool close = near_to(object, place, radius);
		if (!close && radius > 1.0f) return;
		if (read<uint32_t>(object + kNodeFlags) & 1) return void(++g_counts.hidden);
		const uintptr_t table = read<uintptr_t>(object);
		if (table == kTriShapeVtable.address || table == kTriStripsVtable.address || table == kSegmentedShapeVtable.address)
			return close ? take_triangles(object, place, radius <= kSmall) : void();
		using IsNode = uintptr_t(__fastcall*)(uintptr_t object, void*);
		if (!read<IsNode>(table + 4 * kIsNodeSlot)(object, nullptr)) return;
		const uintptr_t children = read<uintptr_t>(object + kNodeChildren);
		const unsigned count = read<uint16_t>(object + kNodeChildCount);
		if (pointer(children)) for (unsigned i = 0; i < count; ++i) collect(read<uintptr_t>(children + 4 * i), place, depth + 1);
	}

	void collect_around(const float (&place)[3])
	{
		const uintptr_t scene = read<uintptr_t>(kLightScene.address);
		if (!pointer(scene)) return;
		collect(scene, place, 0);
		const uintptr_t portals = read<uintptr_t>(scene + kScenePortals);
		if (!pointer(portals)) return;
		const uintptr_t always = read<uintptr_t>(portals + kPortalsAlways);
		const unsigned count = read<uint16_t>(portals + kPortalsAlwaysCount);
		if (pointer(always)) for (unsigned i = 0; i < count; ++i) collect(read<uintptr_t>(always + 4 * i), place, 0);
	}

	// What is around a lamp can go away while it is read, so a fault ends the look at this lamp.
	bool collect_guarded(const float (&place)[3])
	{
		__try { collect_around(place); return true; }
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// A direction from the middle passes a triangle when it lies on the same side of the three planes through the middle and
	// two of the corners.
	void look_through(const Triangle& t)
	{
		const float (&a)[3] = t.corner[0], (&b)[3] = t.corner[1], (&c)[3] = t.corner[2];
		const float ab[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
		const float bc[3] = { b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2], b[0] * c[1] - b[1] * c[0] };
		const float ca[3] = { c[1] * a[2] - c[2] * a[1], c[2] * a[0] - c[0] * a[2], c[0] * a[1] - c[1] * a[0] };
		const float n[3] = { ab[0] + bc[0] + ca[0], ab[1] + bc[1] + ca[1], ab[2] + bc[2] + ca[2] };
		const float height = n[0] * a[0] + n[1] * a[1] + n[2] * a[2];  // six times the volume, and |n| times the distance
		if (std::fabs(height) < 1e-6f) return;
		const float side = height > 0.0f ? 1.0f : -1.0f;
		for (unsigned i = 0; i < kDirections; ++i)
		{
			const float x = side * g_direction[0][i], y = side * g_direction[1][i], z = side * g_direction[2][i];
			const float u = ab[0] * x + ab[1] * y + ab[2] * z, v = bc[0] * x + bc[1] * y + bc[2] * z, w = ca[0] * x + ca[1] * y + ca[2] * z;
			if (!(u >= 0.0f && v >= 0.0f && w >= 0.0f)) continue;
			const float distance = std::fabs(height) / (u + v + w);
			if (!(distance > 1.0f && distance < g_distance[i])) continue;
			g_distance[i] = distance;
			// The normal points away from the lamp: the lamp sees the shape's inner side.
			g_from_inside[i] = height > 0.0f || t.little;
		}
	}

	void judge(Known& lamp)
	{
		unsigned blocked = 0, inside = 0;
		for (unsigned i = 0; i < kDirections; ++i)
			if (g_distance[i] < kNear) { ++blocked; inside += g_from_inside[i]; }
		lamp.state = blocked >= kShut * kDirections && inside >= kInside * kDirections ? State::Shut : State::Open;
		++g_counts.looked;
		g_counts.triangles += static_cast<unsigned>(g_triangles.size());
		if (blocked + inside > g_counts.most + g_counts.most_inside) g_counts.most = blocked, g_counts.most_inside = inside;
		g_counts.shut += lamp.state == State::Shut;
		if (lamp.state == State::Shut)
		{
			std::sort(g_distance, g_distance + kDirections);
			lamp.radius = (std::min)(g_distance[static_cast<unsigned>(kShut * kDirections)] + kMargin, (std::min)(kNear, kMostOfReach * lamp.reach));
		}
		if (lamp.state == State::Shut && g_log && g_told < kMostTold)
		{
			++g_told;
			std::fprintf(g_log, "FNV lamps shut in: (%.0f, %.0f, %.0f) reach %.0f: %u of %u directions blocked within %.0f, %u from the inside; %zu triangles; its light begins at %.0f\n",
				lamp.place[0], lamp.place[1], lamp.place[2], lamp.reach, blocked, kDirections, kNear, inside, g_triangles.size(), lamp.radius);
			std::fflush(g_log);
		}
	}

	bool begin(uintptr_t id)
	{
		g_triangles.clear();
		g_next = 0;
		std::fill(std::begin(g_distance), std::end(g_distance), 1e9f);
		std::memset(g_from_inside, 0, sizeof g_from_inside);
		g_lamp = id;
		return collect_guarded(g_lamps[id].place);
	}
}

void fnv::find_shut_in_lamps(FILE* log)
{
	g_log = log;
	const char* v = std::getenv("FNV_PROXY_SHUT_IN_LAMPS");
	g_on = known_exe() && !(v ? v[0] == '0' : wants_original());
	lay_out_directions();
	if (g_on && !fnv::keep_shapes())
	{
		g_on = false;
		if (g_log) { std::fprintf(g_log, "FNV lamps shut in: not looked for, no copies of the shapes (write failed)\n"); std::fflush(g_log); }
	}
}

float fnv::light_begins_at(uintptr_t id, const float (&place)[3], float reach)
{
	if (!g_on) return 0.0f;
	Known& lamp = g_lamps[id];
	const float d[3] = { place[0] - lamp.place[0], place[1] - lamp.place[1], place[2] - lamp.place[2] };
	const float apart = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (!lamp.last || !(apart <= kSway) || lamp.reach < 0.5f * reach || lamp.reach > 2.0f * reach)
	{
		lamp = Known{};
		std::memcpy(lamp.place, place, sizeof lamp.place);
		lamp.reach = reach;
		lamp.since = g_frame;
		g_new = g_frame;
		if (g_lamp == id) g_lamp = 0;
	}
	else
	{
		lamp.sway = (std::max)(lamp.sway, apart);
	}
	lamp.last = g_frame + 1;
	return lamp.radius > 0.0f ? (std::min)(lamp.radius + lamp.sway, (std::max)(lamp.radius, kMostOfReach * reach)) : 0.0f;
}

void fnv::look_at_lamps(const float (&from)[3])
{
	if (!g_on) return;
	++g_frame;
	const double start = now(), end = start + (g_frame - g_new < kFirstFrames ? kFirstFrameTime : kFrameTime);
	if (g_frame % kForget == 0)
		for (auto it = g_lamps.begin(); it != g_lamps.end();) it = it->first != g_lamp && g_frame - it->second.last > kForget ? g_lamps.erase(it) : std::next(it);
	bool idle = false;
	while (!idle && now() < end)
	{
		if (!g_lamp)
		{
			// The nearest one first.
			float best = 1e30f;
			uintptr_t id = 0;
			for (const auto& [key, lamp] : g_lamps)
			{
				if (lamp.state != State::Waits || lamp.last != g_frame || g_frame - lamp.since < kStands) continue;
				const float d[3] = { lamp.place[0] - from[0], lamp.place[1] - from[1], lamp.place[2] - from[2] };
				const float apart = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
				if (apart < best) { best = apart; id = key; }
			}
			if (!id) { idle = true; break; }
			if (!begin(id))
			{
				g_lamps[id].state = State::Open;
				g_lamp = 0;
				++g_counts.failed;
				continue;
			}
		}
		constexpr size_t kAtOnce = 64;
		for (const size_t to = (std::min)(g_next + kAtOnce, g_triangles.size()); g_next < to; ++g_next) look_through(g_triangles[g_next]);
		if (g_next < g_triangles.size()) continue;
		judge(g_lamps[g_lamp]);
		g_lamp = 0;
	}
	const double took = now() - start;
	g_counts.longest = (std::max)(g_counts.longest, took);
	g_counts.all += took;
	if (idle && (g_counts.looked || g_counts.failed) && g_log)
	{
		std::fprintf(g_log, "FNV lamps shut in: %u lamps looked at, %u of them shut in, %u left out because their surroundings could not be read; %.1f ms in all, %.2f ms in the longest frame\n",
			g_counts.looked, g_counts.shut, g_counts.failed, 1000.0 * g_counts.all, 1000.0 * g_counts.longest);
		std::fprintf(g_log, "FNV lamps shut in: near them %u shapes (%u let light through, %u of other kinds, %u without a copy of their vertices), %u triangles, %u hidden objects; the most any lamp had was %u of %u directions blocked, %u from the inside\n",
			g_counts.shapes, g_counts.clear, g_counts.others, g_counts.empty, g_counts.triangles, g_counts.hidden, g_counts.most, kDirections, g_counts.most_inside);
		const fnv::KeptShapes kept = fnv::kept_shapes();
		std::fprintf(g_log, "FNV lamps shut in: copies of %zu still shapes, %.1f MB, at most %.1f MB, %u left out\n", kept.shapes, kept.bytes / 1048576.0, kept.most_bytes / 1048576.0, kept.left_out);
		std::fflush(g_log);
		g_counts = Counts{};
	}
}
