// Fallout: New Vegas lamps for the path tracer. The game lights each object in its shaders and never sets a light on the
// device, so Remix sees none of them. The engine keeps every light of the scene in one list, from its creation until it is
// taken away: placed lamps, muzzle flashes, explosions, the Pip-Boy's light and the lights mods add. This file hands the
// lit ones to the device in every frame. See docs/how-it-works.md, "The lamps".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
	FILE* g_log = nullptr;
	bool g_on = false;

	// What the device takes at once (d3d9.maxEnabledLights in dxvk.conf, 8 without it).
	unsigned g_most = 8;
	std::vector<D3DLIGHT9> g_sent;   // by slot: what the device holds
	constexpr unsigned kMostEntries = 4096;
	constexpr float kDisplayStep = 1.0f / 255.0f;

	struct Lamp
	{
		uintptr_t id;
		float place[3], colour[3], radius, dimmer, distance;
		bool carried;  // by the player
	};

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	// The light's place from the node it hangs on, since its own world place can be one update behind.
	void place_of(uintptr_t light, float (&out)[3])
	{
		using namespace fnv::addr;
		for (unsigned i = 0; i < 3; ++i) out[i] = read<float>(light + kNodeWorldPlace + 4 * i);
		const uintptr_t parent = read<uintptr_t>(light + kNodeParent);
		if (!pointer(parent)) return;
		const float scale = read<float>(parent + kNodeWorldScale);
		for (unsigned row = 0; row < 3; ++row)
		{
			out[row] = read<float>(parent + kNodeWorldPlace + 4 * row);
			for (unsigned i = 0; i < 3; ++i)
				out[row] += scale * read<float>(parent + kNodeWorldTurn + 4 * (3 * row + i)) * read<float>(light + kNodeLocalPlace + 4 * i);
		}
	}

	// The player's own nodes and the eye, for the lights the player carries.
	struct Carrier
	{
		uintptr_t body = 0, arms = 0;
		bool third_person = false, eye_known = false;
		float place[3] = {}, eye[3] = {}, ahead[3] = {};
	};

	Carrier read_carrier(uintptr_t player)
	{
		using namespace fnv::addr;
		Carrier c;
		if (!pointer(player)) return c;
		if (const uintptr_t model = read<uintptr_t>(player + kReferenceModel); pointer(model)) c.body = read<uintptr_t>(model + kModelRoot);
		c.arms = read<uintptr_t>(player + kPlayerArms);
		c.third_person = read<uint8_t>(player + kPlayerThirdPerson) != 0;
		for (unsigned i = 0; i < 3; ++i) c.place[i] = read<float>(player + kReferencePlace + 4 * i);
		const uintptr_t view = read<uintptr_t>(kWorldView.address);
		const uintptr_t camera = pointer(view) ? read<uintptr_t>(view + kViewCamera) : 0;
		if (!pointer(camera)) return c;
		float length = 0.0f;
		for (unsigned i = 0; i < 3; ++i)
		{
			c.eye[i] = read<float>(camera + kNodeWorldPlace + 4 * i);
			c.ahead[i] = read<float>(camera + kNodeWorldTurn + 12 * i);
			length += c.ahead[i] * c.ahead[i];
		}
		c.eye_known = std::isfinite(c.eye[0] + c.eye[1] + c.eye[2]) && std::fabs(length - 1.0f) < 0.01f;
		return c;
	}

	bool carried(uintptr_t node, const Carrier& by)
	{
		constexpr unsigned kDeepest = 64;
		for (unsigned n = 0; pointer(node) && n < kDeepest; ++n, node = read<uintptr_t>(node + fnv::addr::kNodeParent))
			if (node == by.body || node == by.arms) return true;
		return false;
	}

	// The game hangs the Pip-Boy's light inside the player's body, which stops no light in its shaders. Here the body would
	// keep all of it in. Seen through the eyes, a light the player carries sits just in front of them. From behind, it
	// moves out of the body to the front. A light that hangs clear of the body, such as the row of lights a mod lays out
	// ahead of the player as a beam, stays where it is.
	void hold_out(float (&place)[3], const Carrier& by)
	{
		if (!by.eye_known) return;
		// An arm reaches about 60 units.
		constexpr float kFromEye = 1.0f, kFromBody = 20.0f, kBodyReach = 70.0f;
		if (std::hypot(place[0] - by.place[0], place[1] - by.place[1]) > kBodyReach) return;
		if (!by.third_person)
		{
			for (unsigned i = 0; i < 3; ++i) place[i] = by.eye[i] + kFromEye * by.ahead[i];
			return;
		}
		const float level = std::hypot(by.ahead[0], by.ahead[1]);
		if (level < 1e-3f) return;
		for (unsigned i = 0; i < 2; ++i) place[i] += kFromBody * by.ahead[i] / level;
	}

	struct Counts
	{
		unsigned listed = 0, unlit = 0, other = 0;
	};

	void read_list(uintptr_t list, std::vector<Lamp>& out, Counts& counts, const Carrier& player)
	{
		using namespace fnv::addr;
		uintptr_t entry = read<uintptr_t>(list);
		for (unsigned n = 0; pointer(entry) && n < kMostEntries; ++n)
		{
			const uintptr_t scene_light = read<uintptr_t>(entry + kListData);
			entry = read<uintptr_t>(entry + kListNext);
			if (!pointer(scene_light)) continue;
			const uintptr_t light = read<uintptr_t>(scene_light + kSceneLightLight);
			if (!pointer(light)) continue;
			++counts.listed;
			if (read<uintptr_t>(light) != kPointLightVtable.address) { ++counts.other; continue; }
			// Off for the engine too: hidden, taken out of the scene, black, or a dimmer near 0, as after a muzzle flash. Many
			// lamps that are off by day are not quite black. Below one step of the display the game shows nothing of them,
			// and each would take light samples away from the sun.
			const float dimmer = read<float>(light + kLightDimmer);
			Lamp lamp { light };
			float brightest = 0.0f;
			for (unsigned i = 0; i < 3; ++i)
			{
				lamp.colour[i] = read<float>(light + kLightColour + 4 * i) * dimmer;
				brightest = lamp.colour[i] > brightest ? lamp.colour[i] : brightest;
			}
			lamp.radius = read<float>(light + kLightRadius);
			lamp.dimmer = dimmer;
			if ((read<uint32_t>(light + kNodeFlags) & 1) || !read<uintptr_t>(light + kNodeParent) || !(dimmer >= kLightOffDimmer) ||
				!(brightest >= kDisplayStep && brightest < 1.0e6f) || !(lamp.radius >= 1.0f && lamp.radius < 1.0e6f)) { ++counts.unlit; continue; }
			place_of(light, lamp.place);
			lamp.carried = carried(light, player);
			if (lamp.carried) hold_out(lamp.place, player);
			if (std::isfinite(lamp.place[0] + lamp.place[1] + lamp.place[2])) out.push_back(lamp);
		}
	}

	// `from` is the player's place, which every camera of the game stays near.
	bool read_lamps_unguarded(std::vector<Lamp>& out, Counts& counts, float (&from)[3])
	{
		using namespace fnv::addr;
		const uintptr_t player = read<uintptr_t>(kPlayer.address);
		if (pointer(player)) for (unsigned i = 0; i < 3; ++i) from[i] = read<float>(player + kReferencePlace + 4 * i);
		const uintptr_t scene = read<uintptr_t>(kLightScene.address);
		if (!pointer(scene)) return false;
		const Carrier carrier = read_carrier(player);
		read_list(scene + kSceneLights, out, counts, carrier);
		read_list(scene + kSceneShadowLights, out, counts, carrier);
		return true;
	}

	// The lists change only on this thread, between two frames, but a light can be half made while the game loads.
	bool read_lamps(std::vector<Lamp>& out, Counts& counts, float (&from)[3])
	{
		__try { return read_lamps_unguarded(out, counts, from); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// The game multiplies its textures with the lamps' colours as they are stored and shows the result, so the colours are
	// display values. Remix takes a light's colour as linear. Without the conversion a warm lamp gives nearly white light.
	float linear(float display) { return std::pow(display, 2.2f); }

	// The game's lamp shaders fade a light out by its radius alone. 16 / radius^2 is the falloff the engine itself writes
	// into a lamp it makes. The value in a flickering light holds the state of the flicker, so it is not read.
	D3DLIGHT9 device_light(const Lamp& lamp)
	{
		D3DLIGHT9 light {};
		light.Type = D3DLIGHT_POINT;
		light.Diffuse = { linear(lamp.colour[0]), linear(lamp.colour[1]), linear(lamp.colour[2]), 1.0f };
		light.Position = { lamp.place[0], lamp.place[1], lamp.place[2] };
		light.Range = lamp.radius;
		const float radius = std::floor(lamp.radius);
		light.Attenuation2 = 16.0f / (radius * radius);
		// Unused by Direct3D for a point light: the runtime takes it as the size of the light
		// (rtx.lightConversionPointLightRadiusFromFalloff).
		if (!lamp.carried) light.Falloff = fnv::light_begins_at(lamp.id, lamp.place, lamp.radius);
		return light;
	}
}

void fnv::take_lights(FILE* log, IDirect3DDevice9* device)
{
	g_log = log;
	g_sent.clear();
	if (!known_exe()) return;
	const char* v = std::getenv("FNV_PROXY_LIGHTS");
	g_on = !(v && v[0] == '0');
	D3DCAPS9 caps {};
	if (g_on && SUCCEEDED(device->GetDeviceCaps(&caps)) && caps.MaxActiveLights) g_most = (std::min<unsigned>)(caps.MaxActiveLights, 1024);
	if (!log) return;
	if (g_on) std::fprintf(log, "FNV lights: the game's lamps go to the device, up to %u at once%s\n", g_most,
		g_most <= 8 ? " (d3d9.maxEnabledLights = 128 in dxvk.conf allows more)" : "");
	else std::fprintf(log, "FNV lights: the game's lamps are not sent (FNV_PROXY_LIGHTS=0)\n");
	std::fflush(log);
}

void fnv::send_lights(IDirect3DDevice9* device)
{
	if (!g_on) return;
	static std::vector<Lamp> lamps;
	lamps.clear();
	Counts counts;
	float from[3] = {};
	if (!read_lamps(lamps, counts, from)) lamps.clear();
	const size_t lit = lamps.size();

	// A light can be in both lists, and two lights can stand for one lamp: same place, colour and radius.
	for (Lamp& l : lamps)
	{
		const float d[3] = { l.place[0] - from[0], l.place[1] - from[1], l.place[2] - from[2] };
		l.distance = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	}
	const auto same = [](const Lamp& a, const Lamp& b) { return !std::memcmp(a.place, b.place, sizeof a.place) && !std::memcmp(a.colour, b.colour, sizeof a.colour) && a.radius == b.radius; };
	std::sort(lamps.begin(), lamps.end(), [](const Lamp& a, const Lamp& b) { return a.distance != b.distance ? a.distance < b.distance : a.id < b.id; });
	lamps.erase(std::unique(lamps.begin(), lamps.end(), same), lamps.end());
	const size_t different = lamps.size();
	// The nearest ones when there are more than the device takes. The view does not count: a lamp behind the player lights
	// the walls too. By address after that, so that a lamp keeps its slot while others come and go.
	if (lamps.size() > g_most) lamps.resize(g_most);
	std::sort(lamps.begin(), lamps.end(), [](const Lamp& a, const Lamp& b) { return a.id < b.id; });

	for (size_t slot = 0; slot < lamps.size(); ++slot)
	{
		const D3DLIGHT9 light = device_light(lamps[slot]);
		const bool added = slot >= g_sent.size();
		if (added) g_sent.push_back({});
		// The first one goes in every frame: Remix takes the lights of a frame when one of them was set, and forgets lights
		// it has not been given for a while.
		if (slot && !added && !std::memcmp(&g_sent[slot], &light, sizeof light)) continue;
		g_sent[slot] = light;
		device->SetLight(static_cast<DWORD>(slot), &light);
		if (added) device->LightEnable(static_cast<DWORD>(slot), TRUE);
	}
	while (g_sent.size() > lamps.size())
	{
		g_sent.pop_back();
		device->LightEnable(static_cast<DWORD>(g_sent.size()), FALSE);
	}
	fnv::look_at_lamps(from);

	static unsigned frames = 0;
	static size_t logged = ~size_t(0);
	if (g_log && ++frames % 300 == 0 && lit != logged)
	{
		logged = lit;
		std::fprintf(g_log, "FNV lights: %u in the scene, %zu lit, %zu different ones, %zu sent; %u unlit, %u not point lights\n",
			counts.listed, lit, different, lamps.size(), counts.unlit, counts.other);
		for (size_t i = 0; i < lamps.size() && i < 12; ++i)
			std::fprintf(g_log, "  (%.0f, %.0f, %.0f) colour %.4f %.4f %.4f with dimmer %.3f, radius %.0f, %.0f away%s\n", lamps[i].place[0],
				lamps[i].place[1], lamps[i].place[2], lamps[i].colour[0], lamps[i].colour[1], lamps[i].colour[2], lamps[i].dimmer,
				lamps[i].radius, std::sqrt(lamps[i].distance), lamps[i].carried ? ", carried by the player" : "");
		std::fflush(g_log);
	}
}
