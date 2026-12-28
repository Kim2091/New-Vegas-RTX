#pragma once
// Reads a game's shader database (Shaders_Win32.precomp), if there is one, and names the
// constant registers of every vertex shader. New Vegas has none.
#include <cstdint>
#include <string>
#include <vector>

namespace precomp
{
	// FNV-1 32 of the lowercase name: the hash the database stores for parameter names.
	uint32_t name_hash(const char* name);

	// FNV-1a 64 of the bytecode up to and including its end token.
	uint64_t bytecode_hash(const uint32_t* tokens, size_t* out_bytes = nullptr);

	struct Param
	{
		uint32_t name;    // name_hash()
		uint16_t reg;     // first register
		uint16_t count;   // registers
		uint16_t type;    // low 14 bits of the entry, 0x10xx = bool
	};

	struct VsLayout
	{
		uint32_t index = 0;           // position in the database's shader list
		std::vector<Param> params;    // as the first pass that uses the shader declares them
		const Param* find(uint32_t name) const;
	};

	struct Database
	{
		bool loaded = false;
		std::string error;
		uint32_t shaders = 0, vertex_shaders = 0, passes = 0, linked_vs = 0;
		const VsLayout* lookup(uint64_t bytecode_hash) const;
		bool load(const std::wstring& path);

	private:
		std::vector<std::pair<uint64_t, uint32_t>> m_by_hash;   // sorted: bytecode hash -> layout slot
		std::vector<VsLayout> m_layouts;
	};
}
