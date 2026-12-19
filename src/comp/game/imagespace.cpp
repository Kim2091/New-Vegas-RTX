#include "std_include.hpp"
#include "imagespace.hpp"

#include "nvse_link.hpp"
#include "shared/common/config.hpp"
#include "shared/common/remix_api.hpp"
#include "shared/fnv_exe.hpp"

#include <cmath>

namespace comp::game::imagespace
{
	namespace
	{
		// ---- The engine's layout (FalloutNV.exe 1.4.0.525, the decompilation's
		// ImageSpaceManager, 0x31C bytes) ----
		//
		// +0x14  current parameter data (ImageSpaceModifierParameterData, 38
		//        floats): [0..14] HDR (eye adaptation, blur radius, ...),
		//        [15..17] bloom (blur radius, alpha interior, alpha exterior),
		//        [18..20] get-hit, [21..24] night eye, [25..36] colour: 25
		//        saturation, 26 contrast pivot ("average luminance"), 27
		//        contrast, 28 brightness (the HDR shader's c19), 29..32 tint
		//        r g b amount (c20), 33..36 fade r g b amount (c22)
		// +0x25C the highest blur radius, +0x264 the highest double vision
		// +0x26C radial blur strength, ramp up, start, ramp down, down start,
		// +0x294 its centre (x, y)
		constexpr uintptr_t kCurrent = 0x14;
		constexpr uintptr_t kBlur = 0x25C;
		constexpr uintptr_t kDouble = 0x264;
		constexpr uintptr_t kRadial = 0x26C;
		constexpr uintptr_t kRadialCentre = 0x294;
		constexpr int kSat = 25, kPivot = 26, kContrast = 27, kBright = 28, kTint = 29, kFade = 33;
		constexpr int kHdrBlurRadius = 1, kBloomInterior = 16, kBloomExterior = 17;

		// TES: +0x34 the interior cell (null outside), +0x6C the active
		// modifier list (BSSimpleList: item, next). An instance
		// (ImageSpaceModifierInstance): +0x8 weather flag, +0xC strength; one
		// played from a record (ImageSpaceModifierInstanceForm) has the
		// record at +0x1C, whose form ID is at +0xC.
		constexpr uintptr_t kTesInterior = 0x34;
		constexpr uintptr_t kTesModifiers = 0x6C;

		struct Raw
		{
			float cur[38];
			float blur, dbl;
			float radial[5];
			float centre[2];
			float hit_blur, hit_blur_scale;
			bool interior;
			int playing;              // modifiers other than the weather's with strength above 0
			uint32_t forms[6];        // their records' form IDs (0: not played from a record)
			int nforms;
		};

		bool valid(uintptr_t p) { return p >= 0x10000 && p < 0x80000000u && !(p & 3); }

		bool read_unguarded(Raw& r)
		{
			const auto& a = fnv_exe::addr();
			const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(a.image_space_manager);
			const uintptr_t tes = *reinterpret_cast<const uintptr_t*>(a.tes);
			if (!valid(mgr) || !valid(tes)) return false;
			auto f = [mgr](uintptr_t off) { return *reinterpret_cast<const float*>(mgr + off); };
			for (int i = 0; i < 38; i++) r.cur[i] = f(kCurrent + 4 * i);
			r.blur = f(kBlur);
			r.dbl = f(kDouble);
			for (int i = 0; i < 5; i++) r.radial[i] = f(kRadial + 4 * i);
			r.centre[0] = f(kRadialCentre);
			r.centre[1] = f(kRadialCentre + 4);
			r.hit_blur = *reinterpret_cast<const float*>(a.hit_blur);
			r.hit_blur_scale = *reinterpret_cast<const float*>(a.hit_blur_scale);
			r.interior = *reinterpret_cast<const uintptr_t*>(tes + kTesInterior) != 0;

			r.playing = 0;
			r.nforms = 0;
			uintptr_t node = tes + kTesModifiers;
			for (int n = 0; n < 128 && valid(node); n++)
			{
				const uintptr_t item = *reinterpret_cast<const uintptr_t*>(node);
				if (valid(item))
				{
					const bool weather = *reinterpret_cast<const uint8_t*>(item + 0x8) != 0;
					const float strength = *reinterpret_cast<const float*>(item + 0xC);
					if (!weather && strength > 0.0f)
					{
						r.playing++;
						uint32_t id = 0;
						if (*reinterpret_cast<const uintptr_t*>(item) == a.imod_instance_vtbl)
						{
							const uintptr_t form = *reinterpret_cast<const uintptr_t*>(item + 0x1C);
							if (valid(form)) id = *reinterpret_cast<const uint32_t*>(form + 0xC);
						}
						if (r.nforms < static_cast<int>(std::size(r.forms))) r.forms[r.nforms++] = id;
					}
				}
				node = *reinterpret_cast<const uintptr_t*>(node + 4);
			}
			return true;
		}

		bool read(Raw& r)
		{
			__try { return read_unguarded(r); }
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		bool in(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

		// What the game's records allow, with room: anything else is not
		// image-space data (a wrong address, or data not filled in yet).
		// A modifier's curve can overshoot below zero (Med-X takes saturation
		// to -0.0125), which the game's shader takes as it is; the values
		// sent are clamped at zero further down.
		bool plausible(const Raw& r)
		{
			if (!in(r.cur[kSat], -10.0f, 50.0f) || !in(r.cur[kPivot], -10.0f, 10.0f) ||
				!in(r.cur[kContrast], -10.0f, 50.0f) || !in(r.cur[kBright], -10.0f, 50.0f)) return false;
			for (int i = 0; i < 4; i++)
				if (!in(r.cur[kTint + i], -1.0f, 50.0f) || !in(r.cur[kFade + i], -1.0f, 50.0f)) return false;
			return in(r.blur, -1.0f, 1000.0f) && in(r.dbl, -1.0f, 100.0f) && in(r.radial[0], -1.0f, 1000.0f);
		}

		float clean(float v, float lo, float hi, float fallback)
		{
			if (!std::isfinite(v)) return fallback;
			return v < lo ? lo : (v > hi ? hi : v);
		}

		// One game value or option: sent only when its text changed, again
		// after a failed call.
		struct Sent
		{
			const char* key;
			bool option = false;   // SetConfigVariable instead of SetGameValue
			char last[96] = {};

			void push(const char* value)
			{
				if (std::strcmp(last, value) == 0) return;
				auto& api = shared::common::remix_api::get();
				const bool ok = option
					? api.m_bridge.SetConfigVariable(key, value) == REMIXAPI_ERROR_CODE_SUCCESS
					: (api.m_bridge.SetGameValue && api.m_bridge.SetGameValue(key, value) == REMIXAPI_ERROR_CODE_SUCCESS);
				if (!ok)
				{
					static bool s_warned = false;
					if (!s_warned)
					{
						s_warned = true;
						shared::common::log("ScreenEffects", std::format("the runtime did not take {} = {} -- the screen "
							"effects may not follow the game", key, value), shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
					}
					return;
				}
				strncpy_s(last, value, _TRUNCATE);
			}

			void pushf(const char* fmt, float a, float b = 0, float c = 0, float d = 0)
			{
				char buf[96];
				snprintf(buf, sizeof(buf), fmt, a, b, c, d);
				push(buf);
			}
		};

		Sent s_cinematic{ "__fnv.is.cinematic" };
		Sent s_tint{ "__fnv.is.tint" };
		Sent s_fade{ "__fnv.is.fade" };
		Sent s_blur{ "__fnv.is.blur" };
		Sent s_double{ "__fnv.is.doubleVision" };
		Sent s_radial{ "__fnv.is.radialBlur" };
		Sent s_radial_centre{ "__fnv.is.radialBlurCentre" };
		Sent s_bloom{ "__fnv.is.bloom" };
		Sent s_grade_sat{ "__grade.saturation" };
		Sent s_grade_bright{ "__grade.brightness" };
		Sent s_grade_contrast{ "__grade.contrast" };
		Sent s_grade_tint{ "__grade.tint" };
		Sent s_opt_all_presets{ "rtx.postfx.external.runGameDrivenWithPostFxOff", true };
		Sent s_opt_game_grade{ "rtx.tonemap.gameGrade", true };

		// The tracked slow part: saturation, brightness, contrast, pivot; tint r g b amount.
		struct Look
		{
			bool valid = false;
			float cin[4] = { 1, 1, 1, 0.5f };
			float tint[4] = { 1, 1, 1, 0 };
		};
		Look s_look;
		uint64_t s_last_ms = 0;
		uint64_t s_playing_since = 0;   // 0: nothing but the weather plays
		uint64_t s_last_playing = 0;
		uint32_t s_cut_serial = 0;
		bool s_logged_start = false;
		bool s_logged_implausible = false;
		bool s_neutral = false;         // the effect's values are at rest (no world)
		uint32_t s_shown_forms[6] = {};
		int s_shown_nforms = -1;
		int s_value_lines = 0;
		uint64_t s_last_value_line = 0;

		constexpr uint64_t kGraceMs = 1000;      // the look holds this long after the last modifier ends
		constexpr uint64_t kMaxHoldMs = 30000;   // then follows slowly while one keeps playing
		constexpr float kFollowS = 0.5f;
		constexpr float kSlowFollowS = 5.0f;

		void push_rest()
		{
			s_cinematic.push("1 1 1 0.5");
			s_tint.push("1 1 1 0");
			s_fade.push("0 0 0 0");
			s_blur.push("0");
			s_double.push("0 0");
			s_radial.push("0 0 0 0");
			s_radial_centre.push("0 0.5 0.5");
		}

		void log_forms(const Raw& r)
		{
			if (r.nforms == s_shown_nforms && std::equal(r.forms, r.forms + r.nforms, s_shown_forms)) return;
			s_shown_nforms = r.nforms;
			std::copy(r.forms, r.forms + r.nforms, s_shown_forms);
			std::string list;
			for (int i = 0; i < r.nforms; i++)
				list += std::format("{}{}", i ? " " : "", r.forms[i] ? std::format("{:08X}", r.forms[i]) : std::string("(no record)"));
			shared::common::log_event("ScreenEffects", r.playing
				? std::format("modifiers playing: {} [{}]", r.playing, list)
				: std::string("modifiers playing: none (only the weather's)"));
		}
	}

	void update()
	{
		const auto& cfg = shared::common::config::get().screen_effects;
		if (!cfg.enabled) return;
		const auto& a = fnv_exe::addr();
		if (!a.image_space_manager || !a.tes || !a.hit_blur || !a.hit_blur_scale)
		{
			static bool s_logged = false;
			if (!s_logged)
			{
				s_logged = true;
				shared::common::log("ScreenEffects", "this game version has no image-space addresses -- the game's screen "
					"effects are off", shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
			}
			return;
		}

		// The options the effect needs: on every graphics preset, and the
		// runtime's grade following __grade.* only with the game's look on.
		s_opt_all_presets.push(cfg.all_presets ? "True" : "False");
		s_opt_game_grade.push(cfg.game_look ? "True" : "False");

		// Loads and the main menu: no world to read.
		const bool linked = nvse_link::linked() && nvse_link::facts().ready;
		const bool loading = (a.loading_menu && *reinterpret_cast<const uintptr_t*>(a.loading_menu) != 0) ||
			(linked && nvse_link::facts().loading);
		const bool world = a.player && *reinterpret_cast<const uintptr_t*>(a.player) != 0;
		if (loading || !world)
		{
			if (!world && !s_neutral)
			{
				push_rest();
				s_neutral = true;
				s_look.valid = false;
			}
			return;
		}

		Raw r{};
		if (!read(r)) return;
		if (!plausible(r))
		{
			if (!s_logged_implausible)
			{
				s_logged_implausible = true;
				shared::common::log("ScreenEffects", std::format("SKIP: image-space values out of range (saturation {} "
					"brightness {} contrast {} tint {} fade {} blur {} double {} radial {})", r.cur[kSat], r.cur[kBright],
					r.cur[kContrast], r.cur[kTint + 3], r.cur[kFade + 3], r.blur, r.dbl, r.radial[0]),
					shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
			}
			return;
		}
		s_neutral = false;

		// The blend as the effect takes it.
		const float sat = clean(r.cur[kSat], 0, 8, 1), bright = clean(r.cur[kBright], 0, 8, 1);
		const float contrast = clean(r.cur[kContrast], 0, 8, 1), pivot = clean(r.cur[kPivot], -2, 2, 0.5f);
		float tint[4], fade[4];
		for (int i = 0; i < 3; i++)
		{
			tint[i] = clean(r.cur[kTint + i], 0, 1, 1);
			fade[i] = clean(r.cur[kFade + i], 0, 1, 0);
		}
		tint[3] = clean(r.cur[kTint + 3], 0, 1, 0);
		fade[3] = clean(r.cur[kFade + 3], 0, 1, 0);

		if (!s_logged_start)
		{
			s_logged_start = true;
			shared::common::log("ScreenEffects", std::format("following the game: saturation {:.3f} brightness {:.3f} "
				"contrast {:.3f} around {:.3f}, tint {:.3f} {:.3f} {:.3f} x{:.3f}, bloom {:.3f}/{:.3f} radius {:.2f} "
				"(game look to the grade: {}, glow: {})", sat, bright, contrast, pivot, tint[0], tint[1], tint[2], tint[3],
				r.cur[kBloomInterior], r.cur[kBloomExterior], r.cur[kHdrBlurRadius], cfg.game_look ? "on" : "off",
				cfg.glow ? "on" : "off"), shared::common::LOG_TYPE::LOG_TYPE_STATUS, true);
		}
		log_forms(r);

		// The slow part.
		const uint64_t now = GetTickCount64();
		const float dt = s_last_ms ? static_cast<float>(now - s_last_ms) * 0.001f : 0.0f;
		s_last_ms = now;
		const uint32_t cut = linked ? nvse_link::facts().cut_serial : 0;
		const bool snap = !s_look.valid || dt > 1.0f || cut != s_cut_serial;
		s_cut_serial = cut;
		if (r.playing > 0)
		{
			if (!s_playing_since) s_playing_since = now;
			s_last_playing = now;
		}
		else if (s_playing_since && now - s_last_playing > kGraceMs)
		{
			s_playing_since = 0;
		}
		const float now_cin[4] = { sat, bright, contrast, pivot };
		float follow = 0.0f;   // 0 holds, 1 takes the blend
		if (snap && (!s_playing_since || !s_look.valid)) follow = 1.0f;
		else if (!s_playing_since) follow = 1.0f - std::exp(-dt / kFollowS);
		else if (now - s_playing_since > kMaxHoldMs) follow = 1.0f - std::exp(-dt / kSlowFollowS);
		if (follow > 0.0f)
		{
			for (int i = 0; i < 4; i++)
			{
				s_look.cin[i] += (now_cin[i] - s_look.cin[i]) * follow;
				s_look.tint[i] += (tint[i] - s_look.tint[i]) * follow;
			}
		}
		s_look.valid = true;

		// The slow part to the grade, scaled toward neutral.
		if (cfg.game_look)
		{
			const float k = cfg.game_look_strength;
			s_grade_sat.pushf("%.3f", 1.0f + (s_look.cin[0] - 1.0f) * k);
			s_grade_bright.pushf("%.3f", 1.0f + (s_look.cin[1] - 1.0f) * k);
			s_grade_contrast.pushf("%.3f", 1.0f + (s_look.cin[2] - 1.0f) * k);
			s_grade_tint.pushf("%.3f %.3f %.3f %.3f", s_look.tint[0], s_look.tint[1], s_look.tint[2], s_look.tint[3] * k);
		}

		// What the modifiers add, to the effect.
		auto ratio = [](float v, float base) { return base > 0.01f ? clean(v / base, 0, 8, 1) : 1.0f; };
		s_cinematic.pushf("%.3f %.3f %.3f %.3f", ratio(sat, s_look.cin[0]), ratio(bright, s_look.cin[1]),
			ratio(contrast, s_look.cin[2]), pivot);
		// A tint of the look's colour adds only its extra amount; a tint of
		// another colour (a scope's green over a weather's amber) is applied
		// whole.
		const bool same_colour = std::fabs(tint[0] - s_look.tint[0]) < 0.02f &&
			std::fabs(tint[1] - s_look.tint[1]) < 0.02f && std::fabs(tint[2] - s_look.tint[2]) < 0.02f;
		const float tint_amount = same_colour ? (std::max)(tint[3] - s_look.tint[3], 0.0f) : tint[3];
		s_tint.pushf("%.3f %.3f %.3f %.3f", tint[0], tint[1], tint[2], tint_amount);
		s_fade.pushf("%.3f %.3f %.3f %.3f", fade[0], fade[1], fade[2], fade[3]);
		s_blur.pushf("%.3f", clean(r.blur, 0, 16, 0));
		s_double.pushf("%.4f %.3f", clean(r.dbl, 0, 1, 0), clean(r.hit_blur * r.hit_blur_scale, 0, 1, 0));
		s_radial.pushf("%.3f %.3f %.3f %.3f", clean(r.radial[0], 0, 64, 0), clean(r.radial[1], 0, 64, 0),
			clean(r.radial[2], 0, 64, 0), clean(r.radial[3], 0, 64, 0));
		s_radial_centre.pushf("%.3f %.3f %.3f", clean(r.radial[4], -8, 8, 0), clean(r.centre[0], -8, 8, 0.5f),
			clean(r.centre[1], -8, 8, 0.5f));
		const float glow = cfg.glow
			? clean(r.cur[r.interior ? kBloomInterior : kBloomExterior], 0, 4, 0) * cfg.glow_strength
			: 0.0f;
		s_bloom.pushf("%.3f %.2f", glow, clean(r.cur[kHdrBlurRadius], 0.5f, 16, 4));

		if (cfg.log_values && r.playing && now - s_last_value_line >= 100 && s_value_lines < 3000)
		{
			s_last_value_line = now;
			s_value_lines++;
			// LogValues is opt-in and spaced by this function, so the repeat
			// limit must not cut it after a few lines.
			shared::common::log_event("ScreenEffects", std::format("t={} sat={:.3f} bright={:.3f} contrast={:.3f} pivot={:.3f} "
				"tint={:.3f} {:.3f} {:.3f} x{:.3f} fade={:.3f} {:.3f} {:.3f} x{:.3f} blur={:.3f} double={:.4f} hit={:.3f}x{:.3f} "
				"radial={:.3f} {:.3f} {:.3f} {:.3f} {:.3f} at {:.3f} {:.3f} | look sat={:.3f} bright={:.3f} contrast={:.3f} "
				"tint x{:.3f}", now, sat, bright, contrast, pivot, tint[0], tint[1], tint[2], tint[3], fade[0], fade[1],
				fade[2], fade[3], r.blur, r.dbl, r.hit_blur, r.hit_blur_scale, r.radial[0], r.radial[1], r.radial[2],
				r.radial[3], r.radial[4], r.centre[0], r.centre[1], s_look.cin[0], s_look.cin[1], s_look.cin[2],
				s_look.tint[3]), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
		}
	}
}
