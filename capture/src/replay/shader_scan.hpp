// The few facts about shader model 1-3 bytecode that the measurements need.
#pragma once
#include <cstdint>
#include <vector>

struct ShaderScan
{
	struct Op { uint32_t opcode; size_t at, count; };        // count: parameter tokens after the instruction token
	std::vector<Op> ops;
	uint32_t major = 0, minor = 0;
	bool pixel = false, ok = false;
	uint32_t samplers = 0;             // pixel shader: samplers it reads, one bit each
	uint32_t sampler_kind[16] = {};    // 2 = 2D, 3 = cube, 4 = volume, 0 = not declared (shader model 1)
	uint32_t texcoord_out = 0;         // vertex shader: texcoord sets it writes, one bit each
	uint32_t output_registers = 0;     // vertex shader 3.0: o registers it declares
	int uv_input = -1;                 // vertex shader: the v register that holds TEXCOORD0
	size_t body = 0;                   // the first token after the declarations

	static uint32_t type(uint32_t t) { return ((t >> 28) & 7) | ((t >> 8) & 0x18); }

	explicit ShaderScan(const std::vector<uint32_t>& t)
	{
		if (t.empty()) return;
		const uint32_t kind = t[0] >> 16;
		if (kind != 0xffff && kind != 0xfffe) return;
		pixel = kind == 0xffff;
		major = (t[0] >> 8) & 255;
		minor = t[0] & 255;
		body = 1;
		bool in_body = false;
		for (size_t i = 1; i < t.size();)
		{
			const uint32_t op = t[i] & 0xffff;
			if (op == 0xffff) { ok = true; return; }
			size_t n = 0;
			if (op == 0xfffe) n = (t[i] >> 16) & 0x7fff;
			else if (major >= 2) n = (t[i] >> 24) & 15;
			else if (op == 81) n = 5;                         // def: its four numbers can look like anything
			else while (i + 1 + n < t.size() && (t[i + 1 + n] & 0x80000000u)) ++n;
			if (i + n >= t.size()) return;
			const bool declares = op == 31 || op == 81 || op == 48 || op == 47 || op == 0xfffe;
			if (declares && !in_body) body = i + 1 + n;
			else if (!declares) in_body = true;
			if (op != 0xfffe)
			{
				ops.push_back({ op, i, n });
				if (op == 31 && n >= 2)
				{
					const uint32_t what = t[i + 1], reg = t[i + 2], num = reg & 0x7ff;
					if (pixel && type(reg) == 10 && num < 16) { samplers |= 1u << num; sampler_kind[num] = (what >> 27) & 15; }
					if (!pixel && type(reg) == 1 && (what & 31) == 5 && ((what >> 16) & 15) == 0) uv_input = static_cast<int>(num);
					if (!pixel && type(reg) == 6)
					{
						output_registers |= 1u << num;
						if ((what & 31) == 5) texcoord_out |= 1u << ((what >> 16) & 15);
					}
				}
				else if (pixel && major == 1 && op >= 66 && op <= 86 && n >= 1) samplers |= 1u << (t[i + 1] & 15);
				else if (!pixel && major < 3 && n >= 1 && type(t[i + 1]) == 6) texcoord_out |= 1u << (t[i + 1] & 15);
			}
			i += 1 + n;
		}
	}
};
