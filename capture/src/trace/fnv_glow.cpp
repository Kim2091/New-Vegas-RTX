// Fallout: New Vegas: the glow of light bulbs, wall lamps, signs and window panes. The engine adds a material's own glow colour
// to the even light of the room before it hands the sum to the shader, where nothing can tell the two apart any more. Here the
// colour goes to the runtime beside the shader, in Direct3D's material state, which no shader of the game reads. See
// docs/how-it-works.md, "Lamps and signs that glow".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_set>

namespace
{
	using TakeGlow = void(__stdcall*)(uintptr_t material);
	using GetFog = const unsigned char*(__cdecl*)(int scene);
	using UnlitColour = void(__fastcall*)(void* shader, void*, uintptr_t property, uintptr_t material);

	struct Glow
	{
		float r = 0.0f, g = 0.0f, b = 0.0f;
		bool operator==(const Glow&) const = default;
	};

	TakeGlow g_add_glow;   // what the engine's two calls reached before
	TakeGlow g_glow_map;
	UnlitColour g_unlit_colour;
	bool g_on;
	FILE* g_log;
	// The pass and the shape that the engine draws or sets up now.
	struct Drawn
	{
		uintptr_t pass = 0, shape = 0;
	};

	Glow g_shape;            // of the shape the engine set up last
	Drawn g_drawn;           // that shape
	bool g_new_shape;        // it has not been drawn yet
	const void* g_shader;    // the vertex shader it was drawn with
	Glow g_sent;             // in the material state

	// The runtime finds the paint of the ground by the light on it, so a weather or a night without any light would leave the
	// ground black. The ray traced picture takes nothing else from this light.
	constexpr float kLeastLight = 1.0f / 16.0f;
	// The most the colour of a glow map or of an unlit shape is multiplied up to.
	constexpr float kStrongest = 2.0f;

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }

	void keep_some_light()
	{
		auto* const light = reinterpret_cast<float*>(fnv::addr::kEvenLight.address);
		for (int i = 0; i < 3; ++i) light[i] = (std::max)(light[i], kLeastLight);
	}

	// For tests: writes each kind of glow once, so a log shows what the engine has for a lamp that stays dark.
	void note(bool map, uintptr_t material)
	{
		static const bool wanted = [] { const char* v = std::getenv("FNV_PROXY_COMMANDS"); return v && v[0] == '1'; }();
		static std::unordered_set<uint64_t> known;
		if (!wanted || !g_log || known.size() >= 200) return;
		const uintptr_t outside = read<uintptr_t>(material + fnv::addr::kMaterialGlowSource);
		const uintptr_t colour = outside ? outside : material + fnv::addr::kMaterialGlow;
		const float parts[4] = { read<float>(colour), read<float>(colour + 4), read<float>(colour + 8),
			read<float>(material + fnv::addr::kMaterialGlowStrength) };
		uint64_t key = (map ? 2u : 0u) | (outside ? 1u : 0u);
		for (const float part : parts) key = key << 12 | (static_cast<uint32_t>(part * 10.0f + 0.5f) & 0xFFFu);
		if (!known.insert(key).second) return;
		std::fprintf(g_log, "FNV glow: %s, colour %.1f %.1f %.1f%s, strength %.1f\n", map ? "with a glow map" : "added to the light",
			parts[0], parts[1], parts[2], outside ? " from outside" : "", parts[3]);
		std::fflush(g_log);
	}

	// The engine multiplies a glow's strength into the colour for the shader only while it draws its HDR picture. This does it
	// for the picture without HDR. The limit is on the product. Tubes that follow the light outdoors then come on early in the
	// evening, as in the engine's HDR picture, and not at once when half of the evening is over.
	void strengthen(const fnv::addr::Address& colour, float strength, float strongest)
	{
		auto* const sent = reinterpret_cast<float*>(colour.address);
		const float peak = (std::max)({ sent[0], sent[1], sent[2] }) * strength;
		if (!std::isfinite(peak) || !(strength >= 0.0f)) return;
		const float factor = peak > strongest ? strength * strongest / peak : strength;
		for (int i = 0; i < 3; ++i) sent[i] *= factor;
	}

	void announce(const Glow& glow)
	{
		const uintptr_t pass = read<uintptr_t>(fnv::addr::kDrawnPass.address);
		g_shape = glow;
		g_drawn = { pass, pass ? read<uintptr_t>(pass) : 0 };
		g_new_shape = true;
	}

	// Whether a draw with this vertex shader is one of the shape set up last. The pass is only read when it is that shape's, since
	// the engine leaves the address of its last pass behind when it draws something else.
	bool draws_announced(const void* vertex_shader)
	{
		if (!g_drawn.shape || (!g_new_shape && vertex_shader != g_shader)) return false;
		return read<uintptr_t>(fnv::addr::kDrawnPass.address) == g_drawn.pass && read<uintptr_t>(g_drawn.pass) == g_drawn.shape;
	}

	// Stands in for the call that adds a material's glow to the even light.
	void __stdcall add_glow(uintptr_t material)
	{
		using namespace fnv::addr;
		g_add_glow(material);
		keep_some_light();
		note(false, material);
		const uintptr_t outside = read<uintptr_t>(material + kMaterialGlowSource);
		const uintptr_t colour = outside ? outside : material + kMaterialGlow;
		const float strength = (std::min)(read<float>(material + kMaterialGlowStrength), fnv::strongest_glow());
		const auto part = [&](unsigned i)
		{
			const float value = read<float>(colour + 4 * i) * strength;
			return std::isfinite(value) && value > 0.0f ? value : 0.0f;
		};
		announce({ part(0), part(1), part(2) });
	}

	// Stands in for the call that hands over the glow of a shape with a glow map. The shader has it apart from the light, and
	// the runtime reads it there. The shader cuts the sum off at full brightness, so more than the limit shows nothing new, and
	// a strong glow that pulses would only make the runtime measure it again and again.
	void __stdcall leave_glow_map(uintptr_t material)
	{
		using namespace fnv::addr;
		g_glow_map(material);
		keep_some_light();
		note(true, material);
		if (!read<unsigned char>(kHdrPicture.address)) strengthen(kGlowMapColour, read<float>(material + kMaterialGlowStrength), kStrongest);
		announce({});
	}

	// Stands in for the call that hands over the colour of an unlit shape, such as a neon tube. Without its HDR picture the
	// engine leaves the strength out, and a tube of strength 25 reaches the shader like a painted sign.
	void __fastcall unlit_colour(void* shader, void* unused, uintptr_t property, uintptr_t material)
	{
		using namespace fnv::addr;
		g_unlit_colour(shader, unused, property, material);
		const uintptr_t outside = read<uintptr_t>(material + kMaterialGlowSource);
		const uintptr_t colour = outside ? outside : material + kMaterialGlow;
		const auto dark = [&](unsigned i) { return read<float>(colour + 4 * i) < 0.1f; };
		if (read<unsigned char>(kHdrPicture.address)) return;
		strengthen(kUnlitColour, dark(0) && dark(1) && dark(2) ? 1.0f : read<float>(material + kMaterialGlowStrength), kStrongest);
	}

	// The engine's fog hides the paint of what lies in it from the runtime, and with a power of 0, which the engine sends for no
	// fog at all, the shader's log and exp give full black fog. The ray traced picture has air of its own, so the ground and the
	// lit objects get fog that starts further away than anything is.
	alignas(4) unsigned char g_clear_air[fnv::addr::kFogSize];
	const unsigned char* __cdecl clear_air(int)
	{
		return g_clear_air;
	}

	void clear_the_air()
	{
		const auto put = [](uintptr_t offset, float value) { std::memcpy(g_clear_air + offset, &value, sizeof value); };
		put(fnv::addr::kFogNear, 499999.0f);
		put(fnv::addr::kFogFar, 500000.0f);
		put(fnv::addr::kFogPower, 1.0f);
	}

	// The function an engine call reaches. Null when there is no call at the address any more.
	template <typename F = TakeGlow> F target_of(const fnv::addr::Address& call)
	{
		const auto* const code = reinterpret_cast<const unsigned char*>(call.address);
		if (*code != 0xE8) return nullptr;
		int32_t way;
		std::memcpy(&way, code + 1, 4);
		return reinterpret_cast<F>(call.address + 5 + way);
	}

	template <typename F> bool turn(const fnv::addr::Address& call, F ours, F& next)
	{
		return fnv::replace_call(call, reinterpret_cast<void*>(ours), reinterpret_cast<void**>(&next));
	}
}

void fnv::hand_over_glow(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	const auto say = [log](const char* what) { if (log) { std::fprintf(log, "FNV glow: %s\n", what); std::fflush(log); } };
	const char* wanted = std::getenv("FNV_PROXY_GLOW");
	if (!known_exe()) return;
	if (!wanted && wants_original()) return say("and fog stay as in the game (FNV_PROXY_SETTINGS=0)");
	// Where another mod changed one of these calls, that mod's fog stays.
	clear_the_air();
	const auto engine = reinterpret_cast<GetFog>(addr::kGetFog.address);
	GetFog unused;
	const bool air = target_of<GetFog>(addr::kFogCallOfPass) == engine && target_of<GetFog>(addr::kFogCallOfShape) == engine &&
		turn(addr::kFogCallOfPass, &clear_air, unused) && turn(addr::kFogCallOfShape, &clear_air, unused);
	say(air ? "the shaders of the ground and of objects get clear air" : "the shaders of the ground and of objects keep the game's fog");
	if (wanted && !std::strcmp(wanted, "0")) return say("stays in the light of the shader (FNV_PROXY_GLOW=0)");
	say(turn(addr::kUnlitColourCall, &unlit_colour, g_unlit_colour) ? "of neon and other unlit shapes has its strength"
		: "of neon and other unlit shapes is without its strength");
	if (!target_of(addr::kAddGlowCall) || !target_of(addr::kGlowMapCall)) return say("stays in the light of the shader (another mod changed the engine's calls)");
	g_on = turn(addr::kGlowMapCall, &leave_glow_map, g_glow_map) && turn(addr::kAddGlowCall, &add_glow, g_add_glow);
	say(g_on ? "of each material goes to the material state" : "stays in the light of the shader (write failed)");
}

bool fnv::hands_over_glow()
{
	return g_on;
}

void fnv::send_glow(IDirect3DDevice9* device, const void* vertex_shader)
{
	if (!g_on) return;
	// Each shape that can glow goes through one of the two calls right before it is drawn. More draws of its pass with the same
	// shader are further parts of it. Everything else has no glow: another shader, and also the next shape with the same shader,
	// since the engine sets up its simplest lit shapes (BSSM_ADT_Opt) without these calls.
	Glow glow {};
	if (draws_announced(vertex_shader))
	{
		g_shader = vertex_shader;
		g_new_shape = false;
		glow = g_shape;
	}
	if (glow == g_sent) return;
	D3DMATERIAL9 material {};
	material.Emissive = { glow.r, glow.g, glow.b, 0.0f };
	if (FAILED(device->SetMaterial(&material))) return;
	g_sent = glow;
	static bool told = false;
	if (told || !g_log) return;
	told = true;
	std::fprintf(g_log, "FNV glow: the first shape with a glow has the colour %.2f %.2f %.2f\n", glow.r, glow.g, glow.b);
	std::fflush(g_log);
}

void fnv::forget_sent_glow()
{
	g_sent = {};
}

void fnv::forget_drawn_shape()
{
	g_drawn = {};
	g_new_shape = false;
}
