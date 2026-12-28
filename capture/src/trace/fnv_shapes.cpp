// Fallout: New Vegas: the corners and triangles of still shapes. The engine deletes the triangles, and unless a shape's keep
// flags say otherwise its corners, as soon as the graphics card has them. This file keeps a copy of what goes, with 16 bits for
// each number, for what has to know where solid things are.
// The copy goes when the engine deletes the shape. See docs/how-it-works.md, "Lamps shut in".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <memory>
#include <new>
#include <unordered_map>

namespace
{
	using namespace fnv::addr;

	constexpr float kLargest = 3000.0f;  // game units, the radius of a shape. Larger ones are distant land and buildings
	constexpr size_t kMostKept = 96u << 20;  // bytes
	constexpr uint16_t kNextStrip = 0xFFFF;  // no shape has a corner with this number

	struct Kept
	{
		std::unique_ptr<uint16_t[]> numbers;  // three for each corner that goes, then the triangles
		uint32_t length = 0;                  // numbers in the triangles
		uint16_t corners = 0;
		bool strips = false;
		float low[3] = {}, step[3] = {};
		size_t bytes() const { return sizeof(uint16_t) * (3u * corners + length); }
	};

	SRWLOCK g_lock = SRWLOCK_INIT;
	std::unordered_map<uintptr_t, Kept> g_kept;
	size_t g_bytes = 0, g_most_bytes = 0;
	unsigned g_left_out = 0;

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }

	using LetGo = void(__fastcall*)(void* renderer, void*, uintptr_t data, uintptr_t skin, uintptr_t parts);
	using Delete = uintptr_t(__fastcall*)(uintptr_t data, void*, unsigned how);
	LetGo g_let_go = nullptr;
	Delete g_delete_triangles = nullptr, g_delete_strips = nullptr;

	bool copy(uintptr_t data, Kept& kept)
	{
		const uintptr_t table = read<uintptr_t>(data);
		kept.strips = table == kTriStripsDataVtable.address;
		if (!kept.strips && table != kTriShapeDataVtable.address) return false;
		const auto* corners = reinterpret_cast<const float*>(read<uintptr_t>(data + kDataVertices));
		kept.corners = read<uint16_t>(data + kDataVertexCount);
		if (!corners || !kept.corners || read<float>(data + kDataBound + 12) > kLargest) return false;

		const auto* triangles = reinterpret_cast<const uint16_t*>(read<uintptr_t>(data + (kept.strips ? kDataStrips : kDataTriangles)));
		const unsigned strips = read<uint16_t>(data + kDataStripCount);
		const auto* lengths = reinterpret_cast<const uint16_t*>(read<uintptr_t>(data + kDataStripLengths));
		if (!triangles || (kept.strips && (!lengths || !strips))) return false;
		if (!kept.strips) kept.length = read<uint32_t>(data + kDataTriangleIndices);
		else
		{
			kept.length = strips - 1;
			for (unsigned s = 0; s < strips; ++s) kept.length += lengths[s];
		}
		if (!kept.length) return false;
		if (read<uint8_t>(data + kDataKeep) & kKeepCorners) kept.corners = 0;

		float high[3] = {};
		if (kept.corners) for (unsigned axis = 0; axis < 3; ++axis) kept.low[axis] = high[axis] = corners[axis];
		for (unsigned i = 3; i < 3u * kept.corners; ++i)
		{
			kept.low[i % 3] = (std::min)(kept.low[i % 3], corners[i]);
			high[i % 3] = (std::max)(high[i % 3], corners[i]);
		}
		float back[3];
		for (unsigned axis = 0; axis < 3; ++axis)
		{
			kept.step[axis] = (high[axis] - kept.low[axis]) / 65535.0f;
			back[axis] = kept.step[axis] > 0.0f ? 1.0f / kept.step[axis] : 0.0f;
		}
		kept.numbers.reset(new (std::nothrow) uint16_t[3u * kept.corners + kept.length]);
		uint16_t* to = kept.numbers.get();
		if (!to) return false;
		for (unsigned i = 0; i < 3u * kept.corners; ++i)
			*to++ = static_cast<uint16_t>((std::min)((corners[i] - kept.low[i % 3]) * back[i % 3] + 0.5f, 65535.0f));
		if (!kept.strips) std::copy_n(triangles, kept.length, to);
		else for (unsigned s = 0; s < strips; triangles += lengths[s++])
		{
			if (s) *to++ = kNextStrip;
			to = std::copy_n(triangles, lengths[s], to);
		}
		return true;
	}

	void forget(uintptr_t data)
	{
		const auto it = g_kept.find(data);
		if (it == g_kept.end()) return;
		g_bytes -= it->second.bytes();
		g_kept.erase(it);
	}

	// The renderer has put a shape on the card. For a still one the engine's function deletes what its keep flags do not name.
	void __fastcall let_go(void* renderer, void*, uintptr_t data, uintptr_t skin, uintptr_t parts)
	{
		Kept kept;
		if (data && !skin && copy(data, kept))
		{
			AcquireSRWLockExclusive(&g_lock);
			forget(data);
			if (g_bytes + kept.bytes() <= kMostKept)
			{
				g_bytes += kept.bytes();
				g_most_bytes = (std::max)(g_most_bytes, g_bytes);
				g_kept.emplace(data, std::move(kept));
			}
			else ++g_left_out;
			ReleaseSRWLockExclusive(&g_lock);
		}
		g_let_go(renderer, nullptr, data, skin, parts);
	}

	template <Delete* next> uintptr_t __fastcall deleted(uintptr_t data, void*, unsigned how)
	{
		AcquireSRWLockExclusive(&g_lock);
		forget(data);
		ReleaseSRWLockExclusive(&g_lock);
		return (*next)(data, nullptr, how);
	}
}

bool fnv::keep_shapes()
{
	static bool tried = false, works = false;
	if (tried) return works;
	tried = true;
	// The copies are made last: without the two deletions they would never go.
	works = known_exe() &&
		replace_slot(kTriShapeDataVtable, reinterpret_cast<void*>(&deleted<&g_delete_triangles>), reinterpret_cast<void**>(&g_delete_triangles)) &&
		replace_slot(kTriStripsDataVtable, reinterpret_cast<void*>(&deleted<&g_delete_strips>), reinterpret_cast<void**>(&g_delete_strips)) &&
		replace_call(kLetGoCall, reinterpret_cast<void*>(let_go), reinterpret_cast<void**>(&g_let_go));
	return works;
}

bool fnv::kept_shape(uintptr_t data, std::vector<float>& corners, std::vector<uint16_t>& triangles, bool& strips)
{
	AcquireSRWLockShared(&g_lock);
	const auto it = g_kept.find(data);
	const bool found = it != g_kept.end();
	if (found)
	{
		const Kept& kept = it->second;
		corners.resize(3u * kept.corners);
		for (unsigned i = 0; i < 3u * kept.corners; ++i) corners[i] = kept.low[i % 3] + kept.step[i % 3] * kept.numbers[i];
		triangles.assign(kept.numbers.get() + 3u * kept.corners, kept.numbers.get() + 3u * kept.corners + kept.length);
		strips = kept.strips;
	}
	ReleaseSRWLockShared(&g_lock);
	return found;
}

fnv::KeptShapes fnv::kept_shapes()
{
	AcquireSRWLockShared(&g_lock);
	const KeptShapes all { g_kept.size(), g_bytes, g_most_bytes, g_left_out };
	ReleaseSRWLockShared(&g_lock);
	return all;
}
