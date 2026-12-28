// Fallout: New Vegas sun and moon for the ray traced sky: read from the game's own sky in every frame, so the time of
// day, the climate and mods that change them decide where they stand. Sent through the Remix API of the bridge client.
// The way of reading them is taken from New Vegas RTX 1.4.0 (src/comp/game/structs.hpp). See docs/how-it-works.md,
// "The sun and the moon".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#define REMIX_ALLOW_X86
#include "../../external/remix/remix_c.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace
{
	FILE* g_log = nullptr;
	bool g_on = false;
	PFN_remixapi_SetConfigVariable g_set = nullptr;
	PFN_remixapi_SetGameValue g_set_value = nullptr;
	PFN_remixapi_GetGameValue g_get_value = nullptr;
	decltype(remixapi_Interface::GetUIState) g_menu_state = nullptr;

	constexpr float kDegrees = 57.2957795f;
	// A sky that was just loaded is built over a few frames, and its nodes are read only after that.
	constexpr unsigned kSettledFrames = 30;
	// The day goes over into the night while the sun is within this many degrees of the horizon.
	constexpr float kDuskHeight = 6.0f;

	struct Direction
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	struct Reading
	{
		uintptr_t sky = 0;
		float hour = 0.0f;
		bool night = false;
		bool has_sun = false, has_moon = false;
		Direction sun, moon;
		uint32_t moon_phase = 0;
	};

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }

	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	// The place of a scene node as seen from its parent, in the world's axes.
	bool arm(uintptr_t node, Direction& out)
	{
		using namespace fnv::addr;
		if (!pointer(node)) return false;
		const uintptr_t parent = read<uintptr_t>(node + kNodeParent);
		if (!pointer(parent)) return false;
		const auto axis = [&](unsigned i) { return read<float>(node + kNodeWorldPlace + 4 * i) - read<float>(parent + kNodeWorldPlace + 4 * i); };
		const Direction d { axis(0), axis(1), axis(2) };
		const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		if (!(length >= 1.0f && length < 1.0e6f)) return false;
		out = { d.x / length, d.y / length, d.z / length };
		return true;
	}

	bool read_sky_unguarded(Reading& r)
	{
		using namespace fnv::addr;
		const uintptr_t world = read<uintptr_t>(kWorld.address);
		if (!pointer(world)) return false;
		r.sky = read<uintptr_t>(world + kWorldSky);
		if (!pointer(r.sky)) return false;
		r.hour = read<float>(r.sky + kSkyHour);
		if (!(r.hour >= 0.0f && r.hour <= 24.0f)) return false;

		// The engine moves the sun over the same arc at night, with the disc hidden. Between sunset and sunrise the
		// arc is taken below the horizon, which joins the day's arc at both ends.
		float t[4];
		for (unsigned i = 0; i < 4; ++i)
		{
			t[i] = read<float>(kClimateHours.address + 4 * i);
			if (!(t[i] >= 0.0f && t[i] <= 24.0f)) return false;
		}
		const float half = 0.5f * read<float>(kSunFadeHours.address);
		const float rise = 0.5f * (t[0] + t[1]) - half, set = 0.5f * (t[2] + t[3]) + half;
		if (!(set > rise)) return false;
		r.night = r.hour <= rise || r.hour >= set;

		const uintptr_t sun = read<uintptr_t>(r.sky + kSkySun);
		r.has_sun = pointer(sun) && arm(read<uintptr_t>(sun + kSunRoot), r.sun);
		if (r.night) r.sun.z = -r.sun.z;
		const uintptr_t moon = read<uintptr_t>(r.sky + kSkyMoon);
		r.has_moon = pointer(moon) && arm(read<uintptr_t>(moon + kMoonDisc), r.moon);
		r.moon_phase = read<uint32_t>(kMoonPhase.address) & 7;
		return true;
	}

	// Whether the player is in a room. A cell of its own that takes the outdoors' weather and light counts as outdoors.
	bool in_room()
	{
		using namespace fnv::addr;
		__try
		{
			const uintptr_t world = read<uintptr_t>(kWorld.address);
			const uintptr_t room = pointer(world) ? read<uintptr_t>(world + kWorldRoom) : 0;
			return pointer(room) && !(read<uint8_t>(room + kCellFlags) & kCellLikeOutdoors);
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// The game takes its sky apart and builds it again on every load, so a pointer can be stale for a moment.
	bool read_sky(Reading& r)
	{
		__try { return read_sky_unguarded(r); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	struct SkyLight { Direction toward; float colour[3]; };

	// The game's own light of the sun or the moon, with the factor that the engine puts on it in its HDR picture.
	bool read_sky_light(uintptr_t sky, SkyLight& out)
	{
		using namespace fnv::addr;
		__try
		{
			const uintptr_t sun = read<uintptr_t>(sky + kSkySun);
			const uintptr_t light = pointer(sun) ? read<uintptr_t>(sun + kSunLight) : 0;
			if (!pointer(light)) return false;
			// The first column of a rotation that is stored row by row.
			const auto along = [light](unsigned row) { return read<float>(light + kNodeWorldTurn + 12 * row); };
			out.toward = { -along(0), -along(1), -along(2) };
			const float size = std::sqrt(out.toward.x * out.toward.x + out.toward.y * out.toward.y + out.toward.z * out.toward.z);
			if (!(size > 0.9f && size < 1.1f)) return false;
			const float dimmer = read<float>(kSunlightDimmer.address);
			for (unsigned i = 0; i < 3; ++i)
			{
				const float c = read<float>(light + kLightColour + 4 * i) * (dimmer > 0.0f && dimmer < 10.0f ? dimmer : 1.0f);
				if (!(c >= 0.0f && c < 20.0f)) return false;
				// The game adds light in the picture's own scale, the runtime wants linear light.
				out.colour[i] = std::pow(c, 2.2f);
			}
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	struct Fog { float start, end, power, colour[3]; };

	// The fog of the engine's shaders now, with the changes of the weather, the hour and any mod in it. Its colour comes from
	// the sky, since the shaders get a darker one while the engine draws no HDR picture.
	bool read_fog(uintptr_t sky, Fog& out)
	{
		using namespace fnv::addr;
		__try
		{
			const uintptr_t scene = read<uintptr_t>(kLightScene.address);
			const uintptr_t fog = pointer(scene) ? read<uintptr_t>(scene + kSceneFog) : 0;
			if (!pointer(fog)) return false;
			out.start = read<float>(fog + kFogNear);
			out.end = read<float>(fog + kFogFar);
			out.power = read<float>(fog + kFogPower);
			// Two equal distances are no fog. A power of 0 is a full black fog, which the engine sends when there is none.
			if (!(out.end > out.start && out.end < 1.0e7f && out.start > -1.0e6f && out.power > 0.0f && out.power < 100.0f)) return false;
			for (unsigned i = 0; i < 3; ++i)
			{
				const float c = read<float>(sky + kSkyFogColour + 4 * i);
				if (!(c >= 0.0f && c < 20.0f)) return false;
				out.colour[i] = std::pow(c, 2.2f);
			}
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// The height of the surface of the water the camera is in. False while the camera is in the air.
	bool read_water(float& surface)
	{
		using namespace fnv::addr;
		const auto usable = [&surface](float h) { surface = h; return h > -1.0e7f && h < 1.0e7f; };
		__try
		{
			if (read<uint8_t>(kInPlacedWater.address)) return usable(read<float>(kPlacedWaterHeight.address));
			if (!read<uint8_t>(kUnderWater.address)) return false;
			const uintptr_t player = read<uintptr_t>(kPlayer.address);
			const uintptr_t cell = pointer(player) ? read<uintptr_t>(player + kReferenceCell) : 0;
			if (!pointer(cell) || !(read<uint8_t>(cell + kCellFlags) & kCellHasWater)) return false;
			if (usable(read<float>(cell + kCellWaterHeight))) return true;
			// An indoor cell keeps something else in the place of the world space.
			const uintptr_t space = read<uint8_t>(cell + kCellFlags) & 1 ? 0 : read<uintptr_t>(cell + kCellWorldSpace);
			return pointer(space) && usable(read<float>(space + kWorldSpaceWaterHeight));
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// A setting of the runtime, sent only when its text changes.
	struct Setting
	{
		const char* name;
		char last[32] = {};

		void send(const char* value)
		{
			if (!std::strcmp(last, value)) return;
			if (g_set(name, value) == REMIXAPI_ERROR_CODE_SUCCESS) std::snprintf(last, sizeof last, "%s", value);
		}
		void send(float value, const char* format)
		{
			char text[32];
			std::snprintf(text, sizeof text, format, value);
			send(text);
		}
	};
	Setting g_sun_height { "rtx.atmosphere.sunElevation" }, g_sun_turn { "rtx.atmosphere.sunRotation" };
	Setting g_moon_on { "rtx.atmosphere.moon0.enabled" }, g_moon_height { "rtx.atmosphere.moon0.elevation" };
	Setting g_moon_turn { "rtx.atmosphere.moon0.rotation" }, g_moon_phase { "rtx.atmosphere.moon0.phase" };

	// How much less light the moon gives at a phase than when it is full, in stops. This is the law of the real moon that
	// the runtime's sky follows, by the angle between sun, moon and viewer in degrees (0 full, 180 new).
	float moonlight_lost(float phase)
	{
		const float angle = std::fabs(phase - 0.5f) * 360.0f;
		const float magnitudes = 0.026f * angle + 4e-9f * angle * angle * angle * angle;
		return magnitudes * 0.4f * std::log2(10.0f);
	}
	// The nights in rtx.conf are set for this phase, the first evening of a new game.
	constexpr float kNightPhase = 5.0f / 8.0f;
	// The new moon is shown as a thin crescent. The runtime brightens the night by 16 stops at most. A thinner moon than this
	// needs more than 8 of them, and the player's Night Brightness needs the rest.
	constexpr float kNewMoon = 0.05f;

	// The game has no automatic exposure, so its dark rooms look dark, while the runtime's meter would lift them to the
	// brightness of any other scene. In rooms the meter therefore takes no scene for darker than the floor, and the picture
	// is held darker by the stops. The night outdoors needs the whole range. FNV_PROXY_ROOM_EXPOSURE gives other values for
	// rooms as "floor,stops", or "off".
	// The lamps of rooms are sent 7 stops stronger than those outdoors by day, where they compete with the sun. In rooms daylight
	// from holes in the walls outshines them otherwise. emissiveOffsetEv takes the stops away again from glowing
	// surfaces, except for three, which bulbs and window panes need to look as bright beside the lamps as in the game.
	// FNV_PROXY_ROOM_LAMPS gives another strength in stops for rooms, or "off".
	// By the inverse square law the lamp the player carries lights the weapon in the player's hands far more than anything in
	// front of them, which the game's lamps do not. The runtime lights held objects as if every lamp were at least this far
	// away. A wall is near in a room and the ground is far outdoors.
	struct RoomValue { Setting setting; std::string room; std::string outdoors; };
	RoomValue g_held_objects = { { "rtx.viewModel.minLightDistance" }, "100", "220" };
	RoomValue g_room_values[] = {
		{ { "rtx.autoExposure.halo.meanFloorEv" }, "-7", "-24" },
		{ { "rtx.autoExposure.halo.compensationNightStops" }, "-3", "-2" },
		{ { "rtx.autoExposure.halo.compensationDayEv" }, "14", "14" },
		{ { "rtx.autoExposure.halo.compensationNightEv" }, "10", "10" },
	};
	RoomValue& g_exposure_floor = g_room_values[0];
	RoomValue& g_darkening_begins = g_room_values[2];
	RoomValue& g_darkening_ends = g_room_values[3];
	constexpr float kDayLamps = -7.0f;
	constexpr float kNightLamps = -3.0f;
	// lightsEv and emissiveOffsetEv together by day. At night a glow follows the lamps.
	constexpr float kDayGlowStops = -3.0f;
	constexpr float kRoomGlow = 3.0f;
	RoomValue g_room_lamps[] = {
		{ { "rtx.hostCalibration.lightsEv" }, "0", "-3" },
		{ { "rtx.hostCalibration.emissiveOffsetEv" }, "-4", "0" },
	};
	// What glows on the weapon and the Pip-Boy in the player's hands is set beside the exposure, not beside the sun.
	RoomValue g_held_glow = { { "rtx.hostCalibration.viewModelEmissiveReferenceExposure" }, "16", "16" };

	// The most a material's glow may have, see strongest_glow in fnv.hpp.
	constexpr float kDarkGlow = 2.0f;
	constexpr float kDayGlow = 1.0f;
	float g_outdoor_glow = kDarkGlow;

	// 1 at night and 0 by day, by the sun's height in degrees.
	float night_share(float sun_height) { return std::clamp((5.0f - sun_height) / 10.0f, 0.0f, 1.0f); }

	// The meter's light levels in EV between which the picture outdoors becomes darker, by the sun's height in degrees. An
	// overcast noon and a clear dusk have the same light, but the game draws a rainy noon nearly as bright as a clear one
	// and its dusk far darker. So under a high sun the darkening begins later.
	void set_darkening(float sun_height)
	{
		const float high = std::clamp((sun_height - 10.0f) / 30.0f, 0.0f, 1.0f);
		char text[16];
		std::snprintf(text, sizeof text, "%.1f", 16.0f - 4.0f * high);
		g_darkening_begins.outdoors = text;
		std::snprintf(text, sizeof text, "%.1f", 12.0f - 4.0f * high);
		g_darkening_ends.outdoors = text;
	}

	// The game's sky is as blue above a shaded yard as above the open desert. The meter would brighten a picture that is mostly
	// shade until the sky is white. So by day it takes no scene for darker than a shaded place under this sun and weather: 2^-3
	// under a clear noon sky, and less as the sun sinks and its light has further to go through the air. Open ground is brighter
	// than that at every hour.
	void set_shade_floor(float sun_height)
	{
		constexpr float kNoonFloor = -3.0f, kNoonHeight = 77.5f, kAir = 1.25f, kNone = -24.0f;
		float floor = kNone;
		if (sun_height > 0.5f)
			floor = kNoonFloor + kAir * std::log2((std::min)(std::sin(sun_height / kDegrees) / std::sin(kNoonHeight / kDegrees), 1.0f)) - fnv::light_lost_to_weather();
		char text[16];
		std::snprintf(text, sizeof text, "%.1f", (std::max)(floor, kNone));
		g_exposure_floor.outdoors = text;
	}

	// The strength of the lamps outdoors in stops, by the sun's height in degrees. At night they have to light the streets.
	// By day the lower strength fits the original's pictures. Glowing surfaces have a strength of their own then: the game
	// adds a glow to the light on a surface and cuts the sum off at full brightness, so what glows is as bright as what the
	// sun lights. The glow in the player's hands has to be as bright in the picture whatever the glow outdoors is. It
	// changes in steps, since each one changes every lamp.
	void set_outdoor_lamps(float sun_height)
	{
		const float night = night_share(sun_height);
		const float lamps = std::round((kDayLamps + (kNightLamps - kDayLamps) * night) * 2.0f) / 2.0f;
		const auto text = [](float value) { char t[32]; std::snprintf(t, sizeof t, "%g", value); return std::string(t); };
		g_room_lamps[0].outdoors = text(lamps);
		const float glow = std::round((kDayGlowStops + (kNightLamps - kDayGlowStops) * night) * 2.0f) / 2.0f;
		g_room_lamps[1].outdoors = text(glow - lamps);
		g_held_glow.outdoors = text(std::exp2(std::round((1.0f - kNightLamps) * night * 2.0f) / 2.0f));
		g_outdoor_glow = std::round((kDayGlow + (kDarkGlow - kDayGlow) * night) * 4.0f) / 4.0f;
	}

	// Reads FNV_PROXY_ROOM_LAMPS. Returns false when the lamps stay as rtx.conf has them.
	bool read_room_lamps()
	{
		const char* v = std::getenv("FNV_PROXY_ROOM_LAMPS");
		if (!v || !v[0]) return true;
		char* end = nullptr;
		const float stops = std::strtof(v, &end);
		if (end == v) return false;
		char text[32];
		std::snprintf(text, sizeof text, "%g", stops);
		g_room_lamps[0].room = text;
		std::snprintf(text, sizeof text, "%g", kDayLamps + kRoomGlow - stops);
		g_room_lamps[1].room = text;
		return true;
	}

	// The stops the player adds in rooms.
	float g_room_brightness = 0.0f;

	void send_room_values()
	{
		static const bool lamps = read_room_lamps();
		static const bool wanted = [] {
			const char* v = std::getenv("FNV_PROXY_ROOM_EXPOSURE");
			if (!v || !v[0]) return true;
			const char* comma = std::strchr(v, ',');
			if (!comma) return false;
			g_room_values[0].room.assign(v, comma);
			g_room_values[1].room = comma + 1;
			return true;
		}();
		static const float stops = static_cast<float>(std::atof(g_room_values[1].room.c_str()));
		static float added = 0.0f;
		if (std::exchange(added, g_room_brightness) != g_room_brightness)
		{
			char text[32];
			std::snprintf(text, sizeof text, "%g", stops + added);
			g_room_values[1].room = text;
		}
		const bool room = in_room();
		const auto value = [room](const RoomValue& v) { return (room ? v.room : v.outdoors).c_str(); };
		// In every frame, since a game can start anywhere and rtx.conf cannot know where. Values that are there already cost nothing.
		if (wanted) for (RoomValue& v : g_room_values) v.setting.send(value(v));
		if (lamps)
		{
			for (RoomValue& v : g_room_lamps) v.setting.send(value(v));
			g_held_glow.setting.send(value(g_held_glow));
		}
		g_held_objects.setting.send(value(g_held_objects));
		static int told = -1;
		if (told == room) return;
		told = room;
		if (g_log)
		{
			std::fprintf(g_log, "FNV sky: %s, exposure floor %s, %s stops, lamps %s\n", room ? "in a room" : "outdoors",
				wanted ? value(g_room_values[0]) : "as in rtx.conf", wanted ? value(g_room_values[1]) : "unchanged",
				lamps ? value(g_room_lamps[0]) : "as in rtx.conf");
			std::fflush(g_log);
		}
	}

	// For players who choose the game's own sky in the menu: the light of its sun or moon, its fog, and how bright all of them
	// are beside the lamps, in stops by day and at night. The runtime takes them only while it shows that sky.
	// By day its light is as strong as that of the ray traced sky, which the lamps and the exposure are set for. The game's
	// own nights are nearly as bright as its days, and only its colour pass makes them dark. Here the night is as dark as in
	// the game's finished picture.
	// The exposure meters that sky together with the ground, which leaves the picture darker than the game's own under a high
	// sun. The third value brightens it again. In the evening the two agree without it.
	// FNV_PROXY_ORIGINAL_SKY gives other stops as "day,night,exposure under a high sun".
	float g_original_day = 2.0f, g_original_night = -6.5f, g_original_exposure = 0.9f;

	void send_original_sky(uintptr_t sky, float sun_height)
	{
		static const bool read_stops = [] {
			const char* v = std::getenv("FNV_PROXY_ORIGINAL_SKY");
			if (v) std::sscanf(v, "%f,%f,%f", &g_original_day, &g_original_night, &g_original_exposure);
			return true;
		}();
		(void)read_stops;
		const float night = night_share(sun_height), high = std::clamp((sun_height - 20.0f) / 40.0f, 0.0f, 1.0f);
		static char sent_light[96] = "", sent_fog[96] = "", sent_stops[16] = "", sent_exposure[16] = "";
		char light[96] = "", fog[96] = "", stops[16], exposure[16];
		SkyLight l;
		Fog f;
		// In a room the light of the sky object is that of the room, which comes through every wall.
		if (sky && !in_room() && read_sky_light(sky, l))
			std::snprintf(light, sizeof light, "%.3f %.3f %.3f %.3f %.3f %.3f", l.toward.x, l.toward.y, l.toward.z, l.colour[0], l.colour[1], l.colour[2]);
		if (sky && !in_room() && read_fog(sky, f))
			std::snprintf(fog, sizeof fog, "%.0f %.0f %.3f %.3f %.3f %.3f", f.start, f.end, f.power, f.colour[0], f.colour[1], f.colour[2]);
		std::snprintf(stops, sizeof stops, "%.1f", g_original_day + (g_original_night - g_original_day) * night);
		std::snprintf(exposure, sizeof exposure, "%.1f", sky && !in_room() ? g_original_exposure * high : 0.0f);
		if (std::strcmp(light, sent_light) && fnv::set_game_value("__sky.originalLight", light)) std::memcpy(sent_light, light, sizeof light);
		if (std::strcmp(fog, sent_fog) && fnv::set_game_value("__sky.originalFog", fog))
		{
			std::memcpy(sent_fog, fog, sizeof fog);
			// It changes with every minute of the game, so the log gets it twice a minute at most.
			static ULONGLONG told = 0;
			const ULONGLONG now = GetTickCount64();
			if (g_log && (!told || now - told > 30000))
			{
				told = now;
				std::fprintf(g_log, "FNV sky: fog under the game's own sky (from, to, power, colour): %s\n", fog[0] ? fog : "none");
				std::fflush(g_log);
			}
		}
		if (std::strcmp(stops, sent_stops) && fnv::set_game_value("__sky.originalStops", stops)) std::memcpy(sent_stops, stops, sizeof stops);
		if (std::strcmp(exposure, sent_exposure) && fnv::set_game_value("__sky.originalExposureBias", exposure)) std::memcpy(sent_exposure, exposure, sizeof exposure);
	}

	// The murk under water, which the engine's shaders draw as a fog. Its colour is one of the finished picture, as the runtime
	// wants it.
	void send_water(uintptr_t sky)
	{
		static char sent[128] = "";
		char text[128] = "";
		float surface = 0.0f;
		Fog f;
		if (sky && read_water(surface) && read_fog(sky, f))
		{
			std::snprintf(text, sizeof text, "%.0f %.0f %.3f %.5f %.5f %.5f %.1f", f.start, f.end, f.power,
				f.colour[0], f.colour[1], f.colour[2], surface);
		}
		if (!std::strcmp(text, sent)) return;
		const bool crossed = !text[0] || !sent[0];
		if (!fnv::set_game_value("__water.fog", text)) return;
		std::memcpy(sent, text, sizeof text);
		if (crossed && g_log)
		{
			std::fprintf(g_log, "FNV sky: %s%s\n", text[0] ? "under water, its fog (from, to, power, colour, surface): " : "out of the water", text);
			std::fflush(g_log);
		}
	}

	float height(const Direction& d) { return std::asin(d.z) * kDegrees; }
	// Clockwise from north. The game's x axis points east and its y axis north.
	float turn(const Direction& d)
	{
		const float degrees = std::atan2(d.x, d.y) * kDegrees;
		return degrees < 0.0f ? degrees + 360.0f : degrees;
	}
}

void fnv::follow_sky(FILE* log, HMODULE bridge)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	if (!known_exe()) return;
	const char* why = nullptr;
	if (const char* v = std::getenv("FNV_PROXY_OWN_SKY"); v && v[0] == '1') why = "FNV_PROXY_OWN_SKY=1";
	else if (const auto init = bridge ? reinterpret_cast<PFN_remixapi_InitializeLibrary>(GetProcAddress(bridge, "remixapi_InitializeLibrary")) : nullptr; !init)
		why = "d3d9_remix.dll has no Remix API";
	else
	{
		// The first version of the interface has all that is used here, and every newer runtime serves it.
		const remixapi_InitializeLibraryInfo info { REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, nullptr, REMIXAPI_VERSION_BASELINE };
		remixapi_Interface api {};
		if (init(&info, &api) != REMIXAPI_ERROR_CODE_SUCCESS) why = "the Remix API did not start, see exposeRemixApi in .trex\\bridge.conf";
		else
		{
			// From the table: the 32-bit bridge exports SetGameValue only under its decorated name.
			g_set = api.SetConfigVariable;
			g_set_value = api.SetGameValue;
			g_get_value = api.GetGameValue;
			g_menu_state = api.GetUIState;
		}
	}
	g_on = g_set != nullptr;
	if (log)
	{
		if (g_on) std::fprintf(log, "FNV sky: the sun and the moon follow the game's\n");
		else std::fprintf(log, "FNV sky: the sun and the moon stay where rtx.conf puts them (%s)\n", why ? why : "no function to send them");
		std::fflush(log);
	}
}

void fnv::set_room_brightness(float stops) { g_room_brightness = stops; }

float fnv::strongest_glow()
{
	return in_room() ? kDarkGlow : g_outdoor_glow;
}

bool fnv::set_option(const char* name, const char* value)
{
	return g_set && g_set(name, value) == REMIXAPI_ERROR_CODE_SUCCESS;
}

bool fnv::set_game_value(const char* name, const char* value)
{
	if (!g_set) return false;
	const bool taken = g_set_value && g_set_value(name, value) == REMIXAPI_ERROR_CODE_SUCCESS;
	static int shown = -1;
	if (shown != int(taken) && g_log)
	{
		if (taken) std::fprintf(g_log, "FNV sky: the runtime takes the weather's values (%s = %s)\n", name, value);
		else std::fprintf(g_log, "FNV sky: the runtime does not take the weather's values (%s, %s)\n", name, g_set_value ? "it refused" : "no function to send them");
		std::fflush(g_log);
	}
	shown = int(taken);
	return taken;
}

bool fnv::read_game_value(const char* name, char* value, unsigned size)
{
	uint32_t length = 0;
	return g_get_value && g_get_value(name, value, size, &length) == REMIXAPI_ERROR_CODE_SUCCESS && length && length <= size;
}

bool fnv::MenuValue::read(char* value, unsigned size)
{
	constexpr unsigned kAskEvery = 60, kAskEveryInMenu = 20;
	++frame;
	const bool open = runtime_menu_open();
	if (open) last_menu = frame;
	if (known && frame - last_menu > 3 * kAskEveryInMenu) return false;
	if (static_cast<int>(frame - next) < 0) return false;
	next = frame + (open || known ? kAskEveryInMenu : kAskEvery);
	const bool answer = read_game_value(name, value, size);
	known |= answer;
	return answer;
}

bool fnv::runtime_menu_open() { return g_menu_state && g_menu_state() != REMIXAPI_UI_STATE_NONE; }

void fnv::send_sky()
{
	if (!g_on) return;
	static uintptr_t known_sky = 0;
	static unsigned frames = 0;
	static int shown_phase = -1;
	send_room_values();
	Reading r;
	const bool readable = read_sky(r);
	if (!readable || r.sky != known_sky)
	{
		known_sky = r.sky;
		frames = 0;
		shown_phase = -1;
		if (!readable)
		{
			fnv::send_weather(g_log, 0, false, 1.0f, false);
			send_original_sky(0, 90.0f);
			send_water(0);
			g_exposure_floor.outdoors = "-24";
		}
		return;
	}
	if (++frames < kSettledFrames) return;
	const float day = r.has_sun ? (std::clamp)((height(r.sun) + kDuskHeight) / (2.0f * kDuskHeight), 0.0f, 1.0f) : 1.0f;
	fnv::send_weather(g_log, r.sky, frames == kSettledFrames, day, in_room());

	if (r.has_sun)
	{
		g_sun_height.send(height(r.sun), "%.2f");
		g_sun_turn.send(turn(r.sun), "%.2f");
		set_outdoor_lamps(height(r.sun));
		set_darkening(height(r.sun));
		set_shade_floor(height(r.sun));
		send_original_sky(r.sky, height(r.sun));
	}
	else g_exposure_floor.outdoors = "-24";
	send_water(r.sky);
	g_moon_on.send(r.has_moon ? "1" : "0");
	if (r.has_moon)
	{
		g_moon_height.send(height(r.moon), "%.2f");
		g_moon_turn.send(turn(r.moon), "%.2f");
		// The game picks the phase once a day, and its moon shows the new one after it was below the horizon. The game
		// counts from the full moon (0) over the new moon (4), the runtime from the new moon (0) to the next (1).
		if (shown_phase < 0 || r.moon.z <= 0.0f) shown_phase = static_cast<int>(r.moon_phase);
		const float phase = (std::max)(static_cast<float>((shown_phase + 4) & 7) / 8.0f, kNewMoon);
		g_moon_phase.send(phase, "%.3f");
		// The game's nights are equally bright at every phase, while a real new moon would leave them black. So the moon
		// gives the same light every night, and only its disc shows the phase. The stops are added to the player's own
		// settings for both, which are in the menu.
		fnv::set_moonlight(moonlight_lost(phase) - moonlight_lost(kNightPhase));
	}
	static int logged_hour = -1;
	if (g_log && static_cast<int>(r.hour) != logged_hour)
	{
		logged_hour = static_cast<int>(r.hour);
		std::fprintf(g_log, "FNV sky: %.2f h (%s), sun %.1f high, turned %.1f%s; moon %.1f high, turned %.1f, phase %d%s\n", r.hour,
			r.night ? "night" : "day", height(r.sun), turn(r.sun), r.has_sun ? "" : " (not read)", height(r.moon), turn(r.moon),
			shown_phase, r.has_moon ? "" : " (not read)");
		std::fflush(g_log);
	}
}
