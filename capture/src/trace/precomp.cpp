#include "precomp.hpp"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace precomp
{
	uint32_t name_hash(const char* name)
	{
		uint32_t h = 0x811c9dc5u;
		for (const char* p = name; *p; ++p)
		{
			char c = *p;
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
			h *= 0x01000193u;
			h ^= static_cast<uint8_t>(c);
		}
		return h;
	}

	// Walks D3D9 shader tokens to the end token. SM2+ instructions carry their length in bits 24-27;
	// SM1 ones do not, but their parameter tokens have bit 31 set and instruction tokens do not.
	static size_t bytecode_bytes(const uint32_t* t, size_t limit_tokens)
	{
		const uint32_t major = (t[0] >> 8) & 0xff;
		size_t i = 1;
		while (i < limit_tokens)
		{
			const uint32_t tok = t[i];
			if (tok == 0x0000FFFFu) return (i + 1) * 4;
			if ((tok & 0xffff) == 0xFFFE) { i += 1 + ((tok >> 16) & 0x7fff); continue; }
			if (major >= 2) { i += 1 + ((tok >> 24) & 0xf); continue; }
			++i;
			while (i < limit_tokens && (t[i] & 0x80000000u)) ++i;
		}
		return 0;
	}

	static uint64_t fnv1a64(const void* data, size_t n)
	{
		uint64_t h = 0xcbf29ce484222325ull;
		const auto* b = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; }
		return h;
	}

	uint64_t bytecode_hash(const uint32_t* tokens, size_t* out_bytes)
	{
		const size_t n = bytecode_bytes(tokens, 1u << 20);
		if (out_bytes) *out_bytes = n;
		return n ? fnv1a64(tokens, n) : 0;
	}

	const Param* VsLayout::find(uint32_t name) const
	{
		for (const Param& p : params)
			if (p.name == name) return &p;
		return nullptr;
	}

	const VsLayout* Database::lookup(uint64_t h) const
	{
		auto it = std::lower_bound(m_by_hash.begin(), m_by_hash.end(), std::make_pair(h, 0u));
		if (it == m_by_hash.end() || it->first != h) return nullptr;
		return &m_layouts[it->second];
	}

	namespace
	{
		uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
	}

	bool Database::load(const std::wstring& path)
	{
		HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
		if (f == INVALID_HANDLE_VALUE) { error = "cannot open the file"; return false; }
		LARGE_INTEGER size{};
		GetFileSizeEx(f, &size);
		HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
		CloseHandle(f);
		if (!map) { error = "cannot map the file"; return false; }
		const auto* d = static_cast<const uint8_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
		CloseHandle(map);
		if (!d) { error = "cannot map a view of the file (address space?)"; return false; }
		const size_t n = static_cast<size_t>(size.QuadPart);

		struct Rec { uint8_t kind; const uint32_t* code; uint32_t bytes; };
		std::vector<Rec> recs;
		bool ok = n > 32 && std::memcmp(d, "SPKG", 4) == 0 && std::memcmp(d + 8, "SHDB", 4) == 0 &&
			std::memcmp(d + 16, "LINK", 4) == 0;
		size_t end = 0;
		if (ok)
		{
			end = 16 + static_cast<size_t>(rd32(d + 12));
			size_t p = 24;
			while (p + 15 <= end && end <= n)
			{
				const uint32_t rs = rd32(d + p + 3);
				if (std::memcmp(d + p + 8, "SHD", 3) != 0) break;
				const uint32_t sz = rd32(d + p + 11);
				recs.push_back({ d[p], reinterpret_cast<const uint32_t*>(d + p + 15), sz });
				p += 7 + rs;
			}
			ok = !recs.empty();
		}
		if (!ok)
		{
			error = "not a shader database this tool knows";
			UnmapViewOfFile(d);
			return false;
		}
		shaders = static_cast<uint32_t>(recs.size());

		// One layout per vertex shader index, from the first PASS that names it.
		std::unordered_map<uint32_t, uint32_t> slot_of_index;
		for (size_t q = end; q + 32 <= n; ++q)
		{
			if (d[q] != 'P' || std::memcmp(d + q, "PASS", 4) != 0 || std::memcmp(d + q + 20, "PARM", 4) != 0) continue;
			const uint32_t vs = rd32(d + q + 12);
			if (vs == 0 || vs > recs.size() || recs[vs - 1].kind != 0) continue;
			passes++;
			if (slot_of_index.count(vs - 1)) continue;
			const uint32_t count = rd32(d + q + 28);
			if (count > 256 || q + 32 + count * 12 > n) continue;
			VsLayout l;
			l.index = vs - 1;
			for (uint32_t k = 0; k < count; ++k)
			{
				const uint8_t* e = d + q + 32 + k * 12;
				const uint32_t w2 = rd32(e + 4);
				l.params.push_back({ rd32(e), static_cast<uint16_t>((w2 >> 14) & 0x3ff), static_cast<uint16_t>(w2 >> 24),
					static_cast<uint16_t>(w2 & 0x3fff) });
			}
			slot_of_index[vs - 1] = static_cast<uint32_t>(m_layouts.size());
			m_layouts.push_back(std::move(l));
		}
		linked_vs = static_cast<uint32_t>(m_layouts.size());

		for (uint32_t i = 0; i < recs.size(); ++i)
		{
			if (recs[i].kind != 0) continue;
			vertex_shaders++;
			const auto it = slot_of_index.find(i);
			if (it == slot_of_index.end()) continue;
			size_t bytes = 0;
			const uint64_t h = fnv1a64(recs[i].code, (bytes = bytecode_bytes(recs[i].code, recs[i].bytes / 4)));
			if (bytes) m_by_hash.emplace_back(h, it->second);
		}
		std::sort(m_by_hash.begin(), m_by_hash.end());
		m_by_hash.erase(std::unique(m_by_hash.begin(), m_by_hash.end(),
			[](const auto& a, const auto& b) { return a.first == b.first; }), m_by_hash.end());
		UnmapViewOfFile(d);
		loaded = true;
		return true;
	}
}
