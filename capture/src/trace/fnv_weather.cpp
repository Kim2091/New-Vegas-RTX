// Fallout: New Vegas weather for the ray traced sky. The runtime shows the weather preset bound to the first id it knows
// among those reported here: the form id, the plugin's name with the id inside the plugin, and the kind of weather, which
// is read from the weather record itself, so a weather that a mod adds has one too. The way of reading and sorting them is
// taken from New Vegas RTX 1.4.0 (src/comp/game/weather.cpp). See docs/how-it-works.md, "The weather".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace
{
	// After a load the sky snaps to its weather for this many frames instead of fading into it.
	constexpr unsigned kSnapFrames = 30;
	// Limits on the weather record, in game units and as raw bytes.
	constexpr float kFogFar = 20000.0f, kHazeFar = 60000.0f;
	constexpr unsigned kDustWind = 100, kStormThunder = 200;

	struct Fog { float near_, far_, power; };

	struct Weather
	{
		uint32_t id = 0;
		uint8_t wind = 0, thunder = 0, kind = 0;
		float fog_far = 0.0f;
		Fog day {}, night {};
		uint32_t fog_colour = 0, sunlight = 0;  // by day, 0xRRGGBB
		float light = 0.0f;                     // on a surface in the sun by day, see light_of
		char plugin[0x104] = {};
	};

	// The weathers of the game and its add-ons as they come, without any mod.
	struct Own { int plugin; uint32_t id; Fog day, night; uint32_t fog_colour, sunlight; float light; };
	constexpr const char* kOwnPlugins[] = { "FalloutNV.esm", "DeadMoney.esm", "HonestHearts.esm", "OldWorldBlues.esm", "LonesomeRoad.esm" };
	constexpr Own kOwn[] = {
#include "fnv_weathers.inc"
	};
	constexpr uint32_t kMojaveSunlight = 0xFFE3AA;
	constexpr float kMojaveLight = 1.17f;  // NVWastelandClear's, and nearly that of all other weathers of the Mojave
	// The engine draws its light in the steps of the screen, so a factor on it is about twice as many stops of real light.
	constexpr float kStopsPerDoubling = 2.0f;

	struct Reading
	{
		bool now = false, before = false;
		Weather current, outgoing;
		float share = 1.0f;
	};

	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const volatile T*>(address); }
	bool pointer(uintptr_t p) { return p >= 0x10000 && !(p & 3); }

	// The light of the engine's own picture on a surface in the sun. The same sum as in tools/fnv/weather_table.py.
	float light_of(uint32_t even, uint32_t sunlight, float dimmer)
	{
		const auto bright = [](uint32_t c) { return (0.299f * (c >> 16 & 0xFF) + 0.587f * (c >> 8 & 0xFF) + 0.114f * (c & 0xFF)) / 255.0f; };
		return bright(even) + 0.7f * bright(sunlight) * dimmer;
	}

	bool read_record(uintptr_t weather, Weather& out)
	{
		using namespace fnv::addr;
		if (!pointer(weather) || read<uintptr_t>(weather) != kWeatherVtable.address) return false;
		out.id = read<uint32_t>(weather + kFormId);
		out.wind = read<uint8_t>(weather + kWeatherData);
		out.thunder = read<uint8_t>(weather + kWeatherData + 10);
		out.kind = read<uint8_t>(weather + kWeatherData + 11);
		// The day's far fog, or the night's in a record that leaves the day's at 0.
		const float day = read<float>(weather + kWeatherFog + 4), night = read<float>(weather + kWeatherFog + 12);
		out.fog_far = day > 0.0f ? day : night > 0.0f ? night : 0.0f;
		const auto fog = [weather](unsigned i) { return read<float>(weather + kWeatherFog + 4 * i); };
		const auto colour = [weather](uintptr_t at) { return uint32_t { read<uint8_t>(weather + at) } << 16
			| uint32_t { read<uint8_t>(weather + at + 1) } << 8 | read<uint8_t>(weather + at + 2); };
		out.day = { fog(0), fog(1), fog(4) };
		out.night = { fog(2), fog(3), fog(5) };
		out.fog_colour = colour(kWeatherFogColourByDay);
		out.sunlight = colour(kWeatherSunlightByDay);
		out.light = light_of(colour(kWeatherEvenLightByDay), out.sunlight, read<float>(kSunlightDimmer.address));

		out.plugin[0] = 0;
		const uintptr_t data = read<uintptr_t>(kDataHandler.address);
		const uint32_t index = out.id >> 24;
		if (!pointer(data) || index >= read<uint32_t>(data + kPluginCount)) return true;
		const uintptr_t plugin = read<uintptr_t>(data + kPlugins + 4 * index);
		if (!pointer(plugin)) return true;
		for (size_t i = 0; i + 1 < sizeof out.plugin; ++i)
		{
			out.plugin[i] = read<char>(plugin + kPluginName + i);
			out.plugin[i + 1] = 0;
			if (!out.plugin[i]) break;
		}
		return true;
	}

	bool read_weather(uintptr_t sky, Reading& r)
	{
		using namespace fnv::addr;
		__try
		{
			const uintptr_t current = read<uintptr_t>(sky + kSkyWeather), outgoing = read<uintptr_t>(sky + kSkyWeatherBefore);
			r.now = read_record(current, r.current);
			r.before = r.now && outgoing != current && read_record(outgoing, r.outgoing);
			const float share = read<float>(sky + kSkyWeatherShare);
			r.share = share >= 0.0f ? (share < 1.0f ? share : 1.0f) : 0.0f;
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	const char* kind_of(const Weather& w)
	{
		const bool fair = w.kind & 1, cloudy = w.kind & 2, rainy = w.kind & 4, snow = w.kind & 8, windy = w.wind >= kDustWind;
		if (rainy) return w.thunder <= kStormThunder ? "storm" : "rain";
		if (snow) return "snow";
		if (w.fog_far > 0.0f && w.fog_far <= kFogFar) return windy ? "dust" : "fog";
		// The game draws a fair weather with a clear blue sky and dark hills, also when its fog ends at 30000 units.
		if (w.fog_far > 0.0f && w.fog_far <= kHazeFar && (windy || !fair)) return windy ? "dust" : cloudy ? "overcast" : "haze";
		return cloudy ? "cloudy" : "clear";
	}

	// Most specific first. The id inside the plugin is the same in every load order.
	void ids_of(const Weather& w, char* out, size_t size)
	{
		if (w.plugin[0]) std::snprintf(out, size, "%08X, %s:%06X, fnv.%s", w.id, w.plugin, w.id & 0xFFFFFF, kind_of(w));
		else std::snprintf(out, size, "%08X, fnv.%s", w.id, kind_of(w));
	}

	// What a mod changed about a weather, as factors. The presets of the runtime were made for the game's own weathers, so
	// they fit again once the factors are laid over them. All 1 without such a mod.
	struct Change
	{
		float view = 1.0f, fog_light = 1.0f, light = 1.0f;
		float fog[3] = { 1.0f, 1.0f, 1.0f }, sun[3] = { 1.0f, 1.0f, 1.0f };
	};

	// The distance at which the engine's fog covers three quarters of a thing. 0 without fog.
	float view_of(const Fog& f)
	{
		return f.far_ > 0.0f && f.power > 0.0f ? (std::max)(f.near_ + (f.far_ - f.near_) * std::pow(0.75f, 1.0f / f.power), 0.0f) : 0.0f;
	}

	float times(float now, float before)
	{
		return now > 0.0f && before > 0.0f && std::isfinite(now) ? (std::clamp)(now / before, 0.1f, 20.0f) : 1.0f;
	}

	// Per part of the colour, as a factor of at most 1 for the hue and one for the brightness.
	float change_of_colour(uint32_t now, uint32_t before, float (&hue)[3])
	{
		const auto part = [](uint32_t c, int i) { return static_cast<float>((std::max)(c >> (16 - 8 * i) & 0xFF, 8u)); };
		if (!now || !before) return 1.0f;
		for (int i = 0; i < 3; ++i) hue[i] = part(now, i) / part(before, i);
		const float peak = (std::max)({ hue[0], hue[1], hue[2] });
		for (float& h : hue) h /= peak;
		return peak;
	}

	Change change_of(const Weather& w, float day)
	{
		Change c;
		int plugin = 0;
		while (plugin < static_cast<int>(std::size(kOwnPlugins)) && _stricmp(w.plugin, kOwnPlugins[plugin])) ++plugin;
		if (plugin == static_cast<int>(std::size(kOwnPlugins)))
		{
			// A weather of a mod shows the preset of its kind, which was made for the Mojave's sunlight.
			if (!w.plugin[0]) return c;
			change_of_colour(w.sunlight, kMojaveSunlight, c.sun);
			c.light = times(w.light, kMojaveLight);
			return c;
		}
		const auto own = std::find_if(std::begin(kOwn), std::end(kOwn), [&](const Own& o) { return o.plugin == plugin && o.id == (w.id & 0xFFFFFF); });
		if (own == std::end(kOwn)) return c;
		const float by_day = times(view_of(w.day), view_of(own->day)), at_night = times(view_of(w.night), view_of(own->night));
		c.view = std::exp(std::log(at_night) + (std::log(by_day) - std::log(at_night)) * day);
		change_of_colour(w.sunlight, own->sunlight, c.sun);
		c.light = times(w.light, own->light);
		c.fog_light = 1.0f + (change_of_colour(w.fog_colour, own->fog_colour, c.fog) - 1.0f) * day;
		for (float& f : c.fog) f = 1.0f + (f - 1.0f) * day;
		return c;
	}

	// The two weathers of a change, by the share of the new one.
	Change blended(const Change& a, const Change& b, float share)
	{
		const auto mix = [share](float x, float y) { return x + (y - x) * share; };
		Change c;
		c.view = std::exp(mix(std::log(a.view), std::log(b.view)));
		c.fog_light = mix(a.fog_light, b.fog_light);
		c.light = std::exp(mix(std::log(a.light), std::log(b.light)));
		for (int i = 0; i < 3; ++i) { c.fog[i] = mix(a.fog[i], b.fog[i]); c.sun[i] = mix(a.sun[i], b.sun[i]); }
		return c;
	}

	// As factors on what the preset shows, for __sky.settings (docs/RemixSkyAPI.md of the runtime). Empty without a change.
	void text_of(const Change& c, char* out, size_t size)
	{
		const auto same = [](float f) { return std::fabs(f - 1.0f) < 0.015f; };
		const auto even = [&](const float (&f)[3]) { return same(f[0]) && same(f[1]) && same(f[2]); };
		size_t used = 0;
		out[0] = 0;
		const auto add = [&](const char* format, auto... values)
		{
			const int n = std::snprintf(out + used, size - used, format, values...);
			if (n > 0) used = (std::min)(used + n, size - 1);
		};
		if (!same(c.view)) add("fogVisibilityMeters*=%.2f;", c.view);
		if (!same(c.fog_light)) add("fogAlbedo*=%.2f;", c.fog_light);
		if (!even(c.fog)) add("fogTint*=%.2f, %.2f, %.2f;aerosolTint*=%.2f, %.2f, %.2f;", c.fog[0], c.fog[1], c.fog[2], c.fog[0], c.fog[1], c.fog[2]);
		if (!even(c.sun)) add("sunIlluminance*=%.2f, %.2f, %.2f;", c.sun[0], c.sun[1], c.sun[2]);
	}

	// The stops that even out the moon's light over its phases, see set_moonlight.
	float g_moon_stops = 0.0f;
	float g_light_lost = 24.0f;

	float light_lost(const Weather& w)
	{
		const char* kind = kind_of(w);
		return !std::strcmp(kind, "clear") ? 0.0f : !std::strcmp(kind, "cloudy") ? 1.0f : 5.0f;
	}

	void add_moonlight(char* out, size_t size)
	{
		const size_t used = std::strlen(out);
		if (std::fabs(g_moon_stops) >= 0.005f)
			std::snprintf(out + used, size - used, "moonlightGainStops+=%.2f;moonDiscGainStops+=%.2f;", g_moon_stops, -g_moon_stops);
	}

	void send_change(const char* text)
	{
		static char last[352] = "";
		static bool on = false;
		if (!std::strcmp(last, text)) return;
		if (!on) on = fnv::set_option("rtx.weather.gameSky", "True");
		if (on && fnv::set_game_value("__sky.settings", text)) std::snprintf(last, sizeof last, "%s", text);
	}

	// The stops of light that a mod's weather has more by day, for __sky.exposureBias. The game's colour pass, which runs over
	// the finished picture, has the other half of what such a mod sets: it is darker where the sun is stronger.
	void send_brightness(float stops)
	{
		static float last = 0.0f;
		stops = std::round((std::clamp)(stops, -3.0f, 3.0f) * 8.0f) / 8.0f;
		if (stops == last || (last == 0.0f && !fnv::set_option("rtx.weather.gameSky", "True"))) return;
		char text[16];
		std::snprintf(text, sizeof text, "%.3f", stops);
		if (fnv::set_game_value("__sky.exposureBias", text)) last = stops;
	}

	struct Setting
	{
		const char* name;
		char last[352] = { 1 };  // no value the runtime could already have

		void send(const char* value)
		{
			if (!std::strcmp(last, value)) return;
			if (fnv::set_option(name, value)) std::snprintf(last, sizeof last, "%s", value);
		}
	};
	Setting g_current { "rtx.weather.gameWeather" }, g_outgoing { "rtx.weather.gameWeatherOutgoing" };
	Setting g_share { "rtx.weather.gameWeatherBlend" };
}

void fnv::set_moonlight(float stops) { g_moon_stops = stops; }
float fnv::light_lost_to_weather() { return g_light_lost; }

void fnv::send_weather(FILE* log, uintptr_t sky, bool new_sky, float day, bool room)
{
	static const bool on = [] { const char* v = std::getenv("FNV_PROXY_WEATHER"); return !(v && v[0] == '0'); }();
	static unsigned snap = 0;
	static uint32_t logged = ~0u, logged_before = ~0u;
	if (!on)
	{
		char only_moon[80] = "";
		add_moonlight(only_moon, sizeof only_moon);
		return send_change(only_moon);
	}
	if (new_sky) snap = kSnapFrames;

	Reading r;
	float stops = 0.0f;
	char current[352] = "", outgoing[352] = "", share[16] = "-1", change[352] = "", settings[352];
	g_light_lost = 24.0f;
	if (sky && read_weather(sky, r) && r.now)
	{
		g_light_lost = light_lost(r.current);
		if (r.before) g_light_lost += (light_lost(r.outgoing) - g_light_lost) * (1.0f - r.share);
		ids_of(r.current, current, sizeof current);
		// In steps, so that dusk and a change of the weather send a few values and not one per frame.
		day = std::round(day * 16.0f) / 16.0f;
		Change c = change_of(r.current, day);
		if (r.before) c = blended(change_of(r.outgoing, day), c, std::round(r.share * 32.0f) / 32.0f);
		text_of(c, change, sizeof change);
		if (!room) stops = kStopsPerDoubling * std::log2(c.light) * day;
		if (r.before)
		{
			snap = 0;
			ids_of(r.outgoing, outgoing, sizeof outgoing);
			std::snprintf(share, sizeof share, "%.2f", r.share);
		}
		else if (snap)
		{
			--snap;
			std::memcpy(outgoing, current, sizeof outgoing);
			std::snprintf(share, sizeof share, "1");
		}
	}
	g_current.send(current);
	g_outgoing.send(outgoing);
	g_share.send(share);
	std::memcpy(settings, change, sizeof settings);
	add_moonlight(settings, sizeof settings);
	send_change(settings);
	send_brightness(stops);

	const uint32_t now = r.now ? r.current.id : 0, before = r.before ? r.outgoing.id : 0;
	if (log && (now != logged || before != logged_before))
	{
		logged = now;
		logged_before = before;
		if (!r.now) std::fprintf(log, "FNV weather: none here\n");
		else std::fprintf(log, "FNV weather: %s (flags %02x, wind %u, thunder %u, fog %.0f, light %.2f, %+.2f stops)%s%s%s%s\n", current, r.current.kind, r.current.wind,
			r.current.thunder, r.current.fog_far, r.current.light, stops, r.before ? ", coming from " : "", r.before ? outgoing : "",
			change[0] ? ", other than the game's own: " : "", change);
		std::fflush(log);
	}
}
