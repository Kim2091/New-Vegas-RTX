#include "std_include.hpp"
#include "host_settings.hpp"

#include "remix/remix_c.h"
#include "shared/common/config.hpp"
#include "shared/common/remix_api.hpp"
#include "shared/common/ffp_state.hpp"
#include "comp/game/game.hpp"
#include "comp/game/api_submit.hpp"
#include "comp/game/stable_origin.hpp"
#include "comp/game/tex_pack.hpp"
#include "comp/game/light_tuning.hpp"
#include "comp/game/vats.hpp"
#include "comp/game/scopes.hpp"
#include "comp/game/game_ini.hpp"
#include "comp/game/scene_statics.hpp"
#include "comp/game/session_report.hpp"

namespace comp::host_settings
{
	namespace
	{
		// Info: a read-only line of text, registered as a one-label ENUM the
		// menu draws disabled, and registered again when the text changes.
		enum class Kind : uint8_t { Bool, Int, Float, Enum, Action, Info };

		// When a change takes effect.
		//   Live:    the value is read where it is used (every draw / frame),
		//            or a hook switches the feature over between frames.
		//   Rebuild: read when an API mesh / material is built: new ones at
		//            once, built ones after "Rebuild API meshes and textures".
		//   Restart: read once at startup; the menu only writes the ini.
		enum class Apply : uint8_t { Live, Rebuild, Restart };

		struct Setting;
		// Replaces the plain field write for a setting that has to switch a
		// feature over (teardown / bring-up); it writes the field itself.
		using Hook = void (*)(IDirect3DDevice9* dev, Setting& s, double v);

		struct Setting
		{
			const char* ui;             // menu section
			const char* sec;            // ini section; null for actions
			const char* key;
			const char* label;
			const char* tip;
			Kind  kind;
			Apply apply;
			void* field;                // bool* / int* / float*; null for actions
			double def, lo, hi, step;
			const char* const* enum_labels;
			uint32_t enum_count;
			Hook hook;
			bool user_menu = false;     // also in the user menu (REMIXAPI_HOST_SETTING_FLAG_USER_MENU)

			remixapi_HostSettingHandle handle = 0;
			double last = 0.0;          // value last applied (or registered)
		};

		constexpr UINT kWarmupFrames = 120;   // let the bridge finish its handshake
		constexpr UINT kPollFrames = 10;
		constexpr const char* kActionRebuild = "FNV.Action.RebuildApi";
		constexpr const char* kActionSaveReport = "FNV.Action.SaveReport";
		constexpr const char* kActionShowReport = "FNV.Action.ShowReport";
		constexpr const char* kInfoSavedReport = "FNV.Info.SavedReport";
		constexpr const char* kActionScopeSave = "FNV.Action.ScopeSave";
		constexpr const char* kActionScopeReload = "FNV.Action.ScopeReload";
		constexpr const char* kActionScopeUseFit = "FNV.Action.ScopeUseFit";
		constexpr const char* kActionScopeLogFit = "FNV.Action.ScopeLogFit";
		constexpr const char* kInfoScope = "FNV.Info.Scope";
		constexpr const char* kScopeNode = "FNV.Scope.Node";
		// Frames between two looks at the saved report's text.
		constexpr UINT kInfoFrames = 30;

		std::vector<Setting> s_settings;
		std::vector<remixapi_HostSettingHandle> s_handles;   // parallel to s_settings
		std::vector<double> s_values;
		bool s_started = false;
		bool s_ready = false;
		UINT s_frames = 0;
		uint64_t s_generation = 0;
		UINT s_info_frames = 0;

		// The Saved report line's text and its one label.
		std::string s_saved_text = "none yet";
		const char* s_saved_labels[1] = { "none yet" };
		uint32_t s_saved_generation = 0;

		// The scope editor's status line and its one label.
		std::string s_scope_text = "no scoped weapon equipped";
		const char* s_scope_labels[1] = { "no scoped weapon equipped" };
		uint32_t s_scope_generation = 0;
		// The scope editor's "Show the lens in the world" (no ini key, off at start).
		bool s_scope_overlay = false;

		PFN_remixapi_RegisterHostSetting       s_register = nullptr;
		PFN_remixapi_GetHostSettingsGeneration s_get_generation = nullptr;
		PFN_remixapi_GetHostSettingValue       s_get = nullptr;
		PFN_remixapi_SetHostSettingValue       s_set = nullptr;
		PFN_remixapi_ClearHostSettings         s_clear = nullptr;
		PFN_remixapi_PollHostSettings          s_poll = nullptr;   // bridge only; optional

		const char* const kLightRangeModes[] = { "Light radius", "Attenuation reaches 1/255", "Unbounded" };
		const char* const kReticles[] = { "None", "Crosshair", "Duplex", "Dot", "Circle-dot", "Mil-dot", "German",
			"Drop", "Stadia", "Frame", "Grid", "Dial" };
		const char* const kLensKinds[] = { "Telescopic", "Reflex" };
		const char* const kApertures[] = { "Circle", "Rectangle", "Binocular" };
		const char* const kVisionModes[] = { "The weapon's own", "None", "Night", "Thermal" };
		const char* const kMarkings[] = { "None", "Labels", "Rangefinder", "Labels and rangefinder" };
		const char* const kReticlePlanes[] = { "Second focal plane", "First focal plane" };
		const char* const kAimModes[] = { "Realistic (shots follow the scope)", "View (the lens follows the aim)" };
		const char* const kMenuBgRedirectModes[] = {
			"In place only", "In place, else backbuffer", "Always backbuffer" };
		const char* const kLodRules[] = {
			"In view and not drawn (view)", "Engine swap / unload (engine)" };
		const char* const kSceneBlendModes[] = {
			"None (draw capture)", "Blended cutouts (blend + alpha test)", "All plain alpha blending" };

		void add(const char* ui, const char* sec, const char* key, const char* label, Kind kind, Apply apply,
			void* field, double def, double lo, double hi, double step, const char* tip, Hook hook = nullptr,
			const char* const* labels = nullptr, uint32_t count = 0)
		{
			s_settings.push_back({ ui, sec, key, label, tip, kind, apply, field, def, lo, hi, step, labels, count, hook });
		}

		void add_bool(const char* ui, const char* sec, const char* key, const char* label, Apply apply,
			bool* field, bool def, const char* tip, Hook hook = nullptr)
		{
			add(ui, sec, key, label, Kind::Bool, apply, field, def ? 1.0 : 0.0, 0.0, 1.0, 0.0, tip, hook);
		}

		void add_int(const char* ui, const char* sec, const char* key, const char* label, Apply apply,
			int* field, int def, int lo, int hi, double step, const char* tip, Hook hook = nullptr)
		{
			add(ui, sec, key, label, Kind::Int, apply, field, def, lo, hi, step, tip, hook);
		}

		void add_float(const char* ui, const char* sec, const char* key, const char* label, Apply apply,
			float* field, float def, float lo, float hi, double step, const char* tip, Hook hook = nullptr)
		{
			add(ui, sec, key, label, Kind::Float, apply, field, def, lo, hi, step, tip, hook);
		}

		void add_enum(const char* ui, const char* sec, const char* key, const char* label, Apply apply,
			int* field, int def, const char* const* labels, uint32_t count, const char* tip, Hook hook = nullptr)
		{
			add(ui, sec, key, label, Kind::Enum, apply, field, def, 0.0, static_cast<double>(count - 1), 0.0, tip,
				hook, labels, count);
		}

		void add_action(const char* ui, const char* key, const char* label, const char* tip)
		{
			add(ui, nullptr, key, label, Kind::Action, Apply::Live, nullptr, 0.0, 0.0, 0.0, 0.0, tip);
		}

		// `labels`: the one label that holds the text.
		void add_info(const char* ui, const char* key, const char* label, const char* const* labels, const char* tip)
		{
			add(ui, nullptr, key, label, Kind::Info, Apply::Live, nullptr, 0.0, 0.0, 0.0, 0.0, tip, nullptr, labels, 1);
		}

		// ---- Field access ------------------------------------------------------------

		double read_field(const Setting& s)
		{
			switch (s.kind)
			{
			case Kind::Bool:  return *static_cast<bool*>(s.field) ? 1.0 : 0.0;
			case Kind::Int:
			case Kind::Enum:  return static_cast<double>(*static_cast<int*>(s.field));
			case Kind::Float: return static_cast<double>(*static_cast<float*>(s.field));
			default:          return 0.0;
			}
		}

		void write_field(const Setting& s, double v)
		{
			switch (s.kind)
			{
			case Kind::Bool:  *static_cast<bool*>(s.field) = v != 0.0; break;
			case Kind::Int:
			case Kind::Enum:  *static_cast<int*>(s.field) = static_cast<int>(std::llround(v)); break;
			case Kind::Float: *static_cast<float*>(s.field) = static_cast<float>(v); break;
			default: break;
			}
		}

		std::string format_ini(const Setting& s, double v)
		{
			switch (s.kind)
			{
			case Kind::Bool: return v != 0.0 ? "1" : "0";
			case Kind::Int:
			case Kind::Enum: return std::format("{}", static_cast<int>(std::llround(v)));
			default:
			{
				char buf[64];
				snprintf(buf, sizeof(buf), "%.6g", v);
				return buf;
			}
			}
		}

		Setting* find(const char* sec, const char* key)
		{
			for (auto& s : s_settings)
				if (s.sec && _stricmp(s.sec, sec) == 0 && _stricmp(s.key, key) == 0) return &s;
			return nullptr;
		}

		// ---- ini write-back ----------------------------------------------------------

		bool is_space(char c) { return c == ' ' || c == '\t'; }

		std::string_view trim(std::string_view v)
		{
			while (!v.empty() && is_space(v.front())) v.remove_prefix(1);
			while (!v.empty() && (is_space(v.back()) || v.back() == '\r' || v.back() == '\n')) v.remove_suffix(1);
			return v;
		}

		bool iequals(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && _strnicmp(a.data(), b.data(), a.size()) == 0;
		}

		// Sets [section] key=value in the ini text and leaves every other byte
		// as it was. Like GetPrivateProfileString, the first matching key of the
		// section wins. A key the section doesn't have yet goes right after the
		// section's last key line (not after the comment banner of the section
		// that follows); a missing section is appended at the end.
		void ini_set(std::string& text, const char* section, const char* key, const std::string& value)
		{
			const char* eol = (text.empty() || text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
			bool in_section = false;     // inside any [section] block
			bool in_first = false;       // inside the first one (where a new key goes)
			bool seen_section = false;
			size_t insert_at = 0;        // just past the first block's header or last key line

			size_t pos = 0;
			while (pos < text.size())
			{
				const size_t end = text.find('\n', pos);
				const size_t next = end == std::string::npos ? text.size() : end + 1;
				const size_t content_end = end == std::string::npos ? text.size()
					: (end > pos && text[end - 1] == '\r' ? end - 1 : end);
				const std::string_view line(text.data() + pos, content_end - pos);
				const std::string_view t = trim(line);

				if (!t.empty() && t.front() == '[')
				{
					const size_t close = t.find(']');
					const std::string_view name = trim(t.substr(1, close == std::string_view::npos ? t.size() - 1 : close - 1));
					in_section = iequals(name, section);
					in_first = in_section && !seen_section;
					if (in_first)
					{
						seen_section = true;
						insert_at = next;
					}
				}
				else if (in_section && !t.empty() && t.front() != ';' && t.front() != '#')
				{
					const size_t eq = line.find('=');
					if (eq != std::string_view::npos)
					{
						if (iequals(trim(line.substr(0, eq)), key))
						{
							text.replace(pos + eq + 1, content_end - (pos + eq + 1), value);
							return;
						}
						if (in_first) insert_at = next;
					}
				}
				pos = next;
			}

			const std::string entry = std::string(key) + "=" + value + eol;
			if (seen_section)
			{
				// A header or key line on the last line without its own newline.
				if (insert_at >= text.size() && !text.empty() && text.back() != '\n')
				{
					text += eol;
					insert_at = text.size();
				}
				text.insert((std::min)(insert_at, text.size()), entry);
				return;
			}
			if (!text.empty() && text.back() != '\n') text += eol;
			text += std::string(eol) + "[" + section + "]" + eol + entry;
		}

		void save_to_ini(const Setting& s, double v)
		{
			if (!s.sec) return;
			const std::string& path = shared::common::config::get().ini_path();
			if (path.empty()) return;

			std::string text;
			{
				std::ifstream in(path, std::ios::binary);
				if (in) text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			}
			ini_set(text, s.sec, s.key, format_ini(s, v));

			const std::string tmp = path + ".tmp";
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				out.write(text.data(), static_cast<std::streamsize>(text.size()));
				if (!out)
				{
					shared::common::log("HostSettings", std::format("could not write {}", tmp),
						shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
					return;
				}
			}
			if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			{
				shared::common::log("HostSettings", std::format("could not replace {} (error {})", path, GetLastError()),
					shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
				DeleteFileA(tmp.c_str());
			}
		}

		// A value the wrapper changed on its own (a dependent setting, a clamp):
		// menu and ini follow.
		void push_value(Setting& s, double v, bool save)
		{
			s.last = v;
			if (s.handle && s_set) s_set(s.handle, v);
			if (save) save_to_ini(s, v);
		}

		// ---- Hooks: features that switch over between frames -------------------------

		void hook_stable_origin(IDirect3DDevice9* dev, Setting&, double v)
		{
			auto& r = shared::common::config::get().remix_api;
			const bool on = v != 0.0;
			if (!on && r.retained_instances)
			{
				// Retained instances are placed relative to the origin: they go
				// first, and RetainedInstances with them (menu and ini too).
				game::api_submit::retained_switched_off();
				r.retained_instances = false;
				if (Setting* ri = find("RemixApi", "RetainedInstances")) push_value(*ri, 0.0, true);
				shared::common::log("HostSettings", "RetainedInstances switched off too: it needs StableOrigin",
					shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
			}
			game::stable_origin::set_enabled(dev, on);
		}

		void hook_retained(IDirect3DDevice9*, Setting&, double v)
		{
			auto& r = shared::common::config::get().remix_api;
			const bool on = v != 0.0;
			if (on == r.retained_instances) return;
			if (!on)
			{
				game::api_submit::retained_switched_off();
				r.retained_instances = false;
				return;
			}
			// Entries get their retained instance on their next draw.
			r.retained_instances = true;
			if (!r.stable_origin)
				shared::common::log("HostSettings", "RetainedInstances needs StableOrigin -- API draws keep DrawInstance",
					shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
		}

		// SceneGraphStatics: off destroys every scene instance, mesh and material
		// at once (their passes reach draw capture next frame); on starts with
		// the next tick.
		void hook_scene_statics(IDirect3DDevice9*, Setting&, double v)
		{
			auto& r = shared::common::config::get().remix_api;
			const bool on = v != 0.0;
			if (on == r.scene_graph_statics) return;
			r.scene_graph_statics = on;
			if (!on)
			{
				game::scene_statics::drop_all("SceneGraphStatics off");
				return;
			}
			if (!(r.retained_instances && r.stable_origin))
				shared::common::log("HostSettings", "SceneGraphStatics needs RetainedInstances and StableOrigin -- statics "
					"stay with draw capture", shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
		}

		// A scene-statics classification rule changed: every geometry is
		// classified again (instances, meshes and materials go; statics go
		// through draw capture until they are claimed again under the new rule).
		void hook_scene_reclassify(IDirect3DDevice9*, Setting& s, double v)
		{
			const double old = read_field(s);
			write_field(s, v);
			if (old != read_field(s) && shared::common::config::get().remix_api.scene_graph_statics)
				game::scene_statics::drop_all(std::format("{} changed", s.key).c_str());
		}

		void hook_scene_draw_instance(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			game::scene_statics::on_draw_instance_switched();
		}

		// Radius stays at least one grid step, as the loader keeps it.
		void hook_origin_grid(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			auto& r = shared::common::config::get().remix_api;
			if (r.stable_origin_radius < r.stable_origin_grid)
			{
				r.stable_origin_radius = r.stable_origin_grid;
				if (Setting* rs = find("RemixApi", "StableOriginRadius")) push_value(*rs, r.stable_origin_radius, true);
			}
		}

		void hook_origin_radius(IDirect3DDevice9*, Setting& s, double v)
		{
			const double grid = shared::common::config::get().remix_api.stable_origin_grid;
			const double clamped = (std::max)(v, grid);
			write_field(s, clamped);
			if (clamped != v) push_value(s, clamped, true);
		}

		void hook_ffp_enabled(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			shared::common::ffp_state::get().set_enabled(v != 0.0);
		}

		// The lens overlay's part a scope editor field moves.
		game::scopes::editor::Part scope_part(const char* key)
		{
			using game::scopes::editor::Part;
			static constexpr struct { const char* prefix; Part part; } kParts[] = {
				{ "FNV.Scope.EyepieceRadius", Part::EyepieceRadius }, { "FNV.Scope.Eyepiece", Part::Eyepiece },
				{ "FNV.Scope.Axis", Part::Axis }, { "FNV.Scope.Up", Part::Up },
				{ "FNV.Scope.ObjectiveDistance", Part::ObjectiveDistance },
				{ "FNV.Scope.ObjectiveRadius", Part::ObjectiveRadius }, { "FNV.Scope.EyeRelief", Part::EyeRelief },
				{ "FNV.Scope.Aperture", Part::EyepieceRadius }, { kScopeNode, Part::All },
				{ "FNV.Scope.ForceGeometry", Part::All }, { "FNV.Scope.Combination", Part::All },
			};
			for (const auto& p : kParts)
				if (std::strncmp(key, p.prefix, std::strlen(p.prefix)) == 0) return p.part;
			return Part::None;
		}

		// The light pass reads game.hpp's copies, taken from the ini at startup.
		// A scope editor field: the equipped weapon's lens entry follows it.
		void hook_scope_field(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			game::scopes::editor::changed();
			game::scopes::editor::overlay_touch(scope_part(s.key));
		}

		// A scope editor slider: no ini key; the entry is written by Save.
		void add_scope_float(const char* key, const char* label, float* field, float lo, float hi, double step,
			const char* tip)
		{
			add("Scope editor", nullptr, key, label, Kind::Float, Apply::Live, field, *field, lo, hi, step, tip,
				hook_scope_field);
		}

		void hook_lights(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			auto& l = shared::common::config::get().lights;
			game::lights_enabled = l.enabled;
			game::light_intensity = static_cast<float>(l.intensity_percent) / 100.0f;
			game::light_range_mode = l.range_mode;
			game::effect_light_forward = static_cast<float>(l.effect_forward);
			game::effect_light_third_person_forward = static_cast<float>(l.effect_third_person_forward);
			game::pipboy_light_intensity = static_cast<float>(l.follower_intensity_percent) / 100.0f;
		}

		// Tuning switched: the rule files are read again (a file edited in the meantime is taken).
		void hook_tuning(IDirect3DDevice9*, Setting& s, double v)
		{
			write_field(s, v);
			game::light_tuning::reload();
		}

		// ---- The table ---------------------------------------------------------------

		void build_table()
		{
			s_settings.clear();
			auto& c = shared::common::config::get();
			auto& r = c.remix_api;
			auto& f = c.ffp;
			const Apply L = Apply::Live, B = Apply::Rebuild, S = Apply::Restart;

			// ---- [RemixApi] ----
			const char* R = "RemixApi";
			add_action(R, kActionRebuild, "Rebuild API meshes and textures",
				"Destroy every Remix API mesh, material, retained instance and texture (land, far LOD, water, "
				"statics), so each is built again from the current settings as the game draws it -- including "
				"textures, through the path ImportD3D9Textures selects now. Rebuilds are throttled by "
				"MaxBuildsPerFrame; draws not rebuilt yet are not drawn meanwhile, so things may flicker for a moment.");
			add_bool(R, "RemixApi", "StableOrigin", "Stable render origin", L, &r.stable_origin, true,
				"Hand Remix a world frame anchored at the camera snapped to a StableOriginGrid grid, re-snapped "
				"once the camera is StableOriginRadius away, instead of FNV's camera-relative frame (every "
				"transform changes as the camera moves). Rasterised output is unchanged. Switching it off also "
				"switches RetainedInstances off (it needs the origin).", hook_stable_origin);
			add_float(R, "RemixApi", "StableOriginGrid", "Stable origin grid", L, &r.stable_origin_grid,
				4096.0f, 64.0f, 65536.0f, 64.0, "Origin snap step, world units. Radius stays at least this.",
				hook_origin_grid);
			add_float(R, "RemixApi", "StableOriginRadius", "Stable origin radius", L, &r.stable_origin_radius,
				8192.0f, 64.0f, 1.0e6f, 64.0,
				"The origin re-snaps once the camera is this far from it (world units, at least one grid step).",
				hook_origin_radius);
			add_bool(R, "RemixApi", "PublishWorldOrigin", "Publish world origin", L, &r.publish_world_origin, true,
				"Tell the runtime the stable origin (game values __mcrtx.world_origin.x/y/z, sent when it changes), so "
				"render position + origin = world position. Needs StableOrigin and rtx.worldOrigin.enable = True in "
				"rtx.conf: clouds and their ground shadows then stay put in the world instead of following the "
				"player, and an origin re-snap is neither motion nor a camera cut. Off sends the origin as zero once.");
			add_bool(R, "RemixApi", "FallbackCamera", "Fallback camera", L, &r.fallback_camera, true,
				"Hand Remix the game's world camera once per frame (SetupCamera, FALLBACK). Remix uses it only on a "
				"frame where no D3D9 world draw gave it a camera (the world all went through the API), which would "
				"otherwise show a flat colour and skip path tracing. Needs a bridge that forwards SetupCamera.");
			add_bool(R, "RemixApi", "RetainedInstances", "Retained instances", L, &r.retained_instances, true,
				"Register land, far LOD and water meshes once and replay them every frame; only real changes "
				"cross the bridge. Needs StableOrigin. Off destroys every retained instance: those meshes draw with "
				"DrawInstance, scene statics go to draw capture, grass and leaves draw per frame. On: entries get "
				"their instance on their next draw. Scene statics (SceneGraphStatics, which keep objects behind the "
				"camera) start only when this is on at startup: switching it on here leaves them on draw capture "
				"until the game restarts.",
				hook_retained);
			add_bool(R, "RemixApi", "RetainedReplayAtFrameStart", "Replay retained at frame start", L,
				&r.retained_replay_at_frame_start, true,
				"Issue the frame's DrawRetainedInstances at its first BeginScene, with this frame's origin, before the "
				"HUD draw that makes Remix trace the frame. The frame's updates still go out at Present. Off = at "
				"Present, after the trace (needs rtx.retained.replayAtInjection, which is one frame late).");
			add_bool(R, "RemixApi", "RetainedKeepCulled", "Keep retained when culled", L, &r.retained_keep_culled, true,
				"A retained entry the game did not draw this frame stays visible (shadows / reflections from behind "
				"the camera, no re-instancing on camera turns). Hidden when its cell leaves the loaded grid, the "
				"interior changes or the camera jumps (land, near water, statics), when its geometry dies (statics), "
				"or, for far LOD and distant water, as RetainedLodRule says. "
				"Off = hidden the first frame it is not drawn (old behaviour).");
			add_int(R, "RemixApi", "RetainedKeepCulledFrames", "Kept-culled TTL (frames)", L,
				&r.retained_keep_culled_frames, 36000, 2, 100000000, 100,
				"A visible entry kept while not drawn is destroyed after this many frames undrawn. Hidden entries "
				"keep EvictFrames.");
			add_int(R, "RemixApi", "RetainedKeepCulledCap", "Kept-culled cap (per feature)", L,
				&r.retained_keep_culled_cap, 8192, 16, 1000000, 64,
				"Above this many entries in one feature, EvictFrames applies to all of them (memory guard).");
			add_enum(R, "RemixApi", "RetainedLodRule", "LOD hide rule", L, &r.retained_lod_rule, 1, kLodRules, 2,
				"What hides a far-LOD / distant-water block the game didn't draw. Engine (default): only what the "
				"engine did to the block's NiGeometry -- destroyed, drawn again as another entry, app-culled or "
				"detached from the scene; a block culled or occluded in view stays. View: hidden once it is in "
				"view and not drawn for RetainedLodStaleFrames (the first keep-culled rule). Blocks whose "
				"NiGeometry is unknown (no dispatcher hook) always use View.");
			add_int(R, "RemixApi", "RetainedLodStaleFrames", "LOD hidden when not drawn (frames)", L,
				&r.retained_lod_stale_frames, 10, 1, 100000, 1,
				"View rule: frames in view and not drawn before a far-LOD / distant-water block hides. Off screen "
				"the last verdict is held.");
			add_bool(R, "RemixApi", "ImportD3D9Textures", "Import D3D9 textures", L, &r.import_d3d9_textures, true,
				"Hand game textures to Remix by reference (the Remix API's D3D9 texture import) instead of "
				"uploading their pixels. Affects textures built after the change only: already-built textures keep "
				"the path they used until they are evicted, or until Rebuild API meshes and textures.");
			add_int(R, "RemixApi", "TerrainWeightRes", "Terrain weight texture size", B, &r.terrain_weight_res,
				65, 5, 257, 1, "Weight / tint texture edge per land quad, in texels. 65 puts a texel on every vertex.");
			add_float(R, "RemixApi", "TerrainRoughness", "Terrain roughness", B, &r.terrain_roughness,
				0.85f, 0.0f, 1.0f, 0.005, "Land roughness (metallic 0). FNV land has no specular.");
			add_bool(R, "RemixApi", "TerrainNormalGloss", "Normal-map alpha is gloss", B, &r.terrain_normal_gloss, true,
				"Land (and statics) normal maps with real alpha get roughness = 1 - alpha (NVR convention); "
				"the rest keep TerrainRoughness. Needs rtx.fnvProtocol.normalAlphaMode = 1.");
			add_bool(R, "RemixApi", "TerrainHeightMaps", "Terrain height maps (parallax)", L, &r.terrain_height_maps, true,
				"Each land layer's texture-pack height map (_p) goes to the terrain material: parallax on the blended "
				"layers, depth rtx.fnvProtocol.heightDisplaceIn. Needs [TexturePacks] HeightMaps. Land quads rebuild "
				"when this changes and once a height map that was still loading arrives.");
			add_float(R, "RemixApi", "FarLodRoughness", "Far LOD roughness", B, &r.far_lod_roughness,
				0.9f, 0.0f, 1.0f, 0.005, "Roughness of distant land LOD blocks.");
			add_bool(R, "RemixApi", "FarLodDetail", "Far LOD normal maps and noise", L, &r.far_lod_detail, true,
				"Distant land LOD blocks get their own normal map and the game's LOD noise over the albedo, as the "
				"game's far-LOD shader does. Blocks rebuild as they are drawn again.");
			add_int(R, "RemixApi", "FarLodRebuildFrames", "Far LOD rebuild interval (frames)", L,
				&r.far_lod_rebuild_frames, 30, 0, 100000, 1,
				"A far-LOD block whose sink moved is rebuilt at most once per this many frames.");
			add_int(R, "RemixApi", "MaxBuildsPerFrame", "Max builds per frame", L, &r.max_builds_per_frame,
				16, 1, 100000, 1,
				"New API objects per frame across all features; a draw over budget is not drawn that frame (grass, "
				"leaves and unlit FX keep drawing their current copy) and waits in a fair queue, oldest first. "
				"Meshes of up to 512 vertices have their own 64 per frame.");
			add_int(R, "RemixApi", "EvictFrames", "Mesh evict frames", L, &r.evict_frames, 900, 2, 1000000, 10,
				"Frames an API mesh may go undrawn before it is destroyed.");
			add_int(R, "RemixApi", "TextureEvictFrames", "Texture evict frames", L, &r.texture_evict_frames,
				1800, 2, 1000000, 10, "Frames an unused uploaded texture is kept for reuse before it is destroyed.");
			add_int(R, "RemixApi", "StatsIntervalFrames", "Status line interval (frames)", L,
				&r.stats_interval_frames, 600, 0, 1000000, 10, "Periodic RemixApi status line. 0 = off.");

			// ---- [RemixApi] water ----
			const char* W = "RemixApi: Water";
			add_float(W, "RemixApi", "WaterIor", "Water IOR", B, &r.water_ior, 1.33f, 1.0f, 3.0f, 0.005,
				"Refractive index of the water medium.");
			add_float(W, "RemixApi", "WaterMeasurementDistance", "Water measurement distance", B,
				&r.water_measurement_distance, 256.0f, 1.0f, 1.0e6f, 1.0,
				"World units over which light reaches the transmittance colour (256 = 3.7 m), scaled by the "
				"water colours' brightness.");
			add_float(W, "RemixApi", "WaterClarity", "Water clarity", B, &r.water_clarity, 0.8f, 0.05f, 1.0f, 0.005,
				"Scales the transmittance colour: lower = murkier.");
			add_float(W, "RemixApi", "WaterTileSize", "Ripple tile size", L, &r.water_tile_size,
				1120.0f, 0.0f, 1.0e6f, 16.0,
				"Ripple normal-map tile in world units (1120 = 16 m); 0 = the water shader's TexScale. Water "
				"meshes rebuild as they are drawn.");
			add_int(W, "RemixApi", "WaterNormalRes", "Ripple normal map size", B, &r.water_normal_res,
				1024, 64, 1024, 1, "Procedural ripple normal map edge, texels (power of two, max 1024).");
			add_float(W, "RemixApi", "WaterNormalStrength", "Ripple strength", B, &r.water_normal_strength,
				1.0f, 0.0f, 8.0f, 0.01, "Slope strength of the ripple normal map.");
			add_bool(W, "RemixApi", "WaterRuntimeOptions", "Push animated-water options", L, &r.water_runtime_options,
				true, "Push rtx.translucentMaterial.animatedWater* from the values below. Off stops pushing (the "
				"runtime keeps the last values).");
			add_float(W, "RemixApi", "WaterFlowSpeed", "Flow speed", L, &r.water_flow_speed, 21.0f, 0.0f, 10000.0f,
				0.5, "Primary ripple drift, world units/s (21 ~ 0.3 m/s).");
			add_float(W, "RemixApi", "WaterDetailScale", "Swell layer scale", L, &r.water_detail_scale,
				0.31f, 1.0f / 64.0f, 64.0f, 0.005, "Second (swell) layer's UV scale relative to the first.");
			add_float(W, "RemixApi", "WaterDetailFlowSpeed", "Swell layer flow speed", L, &r.water_detail_flow_speed,
				35.0f, 0.0f, 10000.0f, 0.5, "Second layer's drift, world units/s.");
			add_float(W, "RemixApi", "WaterDetailLodBias", "Swell layer LOD bias", L, &r.water_detail_lod_bias,
				0.0f, 0.0f, 16.0f, 0.05, "Extra blur on the second layer's sample, in mips.");
			add_float(W, "RemixApi", "WaterLodNearBlend", "Distant water follows near water", L,
				&r.water_lod_near_blend, 1.0f, 0.0f, 1.0f, 0.01,
				"Blend distant water's colours toward the near water in view: 1 = one shared material, 0 = its "
				"own colours. Distant water meshes rebuild as they are drawn.");
			add_bool(W, "RemixApi", "Underwater", "Underwater look", L, &r.underwater, true,
				"Drive the runtime's underwater look from the engine: rtx.underwater.enable and surfaceHeight from "
				"the water at the camera, and the camera medium while the camera is below the surface.");

			// ---- [RemixApi] statics ----
			const char* St = "RemixApi: Statics";
			add_bool(St, "RemixApi", "StaticsDebugPlainMaterial", "Debug: plain static materials", L,
				&r.statics_debug_plain_material, false,
				"New static meshes (scene graph and draw capture) get an albedo-only material (no terrain-layer "
				"normal, height, glow, cutout or vertex colour). Tells a material problem from a placement one.");
			add_bool(St, "RemixApi", "CaptureOwnBlend", "Additive / multiply glass", L, &r.capture_own_blend, true,
				"Draw capture: a lit draw that blends additively or as a multiply with its geometry's own alpha "
				"property (glass such as Rex's brain dome or the Q-35's coils) is drawn with that blend. Off: every "
				"such pass is dropped as a raster light pass, and that glass is not drawn.");

			// ---- [RemixApi] unlit FX, particles, first person, glow tint ----
			const char* Fx = "RemixApi: FX & first person";
			add_float(Fx, "RemixApi", "UnlitEmissiveIntensity", "Unlit FX emissive intensity", L,
				&r.unlit_emissive_intensity, 1.0f, 0.0f, 100.0f, 0.05,
				"The unlit material's texture is also its glow at this intensity, tinted by MaterialColor (a tinted one "
				"needs ApiGlowTint, else no glow). 0 = lit, no glow. Additive draws get none: the runtime "
				"already makes them emissive. New materials are built as the FX draw.");
			add_bool(Fx, "RemixApi", "EmissiveTuning", "Emissive tuning (interiors)", L, &c.remix_api.emissive_tuning, true,
				"Glow maps and unlit FX in interior cells get the [Route] constants and texture gains of "
				"Data\\Config\\NewVegasRTX\\Emissive\\<plugin>.ini, tied to the light tuning's scale "
				"(docs/light-tuning.md). New materials are built as surfaces draw.", hook_tuning);
			add_bool(Fx, "RemixApi", "UnlitDebugLog", "Unlit FX: log each distinct draw", L, &r.unlit_debug_log, false,
				"One [RemixApi] 'unlit draw' line per distinct draw: shaders, texture (D3D9 hash, rtx.conf list), UV "
				"transform, vertex colour, MaterialColor, blend / test / cull state and where it went (API, or not drawn "
				"with the reason). At most 256 a session.");
			add_bool(Fx, "RemixApi", "ViewModelCamera", "First person: VIEW_MODEL camera", L, &r.view_model_camera, true,
				"First-person API draws (arms, weapon, FX) carry the VIEW_MODEL category, and the frame's zoomed projection "
				"goes to the runtime as its VIEW_MODEL camera. With rtx.viewModel.enable the runtime perspective-corrects "
				"them; without it they are traced as world geometry, as before.");
			add_bool(Fx, "RemixApi", "ApiGlowTint", "Coloured glow tints via API", L, &r.api_glow_tint, true,
				"A glow map with a coloured EmittanceColor (and the unlit FX's MaterialColor) is tinted on the API "
				"material: pushes rtx.fnvProtocol.apiGlowTint to the runtime (needs a runtime that has it). Off: coloured "
				"glow is dropped (grey tints still scale it). Materials already built keep their tint until rebuilt.");
			add_bool(Fx, "RemixApi", "EffectMembranes", "Kill effects: film and particles", L, &r.effect_membranes, true,
				"The effect shaders of a kill (plasma goo, laser and alien disintegration) are sent through the API: the "
				"glowing film over the actor, and the effect's additive particles (flames, sparks, drops). Off: no film, and "
				"those particles stay on their old route.");
			add_bool(Fx, "RemixApi", "ShaderBakeHair", "Hair albedo from the game's shader", L, &r.shader_bake_hair, true,
				"Hair, beards and brows take their colour from the game's own hair shader, run on the CPU with its "
				"lighting taken out, instead of the LayerMap blend. Baked on a background thread: the hair keeps its "
				"current look until its bake is ready, then switches. A shader the bake can't separate from its lighting "
				"is logged ([HairBake]) and keeps the LayerMap blend. Hair textures loaded while this is on keep a CPU "
				"copy for the bake.");

			// ---- [RemixApi] scene graph ----
			const char* Sg = "RemixApi: Scene graph";
			add_int(Sg, "RemixApi", "SceneWalkBudgetUs", "Scene seed budget (us / frame)", L, &r.scene_walk_budget_us,
				400, 50, 100000, 50, "Time the seed pass may take per frame, in microseconds: members of the loaded "
				"scene graph (from the engine monitor's reference walks) recorded from their packed buffers and "
				"properties, so they are traced before the engine ever draws them.");
			add_bool(Sg, "RemixApi", "SceneGraphStatics", "Statics from the scene graph", L, &r.scene_graph_statics, true,
				"Rigid statics are discovered when the engine renders them (the render-pass dispatcher): "
				"the first base pass gives the material, the geometry's packed vertex / index buffer the mesh (shared "
				"by clones), and each NiGeometry becomes one retained instance that stays in the ray-traced scene while "
				"culled. From the next frame its render passes are skipped in the engine. Lifetime follows the engine "
				"(~NiGeometry, the cell leaving the loaded grid); hides come from app-cull / detach / disabled "
				"references; movers send a transform only when they move. Skinned, effect-blended, water and land "
				"geometry keep their own routes (alpha-blended statics: see the alpha-blended setting below); what it "
				"does not take goes through draw capture (one DrawInstance per draw). Needs RetainedInstances and "
				"StableOrigin. Off destroys every scene instance: statics go through draw capture from the next frame.",
				hook_scene_statics);
			add_int(Sg, "RemixApi", "SceneUploadKiBPerFrame", "Scene mesh upload (KiB / frame)", L,
				&r.scene_upload_kib_per_frame, 4096, 64, 1024 * 1024, 64,
				"Vertex + index bytes of new scene meshes per frame (at least one mesh always goes).");
			add_enum(Sg, "RemixApi", "SceneClaimAlphaBlend", "Scene statics: alpha-blended geometry", L,
				&r.scene_claim_alpha_blend, 2, kSceneBlendModes, 3,
				"Alpha-blended statics (NiAlphaProperty blend bit) taken as retained instances with the draw's own alpha "
				"state (test + blend on the instance). Blended cutouts: blend AND alpha test (foliage cards, fences, "
				"grates, decal edges). All: also blend without a test (glass, plain decals). Only plain alpha blending "
				"(SrcAlpha / InvSrcAlpha); additive and other effect blends go through draw capture. "
				"A change re-classifies every static.", hook_scene_reclassify);
			add_bool(Sg, "RemixApi", "SceneDecalCategory", "Decals -> decal category (every path)", L,
				&r.scene_decal_category, true,
				"Scene statics, draw capture and unlit FX: a draw whose shader property has a decal flag (decal, "
				"dynamic decal, alpha decal; the NVSE plugin sets it on the overlays its rules name) gets the "
				"runtime's DECAL_STATIC category (DECAL_DYNAMIC for the dynamic-decal flag or a moving draw), so "
				"Remix blends it onto the surface under it instead of tracing it as a surface of its own. [Decal] "
				"log lines say which rule tagged what. A change re-classifies every static.",
				hook_scene_reclassify);
			add_bool(Sg, "RemixApi", "SceneGlowGreyTint", "Scene statics: grey glow tints", L,
				&r.scene_glow_grey_tint, true,
				"A glow map with a grey EmittanceColor is taken: black drops the glow, grey scales the emissive "
				"intensity. Coloured tints ride on the material's emissive constant (ApiGlowTint). A change "
				"re-classifies every static.", hook_scene_reclassify);
			add_bool(Sg, "RemixApi", "SceneLandShapeStatics", "Scene statics: land-shaped placed objects", L,
				&r.scene_land_shape_statics, true,
				"A colour + two-texcoord draw (the land shape) whose geometry hangs under a placed reference and whose "
				"pixel shader is not a land shader is taken as a static instead of refused as terrain. A change "
				"re-classifies every static.", hook_scene_reclassify);
			add_bool(Sg, "RemixApi", "SceneStreamedRelaxed", "Scene statics: fill-once buffers (relaxed streamed rule)", L,
				&r.scene_streamed_relaxed, true,
				"A static whose vertex / index buffer was locked with DISCARD / NOOVERWRITE is still taken when the buffer "
				"is not DYNAMIC (D3D9 ignores both flags on any other buffer), was not written again within 300 frames, "
				"and has been left alone for 30 frames. A buffer written again later gives its statics to draw capture at "
				"once and they are re-examined. Off = the strict rule: any such lock refuses the buffer for its life "
				"(streamed.sticky). A change re-classifies every static.", hook_scene_reclassify);
			add_int(Sg, "RemixApi", "SceneDebugRefusalReport", "Debug: refused statics to report", L,
				&r.scene_debug_refusal_report, 5, 0, 1000, 1,
				"Once per session (and after each change), log the top N refused geometries of each refusal reason by "
				"render passes, with class, shader property, alpha flags, texture, base type and PS / VS hash "
				"([SceneStatics] refused ...). 0 = off.");
			add_bool(Sg, "RemixApi", "SceneDebugDrawInstance", "Debug: scene statics as DrawInstance", L,
				&r.scene_debug_draw_instance, false,
				"Every visible scene instance is drawn with a DrawInstance per frame (issued at the frame's first render "
				"pass) instead of its retained instance. Tells a retained-replay problem from the rest; expensive.",
				hook_scene_draw_instance);
			add_int(Sg, "RemixApi", "SceneDebugDump", "Debug: scene instances to log", L, &r.scene_debug_dump,
				0, 0, 100000, 1, "Log the first N scene instances created (geometry, reference, mesh, transform).");

			// ---- [FFP] ----
			const char* F = "FFP";
			add_bool(F, "FFP", "Enabled", "Draw routing", L, &f.enabled, true,
				"Route the game's draws: traced draws through the Remix API, the sky and the Pip-Boy through "
				"fixed function. Off = every draw passes through untouched (as during a tracer capture).",
				hook_ffp_enabled);
			add_int(F, "FFP", "AlbedoStage", "Albedo stage", L, &f.albedo_stage, 0, 0, 7, 1,
				"Texture stage holding the diffuse for plain meshes.");
			add_int(F, "FFP", "TerrainAlbedoStage", "Terrain albedo stage", L, &f.terrain_albedo_stage, 0, 0, 7, 1,
				"Diffuse stage for colour + 2-texcoord meshes. No effect on FNV terrain shaders (the PS classifier "
				"picks their diffuse).");
			add_int(F, "FFP", "BIAlbedoStage", "BLENDINDICES albedo stage", L, &f.bi_albedo_stage, 1, 0, 7, 1,
				"Diffuse stage for unskinned meshes with BLENDINDICES (atlas-tile selector decls).");
			add_bool(F, "FFP", "SkipFakeShadows", "Skip fake shadows", L, &f.skip_fake_shadows, true,
				"Drop NOLIGHTING grayscale overlay draws (baked planar shadows); Remix traces real ones.");
			add_bool(F, "FFP", "HideScreenSpaceDraws", "Hide screen-space draws from RT", L,
				&f.hide_screen_space_draws, true,
				"Tag orthographic UI / menu / Pip-Boy quads Hidden: still rasterised, but no longer captured as a "
				"traced quad at the camera's near plane (a floating dark square that shadows the Pip-Boy).");

			// ---- [TexturePacks] ----
			const char* T = "TexturePacks";
			const bool hook = game::tex_pack::hook_installed();
			add_bool(T, "TexturePacks", "HeightMaps", "Height maps (_p)", hook ? L : S, &c.texture_packs.height_maps,
				true, hook
				? "Bind a texture pack's foo_p.dds as the height map (POM; needs rtx.displacement and "
				  "rtx.fnvProtocol.heightDisplaceIn > 0). API statics built with one keep it until rebuilt."
				: "Bind a texture pack's foo_p.dds as the height map (POM). It was off at startup, so its texture "
				  "hook is not installed: switching it on needs a restart.");
			add_int(T, "TexturePacks", "MaxLoadsPerFrame", "Height maps created per frame", L,
				&c.texture_packs.max_loads_per_frame, 4, 1, 256, 1,
				"Objects whose height map is still loading draw without it meanwhile.");
			add_int(T, "TexturePacks", "MaxLoadKBPerFrame", "Height map KB per frame", L,
				&c.texture_packs.max_load_kb_per_frame, 8192, 64, 1024 * 1024, 64,
				"File bytes of height maps created per frame (at least one is always created).");
			add_int(T, "TexturePacks", "EvictFrames", "Height map evict frames", L, &c.texture_packs.evict_frames,
				3600, 60, 10000000, 10, "Frames a loaded height map may go unused before it is released.");
			add_bool(T, "TexturePacks", "LogResolves", "Log every height map found", L, &c.texture_packs.log_resolves,
				false, "Log each resolved height map path, not just the first.");
			add_int(T, "TexturePacks", "StatsIntervalFrames", "Status line interval (frames)", L,
				&c.texture_packs.stats_interval_frames, 1800, 0, 1000000, 10, "0 = off.");

			// ---- [MenuBackground] ----
			const char* M = "MenuBackground";
			add_bool(M, "MenuBackground", "LiveBackground", "Live background", L, &c.menu_bg.live_background, true,
				"Path-trace the world live behind the Pip-Boy (about one gameplay frame of work per Pip-Boy frame) "
				"instead of a frozen picture. Other menus always show a frozen picture of the last path-traced frame.");
			add_bool(M, "MenuBackground", "SkipTint", "Skip menu background tint", L, &c.menu_bg.skip_tint, true,
				"Drop the ISMENUBG sepia / darken pass behind the live Pip-Boy.");
			add_bool(M, "MenuBackground", "KeepDuringClose", "Keep during Pip-Boy close", L, &c.menu_bg.keep_during_close,
				true, "Keep the live background through the Pip-Boy's closing animation.");
			add_enum(M, "MenuBackground", "RedirectMode", "Capture redirect", L, &c.menu_bg.redirect_mode, 1,
				kMenuBgRedirectModes, 3,
				"How the capture pass reaches the path tracer: in place (backbuffer-sized targets only), or bound to "
				"the backbuffer instead.");

			// ---- [PipBoy] ----
			const char* P = "PipBoy";
			add_float(P, "PipBoy", "ScreenEmissive", "Screen emissive intensity", L, &c.pipboy.screen_emissive, 6.0f,
				0.0f, 16.0f, 0.1,
				"How brightly the Pip-Boy screen emits its contents (the interface it shows), in the runtime's "
				"emissive-intensity units, so it stays readable in sunlight or under a lamp. Above 4 needs a runtime "
				"with rtx.worldSpaceUiEmissiveIntensity. 0 = the contents are not drawn.");

			// ---- [Hair] ----
			add_float(P, "Hair", "Brightness", "Hair brightness", L, &c.hair.brightness, 1.0f, 1.0f, 4.0f, 0.05,
				"How light hair, beards and brows are, over the game's own hair colour. 1 = the textures as the shader "
				"colours them. The game's overbright lighting and hair sheen make hair lighter in game, which path "
				"tracing doesn't. Applies to hair drawn from now on.");
			s_settings.back().user_menu = true;

			// ---- [VATS] ----
			const char* V = "VATS";
			const bool vats_hook = game::vats::hook_installed();
			add_bool(V, "VATS", "Enabled", "Line-of-sight limb visibility", vats_hook ? L : S, &c.vats.enabled, true,
				vats_hook
				? "Estimate each limb's visibility for VATS hit chance with line-of-sight rays from the player. Off = "
				  "the engine's occlusion queries, which read 0% with guns under Remix."
				: "Estimate each limb's visibility for VATS hit chance with line-of-sight rays. It was off at startup, "
				  "so its hook is not installed: switching it on needs a restart.");
			add_float(V, "VATS", "SampleRadius", "Sample ring radius", L, &c.vats.sample_radius, 10.0f, 0.0f, 100.0f,
				1.0, "Radius in game units of the ring of points around a limb the rays also aim at (a head is about "
				"10 across). Whole objects use half their bounding radius.");
			add_int(V, "VATS", "SampleCount", "Rays per limb", L, &c.vats.sample_count, 7, 1, 16, 1,
				"One ray to the limb, the rest spread on the ring. Visibility is the share that is not blocked.");

			// ---- [Scopes] ----
			const bool scope_hooks = game::scopes::hooks_installed();
			add_bool("Scopes", "Scopes", "PathTraced", "Path-traced scopes", scope_hooks ? L : S,
				&c.scopes.path_traced, true,
				scope_hooks
				? "Aim scoped weapons through a path-traced lens: the gun stays raised in its ironsights pose, with "
				  "no 2D overlay and no zoom. Off = the game's own scopes. Applies at the next aim; the scope model "
				  "follows at the next equip. Needs a runtime that supports lenses."
				: "Aim scoped weapons through a path-traced lens. It was off at startup (or its hooks could not be "
				  "installed), so switching it on needs a restart.");
			s_settings.back().user_menu = true;
			add_bool("Scopes", "Scopes", "FitLens", "Place the lens from the weapon's mesh", L, &c.scopes.fit_lens, true,
				"The lens is placed from the weapon's loaded mesh, so replaced and modded meshes get a lens that sits "
				"in their scope; a lens file's geometry is used when the mesh confirms it. Off = the lens file's "
				"geometry, checked only by its Models paths. Applies at the next equip.");
			add_bool("Scopes", "Scopes", "DefaultLens", "Lens for scopes without a lens file", L, &c.scopes.default_lens,
				true,
				"A scoped weapon without a lens file gets a default telescopic lens when its scope can be fitted with "
				"confidence. Off = it keeps the game's scope. Applies at the next equip.");
			add_bool("Scopes", "Scopes", "AlignAim", "Align the eye with the scope", L, &c.scopes.align_aim, true,
				"While a weapon with a lens is aimed, the first-person view sits at the lens's eye point "
				"(EyepieceCenter minus EyeRelief along Axis), so the eye looks down the scope. Off = the weapon's "
				"own ironsights pose.");
			add_float("Scopes", "Scopes", "AlignSmoothing", "Eye follow time (s)", L, &c.scopes.align_smoothing, 0.45f,
				0.0f, 2.0f, 0.01,
				"How long the eye takes to catch up with the weapon motion at the scope's eye point, so sway and "
				"recoil move the scope against the eye (the reticle drifts, the exit pupil shifts) while it stays "
				"aligned on average. The game's own pose of the gun is followed at once. 0 = locked to the scope.");
			add_float("Scopes", "Scopes", "AlignStrength", "Eye alignment strength", L, &c.scopes.align_strength, 1.0f,
				0.0f, 1.0f, 0.01,
				"0 = the weapon's own ironsights pose, 1 = the eye at the scope's eye point; values between blend.");
			add_int("Scopes", "Scopes", "VisionKey", "Vision mode key", L, &c.scopes.vision_key, 78, 0, 254, 1,
				"Virtual-key code that switches the lens's vision mode while aiming through it (78 = N, 0 = none). "
				"It cycles the modes the lens's VisionModes allows; without it, none and the lens's own mode (night "
				"on scopes with night vision).");
			add_bool("Scopes", "Scopes", "VisionAllModes", "Night and thermal on every lens", L,
				&c.scopes.vision_all_modes, false,
				"The vision mode key cycles none, night and thermal on every lens, whatever its VisionModes.");
			add_int("Scopes", "Scopes", "GamepadVisionButtons", "Gamepad vision buttons", L,
				&c.scopes.gamepad_vision_buttons, 0x0008, 0, 0xFFFF, 1,
				"XInput button mask that switches the vision mode while aiming through a lens (8 = d-pad right; add "
				"buttons for a combo; 0 = none). D-pad up and down zoom. The game sees none of these buttons then.");
			add_bool("Scopes", "Scopes", "VariableZoomAll", "Zoom on every scope", L, &c.scopes.variable_zoom_all, true,
				"Telescopic lenses without their own zoom range zoom from half to one and a half times their default "
				"magnification with the mouse wheel or the d-pad.");
			add_bool("Scopes", "Scopes", "ForceFirstPerson", "First person when aiming a scope", L,
				&c.scopes.force_first_person, true,
				"Aiming a weapon with a lens in third person switches to first person for the aim and back after.");
			add_bool("Scopes", "Scopes", "LensAlways", "Scope lens at the hip", L, &c.scopes.lens_always, true,
				"The held scope's lens is there at the hip too (first person, no menu, Pip-Boy closed), at its "
				"magnification, so raising the gun looks through the real scope from the start. Vision modes, "
				"highlighting, the rangefinder, peripheral blur and the zoom keys still work only once aimed.");
			add_float("Scopes", "Scopes", "PeripheralBlur", "Blur around the scope", L, &c.scopes.peripheral_blur, 0.0f,
				0.0f, 1.0f, 0.01, "Blurs the view outside the lens while aiming through it (rtx.lens.peripheralBlur).");
			add_bool("Scopes", "Scopes", "Sounds", "Scope sounds", L, &c.scopes.sounds, true,
				"Zoom steps and vision mode switches play the game's own UI sounds.");
			add_bool("Scopes", "Scopes", "AimDebugLog", "Log the aim-in", L, &c.scopes.aim_debug_log, false,
				"Logs the scope's angle, the eye's alignment, the weapon motion, the magnification and the camera's "
				"move every frame for the first 2 s of each aim through a lens (for bug reports).");
			add_bool("Scopes", "Scopes", "RangefinderAll", "Rangefinder on every scope", L, &c.scopes.rangefinder_all,
				false, "Every lens shows a range readout in meters, not only those whose entry asks for one.");
			add_enum("Scopes", "Scopes", "AimMode", "Aim", L, &c.scopes.aim_mode, 0, kAimModes, 2,
				"Realistic: the image follows the swaying scope, and shots fly along the scope from the scope, so the "
				"reticle marks where they go. View: the lens looks along the view, where the game's shots go.");
			add_bool("Scopes", "Scopes", "Parallax", "Scope parallax", L, &c.scopes.parallax, true,
				"The reticle is focused at a distance (100 m on telescopic scopes unless the entry says otherwise): "
				"with the eye off the axis it shifts against nearer and farther targets.");
			add_bool("Scopes", "Scopes", "GlassEffects", "Glare and dirt on the glass", L, &c.scopes.glass_effects, true,
				"Glare and dirt on the lens glass.");
			add_float("Scopes", "Scopes", "GlareStrength", "Glare strength", L, &c.scopes.glare_strength, 0.5f, 0.0f,
				1.0f, 0.01, "The glass's glare on scopes whose entry sets none.");
			add_float("Scopes", "Scopes", "DirtStrength", "Dirt strength", L, &c.scopes.dirt_strength, 0.2f, 0.0f, 1.0f,
				0.01, "The dirt on the glass on scopes whose entry sets none.");
			add_int("Scopes", "Scopes", "BrightnessKey", "Brightness modifier key", L, &c.scopes.brightness_key, 0x10, 0,
				254, 1, "Virtual-key code held with the mouse wheel to change the night or thermal brightness instead of "
				"the zoom while a vision mode is on (16 = Shift, 0 = none).");
			add_int("Scopes", "Scopes", "GamepadBrightnessButtons", "Gamepad brightness buttons", L,
				&c.scopes.gamepad_brightness_buttons, 0x0100, 0, 0xFFFF, 1,
				"XInput buttons held with d-pad up / down to change the brightness instead of the zoom (256 = left "
				"shoulder, 0 = none).");
			{
				constexpr const char* kMarkingTip = "The color of the labels and the rangefinder on scopes whose entry "
					"gives none (all 0 = the reticle accent's color).";
				add_float("Scopes", "Scopes", "MarkingColorR", "Marking color red", L, &c.scopes.marking_color[0], 1.0f,
					0.0f, 1.0f, 0.01, kMarkingTip);
				add_float("Scopes", "Scopes", "MarkingColorG", "Marking color green", L, &c.scopes.marking_color[1], 0.0f,
					0.0f, 1.0f, 0.01, kMarkingTip);
				add_float("Scopes", "Scopes", "MarkingColorB", "Marking color blue", L, &c.scopes.marking_color[2], 0.0f,
					0.0f, 1.0f, 0.01, kMarkingTip);
				add_float("Scopes", "Scopes", "MarkingRadiance", "Marking radiance", L, &c.scopes.marking_radiance, 2.0f,
					0.0f, 100.0f, 0.1, "Their radiance with that color: 0 = the accent's lit or ink look, above 0 lit.");
			}
			add_float("Scopes", "Scopes", "AimSensitivity", "Mouse look through a lens", L, &c.scopes.aim_sensitivity,
				1.0f, 0.05f, 4.0f, 0.01, "Multiplies the mouse look while aiming through a path-traced lens (in play, no "
				"menu, Pip-Boy closed). 1 = unchanged. Hip fire, ironsights and the game's own scopes are not affected.");
			add_bool("Scopes", "Scopes", "AimSensitivityByZoom", "Mouse look follows the magnification", L,
				&c.scopes.aim_sensitivity_by_zoom, false, "While aiming through a lens, the mouse look is also divided "
				"by the lens's current magnification (at 4x, a quarter), so the view turns by the same amount on screen "
				"at every zoom. The multiplier above applies on top.");

			// ---- [WeaponMotion] ----
			{
				const char* Wm = "Weapon motion";
				add_bool(Wm, "WeaponMotion", "Enabled", "Weapon motion", L, &c.weapon_motion.enabled, true,
					"While aiming in first person the gun has its own small motion: breathing sway, a lag behind turns, "
					"a walk / run bob and the recoil of each shot. The scope's lens moves with it.");
				add_bool(Wm, "WeaponMotion", "Ironsights", "Also on ironsights", L, &c.weapon_motion.ironsights, true,
					"The motion also on weapons without a scope lens.");
				add_float(Wm, "WeaponMotion", "Breathing", "Breathing sway", L, &c.weapon_motion.breathing, 1.0f, 0.0f,
					3.0f, 0.05, "A slow figure eight, larger after running, on low action points, with crippled arms "
					"or low Agility. 1 = the default (a few tenths of a degree), 0 = none.");
				add_float(Wm, "WeaponMotion", "Inertia", "Turn inertia", L, &c.weapon_motion.inertia, 1.0f, 0.0f, 3.0f,
					0.05, "The gun lags turns and settles. 0 = none.");
				add_float(Wm, "WeaponMotion", "Bob", "Movement bob", L, &c.weapon_motion.bob, 1.0f, 0.0f, 3.0f, 0.05,
					"The walk / run bob while aiming. 0 = none.");
				add_float(Wm, "WeaponMotion", "Recoil", "Recoil kick", L, &c.weapon_motion.recoil, 1.0f, 0.0f, 3.0f, 0.05,
					"Each shot kicks the gun up and back, more for harder-hitting weapons. 0 = none.");
			}

			// ---- Scope editor (no ini keys: Save writes the weapon's lens file) ----
			{
				const char* E = "Scope editor";
				auto& sf = game::scopes::editor::fields();
				constexpr const char* kSpace = "In the first-person weapon node's space: +X toward the muzzle, +Y up, "
					"game units.";
				constexpr const char* kAxis = "The optical axis, from the eye toward the objective.";
				constexpr const char* kUp = "The reticle's up direction.";
				add_info(E, kInfoScope, "Editing", s_scope_labels,
					"The equipped scoped weapon, its installed mods and the section of its lens file the values go to.");
				add(E, nullptr, "FNV.Scope.Overlay", "Show the lens in the world", Kind::Bool, Apply::Live,
					&s_scope_overlay, 0.0, 0.0, 1.0, 0.0,
					"While this menu is open, draws the lens over the game: the eyepiece and its radius (cyan), the "
					"axis (yellow), the reticle's up (green), the objective and its radius (magenta) and the eye point "
					"(orange). The part a field moves lights up while it changes. Needs a lens up: aimed, or at the "
					"hip with [Scopes] LensAlways. Not saved; off at start.");
				add_scope_float("FNV.Scope.EyepieceX", "Eyepiece X", &sf.eyepiece[0], -60.0f, 60.0f, 0.01, kSpace);
				add_scope_float("FNV.Scope.EyepieceY", "Eyepiece Y", &sf.eyepiece[1], -60.0f, 60.0f, 0.01, kSpace);
				add_scope_float("FNV.Scope.EyepieceZ", "Eyepiece Z", &sf.eyepiece[2], -60.0f, 60.0f, 0.01, kSpace);
				add_scope_float("FNV.Scope.AxisX", "Axis X", &sf.axis[0], -1.0f, 1.0f, 0.01, kAxis);
				add_scope_float("FNV.Scope.AxisY", "Axis Y", &sf.axis[1], -1.0f, 1.0f, 0.01, kAxis);
				add_scope_float("FNV.Scope.AxisZ", "Axis Z", &sf.axis[2], -1.0f, 1.0f, 0.01, kAxis);
				add_scope_float("FNV.Scope.UpX", "Up X", &sf.up[0], -1.0f, 1.0f, 0.01, kUp);
				add_scope_float("FNV.Scope.UpY", "Up Y", &sf.up[1], -1.0f, 1.0f, 0.01, kUp);
				add_scope_float("FNV.Scope.UpZ", "Up Z", &sf.up[2], -1.0f, 1.0f, 0.01, kUp);
				add_scope_float("FNV.Scope.EyepieceRadius", "Eyepiece radius", &sf.eyepiece_radius, 0.0f, 10.0f, 0.01,
					"Game units.");
				add_scope_float("FNV.Scope.ObjectiveDistance", "Objective distance", &sf.objective_distance, 0.0f, 80.0f,
					0.1, "From the eyepiece along the axis, game units.");
				add_scope_float("FNV.Scope.ObjectiveRadius", "Objective radius", &sf.objective_radius, 0.0f, 10.0f, 0.01,
					"Game units.");
				add_scope_float("FNV.Scope.EyeRelief", "Eye relief", &sf.eye_relief, 0.0f, 30.0f, 0.05,
					"The eye's distance behind the eyepiece, game units (8 cm is about 5.6).");
				add_scope_float("FNV.Scope.Magnification", "Magnification", &sf.magnification, 0.0f, 40.0f, 0.1,
					"0 = the game's own zoom for the weapon.");
				add_scope_float("FNV.Scope.FieldStop", "Field stop (degrees)", &sf.field_stop, 1.0f, 90.0f, 0.5,
					"The field of view seen through the scope.");
				add(E, nullptr, "FNV.Scope.Reticle", "Reticle", Kind::Enum, Apply::Live, &sf.reticle, sf.reticle, 0.0,
					11.0, 0.0, "The reticle drawn in the scope (dot and circle-dot suit reflex sights).", hook_scope_field,
					kReticles, 12);
				add_scope_float("FNV.Scope.ReticleR", "Reticle red", &sf.reticle_color[0], 0.0f, 1.0f, 0.01, nullptr);
				add_scope_float("FNV.Scope.ReticleG", "Reticle green", &sf.reticle_color[1], 0.0f, 1.0f, 0.01, nullptr);
				add_scope_float("FNV.Scope.ReticleB", "Reticle blue", &sf.reticle_color[2], 0.0f, 1.0f, 0.01, nullptr);
				add_scope_float("FNV.Scope.ReticleRadiance", "Reticle radiance", &sf.reticle_radiance, 0.0f, 100.0f, 0.1,
					"0 = a dark reticle; above 0 it glows.");
				add_scope_float("FNV.Scope.ReticleLineWidth", "Reticle line width", &sf.reticle_line_width, 0.0f, 0.05f,
					0.0005, "Half-width as a fraction of the field stop radius.");
				add_scope_float("FNV.Scope.TintR", "Glass tint red", &sf.tint[0], 0.0f, 1.0f, 0.01, nullptr);
				add_scope_float("FNV.Scope.TintG", "Glass tint green", &sf.tint[1], 0.0f, 1.0f, 0.01, nullptr);
				add_scope_float("FNV.Scope.TintB", "Glass tint blue", &sf.tint[2], 0.0f, 1.0f, 0.01, nullptr);
				add(E, nullptr, "FNV.Scope.Kind", "Kind", Kind::Enum, Apply::Live, &sf.kind, sf.kind, 0.0, 1.0, 0.0,
					"Telescopic: a magnified image with an exit pupil. Reflex: a window with the reticle at infinity "
					"(holographic and red-dot sights).", hook_scope_field, kLensKinds, 2);
				add(E, nullptr, "FNV.Scope.Aperture", "Aperture", Kind::Enum, Apply::Live, &sf.aperture, sf.aperture,
					0.0, 2.0, 0.0, "The window's shape: a circle of the eyepiece radius, a rectangle that many units "
					"high, or two such circles side by side (binocular).", hook_scope_field, kApertures, 3);
				add_scope_float("FNV.Scope.ApertureAspect", "Aperture aspect", &sf.aperture_aspect, 0.1f, 10.0f, 0.01,
					"A rectangle's width over its height; for the binocular aperture, each circle's center from the "
					"axis in radii.");
				add(E, nullptr, "FNV.Scope.VisionMode", "Vision mode", Kind::Enum, Apply::Live, &sf.vision_mode,
					sf.vision_mode, 0.0, 3.0, 0.0, "The lens's vision mode. The weapon's own: night on scopes with night "
					"vision, else none.", hook_scope_field, kVisionModes, 4);
				add(E, nullptr, "FNV.Scope.VisionAllowNone", "Vision key: none", Kind::Bool, Apply::Live,
					&sf.vision_allowed[0], sf.vision_allowed[0] ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"The vision key cycles to no vision mode (VisionModes). With no mode allowed: none and the "
					"weapon's own mode.", hook_scope_field);
				add(E, nullptr, "FNV.Scope.VisionAllowNight", "Vision key: night", Kind::Bool, Apply::Live,
					&sf.vision_allowed[1], sf.vision_allowed[1] ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"The vision key cycles to night vision (VisionModes).", hook_scope_field);
				add(E, nullptr, "FNV.Scope.VisionAllowThermal", "Vision key: thermal", Kind::Bool, Apply::Live,
					&sf.vision_allowed[2], sf.vision_allowed[2] ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"The vision key cycles to thermal vision (VisionModes).", hook_scope_field);
				add(E, nullptr, "FNV.Scope.HighlightHostiles", "Highlight hostiles", Kind::Bool, Apply::Live,
					&sf.highlight_hostiles, sf.highlight_hostiles ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"Outline hostile actors in the lens.", hook_scope_field);
				add_scope_float("FNV.Scope.MinMagnification", "Zoom: minimum", &sf.min_magnification, 0.0f, 40.0f, 0.1,
					"The mouse wheel's zoom range. 0 = from the default magnification.");
				add_scope_float("FNV.Scope.MaxMagnification", "Zoom: maximum", &sf.max_magnification, 0.0f, 40.0f, 0.1,
					"The mouse wheel's zoom range. 0 = the default range (VariableZoomAll) or fixed.");
				constexpr const char* kAccent = "The second reticle color: mil-dots and center dots.";
				add_scope_float("FNV.Scope.AccentR", "Reticle accent red", &sf.reticle_accent_color[0], 0.0f, 1.0f, 0.01,
					kAccent);
				add_scope_float("FNV.Scope.AccentG", "Reticle accent green", &sf.reticle_accent_color[1], 0.0f, 1.0f,
					0.01, kAccent);
				add_scope_float("FNV.Scope.AccentB", "Reticle accent blue", &sf.reticle_accent_color[2], 0.0f, 1.0f,
					0.01, kAccent);
				add_scope_float("FNV.Scope.AccentRadiance", "Reticle accent radiance", &sf.reticle_accent_radiance, 0.0f,
					100.0f, 0.1, "0 = unlit ink; above 0 the accent glows.");
				constexpr const char* kGlow = "A glow ring at the field stop.";
				add_scope_float("FNV.Scope.GlowR", "Edge glow red", &sf.edge_glow_color[0], 0.0f, 1.0f, 0.01, kGlow);
				add_scope_float("FNV.Scope.GlowG", "Edge glow green", &sf.edge_glow_color[1], 0.0f, 1.0f, 0.01, kGlow);
				add_scope_float("FNV.Scope.GlowB", "Edge glow blue", &sf.edge_glow_color[2], 0.0f, 1.0f, 0.01, kGlow);
				add_scope_float("FNV.Scope.GlowStrength", "Edge glow strength", &sf.edge_glow_strength, 0.0f, 20.0f, 0.05,
					"0 = no ring.");
				add_scope_float("FNV.Scope.EdgeShade", "Edge shading", &sf.edge_shade, 0.0f, 1.0f, 0.01,
					"Darkening toward the field stop.");
				constexpr const char* kEdgeTint = "A colored vignette toward the field stop; all 0 = none.";
				add_scope_float("FNV.Scope.EdgeTintR", "Edge tint red", &sf.edge_tint[0], 0.0f, 1.0f, 0.01, kEdgeTint);
				add_scope_float("FNV.Scope.EdgeTintG", "Edge tint green", &sf.edge_tint[1], 0.0f, 1.0f, 0.01, kEdgeTint);
				add_scope_float("FNV.Scope.EdgeTintB", "Edge tint blue", &sf.edge_tint[2], 0.0f, 1.0f, 0.01, kEdgeTint);
				constexpr const char* kNight = "The night-vision phosphor color; all 0 = the runtime's.";
				add_scope_float("FNV.Scope.NightR", "Night tint red", &sf.night_tint[0], 0.0f, 1.0f, 0.01, kNight);
				add_scope_float("FNV.Scope.NightG", "Night tint green", &sf.night_tint[1], 0.0f, 1.0f, 0.01, kNight);
				add_scope_float("FNV.Scope.NightB", "Night tint blue", &sf.night_tint[2], 0.0f, 1.0f, 0.01, kNight);
				add_scope_float("FNV.Scope.NightGain", "Night gain", &sf.night_gain, 0.0f, 20.0f, 0.05,
					"A multiplier on the night-vision gain; 0 = 1.");
				add(E, nullptr, "FNV.Scope.Markings", "Markings", Kind::Enum, Apply::Live, &sf.markings, sf.markings,
					0.0, 3.0, 0.0, "The reticle style's labels (scale numbers), and a range readout in meters.",
					hook_scope_field, kMarkings, 4);
				add(E, nullptr, "FNV.Scope.ReticlePlane", "Reticle plane", Kind::Enum, Apply::Live, &sf.reticle_plane,
					sf.reticle_plane, 0.0, 1.0, 0.0, "Second focal plane: the reticle keeps its size at any zoom. First "
					"focal plane: it grows with the zoom from the default magnification.",
					hook_scope_field, kReticlePlanes, 2);
				add(E, nullptr, "FNV.Scope.MarkingColorSet", "Own marking color", Kind::Bool, Apply::Live,
					&sf.marking_color_set, sf.marking_color_set ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"On: the markings use the color below. Off: [Scopes] MarkingColor (red).", hook_scope_field);
				add_scope_float("FNV.Scope.MarkingR", "Marking red", &sf.marking_color[0], 0.0f, 1.0f, 0.01,
					"All 0 = the reticle accent's color.");
				add_scope_float("FNV.Scope.MarkingG", "Marking green", &sf.marking_color[1], 0.0f, 1.0f, 0.01,
					"All 0 = the reticle accent's color.");
				add_scope_float("FNV.Scope.MarkingB", "Marking blue", &sf.marking_color[2], 0.0f, 1.0f, 0.01,
					"All 0 = the reticle accent's color.");
				add_scope_float("FNV.Scope.MarkingRadiance", "Marking radiance", &sf.marking_radiance, 0.0f, 100.0f, 0.1,
					"0 = the accent's lit or ink look; above 0 the markings glow.");
				add_scope_float("FNV.Scope.MarkingOpacity", "Marking opacity", &sf.marking_opacity, 0.0f, 1.0f, 0.01,
					"How much the markings cover; 0 = opaque.");
				add_scope_float("FNV.Scope.ParallaxDistance", "Parallax distance (m)", &sf.parallax_m, -1.0f, 1000.0f,
					1.0, "The distance the reticle is focused at. 0 = none; -1 = the default (100 m telescopic, none "
					"reflex).");
				add_scope_float("FNV.Scope.Glare", "Glare strength", &sf.glare, -1.0f, 1.0f, 0.01,
					"Glare on the glass; -1 = [Scopes] GlareStrength.");
				add_scope_float("FNV.Scope.Dirt", "Dirt strength", &sf.dirt, -1.0f, 1.0f, 0.01,
					"Dirt on the glass; -1 = [Scopes] DirtStrength.");
				{
					uint32_t node_count = 0;
					const char* const* node_labels = game::scopes::editor::node_labels(node_count);
					add(E, nullptr, kScopeNode, "Node", Kind::Enum, Apply::Live, &sf.node, sf.node, 0.0,
						static_cast<double>(node_count - 1), 0.0, "The node of the weapon's model the values are in: "
						"its root, or a named node that moves on its own (a scope that recoils).", hook_scope_field,
						node_labels, node_count);
				}
				add(E, nullptr, "FNV.Scope.ForceGeometry", "Force this geometry", Kind::Bool, Apply::Live,
					&sf.force_geometry, sf.force_geometry ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"On: the lens always uses the geometry values here, with no check against the weapon's mesh "
					"(Fit = force). For a scope the mesh fit turns down, which would keep the game's 2D scope; the "
					"log warns when it is used. Off: Fit = file.", hook_scope_field);
				add(E, nullptr, "FNV.Scope.Combination", "Only for these weapon mods", Kind::Bool, Apply::Live,
					&sf.combination, sf.combination ? 1.0 : 0.0, 0.0, 1.0, 0.0,
					"On: the values go to the section for the installed mod combination ([Lens.<slots>]). Off: the "
					"weapon's [Lens] section, used for every combination without its own.", hook_scope_field);
				add_action(E, kActionScopeSave, "Save scope",
					"Write the weapon's lens file, Data\\Config\\NewVegasRTX\\Scopes\\<EditorID>.ini.");
				add_action(E, kActionScopeReload, "Reload scope files",
					"Read every lens file again. Unsaved changes are dropped.");
				add_action(E, kActionScopeUseFit, "Use the fitted geometry",
					"Move the geometry values onto the lens measured from the weapon's mesh and let the mesh place the "
					"lens again (Fit = auto). Save to keep it.");
				add_action(E, kActionScopeLogFit, "Log the scope fit",
					"Measure the held weapon's scope from its mesh again and write every axis looked at, with the "
					"reason each was taken or turned down, to the log.");
			}

			// ---- [StealthField] ----
			const char* SF = "Stealth field";
			add_bool(SF, "StealthField", "Enabled", "Stealth field as glass", L, &c.stealth_field.enabled, true,
				"Actors under a Stealth Boy or another Chameleon / Invisibility effect go out as glass. Off = they stay solid.");
			add_float(SF, "StealthField", "Ior", "Glass IOR", L, &c.stealth_field.ior, 1.05f, 1.0f, 3.0f, 0.005,
				"Index of refraction of the glass: higher bends the background more.");

			// ---- [Lights] ----
			const char* Li = "Lights";
			add_bool(Li, "Lights", "Enabled", "Point lights", L, &c.lights.enabled, true,
				"Submit the ShadowSceneNode point lights as D3D9 lights for Remix. Off disables them at once.",
				hook_lights);
			add_int(Li, "Lights", "IntensityPercent", "Intensity %", L, &c.lights.intensity_percent, 100, 0, 10000, 1,
				"Multiplier on the lights' diffuse colour.", hook_lights);
			add_enum(Li, "Lights", "RangeMode", "Range", L, &c.lights.range_mode, 0, kLightRangeModes, 3,
				"How far each light reaches: its radius, the distance at which its attenuation reaches 1/255, or no limit. "
				"A light with no distance falloff (JIP LN NVSE's own lights) keeps its radius.", hook_lights);
			add_int(Li, "Lights", "EffectLightForward", "Pip-Boy light forward", L, &c.lights.effect_forward, 1, 0, 1000, 1,
				"Units ahead of the eye the Pip-Boy light is placed in first person (0 = where the engine puts it).", hook_lights);
			add_int(Li, "Lights", "EffectLightThirdPersonForward", "Pip-Boy light forward (3rd person)", L,
				&c.lights.effect_third_person_forward, 20, 0, 1000, 1,
				"Third person: units ahead of the engine's light position (on the player's body) along the view.", hook_lights);
			add_int(Li, "Lights", "FollowerIntensityPercent", "Pip-Boy light intensity %", L, &c.lights.follower_intensity_percent,
				100, 0, 100000, 10, "Extra multiplier on the Pip-Boy light.", hook_lights);
			add_bool(Li, "Lights", "Tuning", "Light tuning (interiors)", L, &c.lights.tuning, true,
				"Placed lights in interior cells get the gains and moved positions of Data\\Config\\NewVegasRTX\\Lights\\"
				"<plugin>.ini, which bring them to vanilla's brightness on the path tracer (docs/light-tuning.md). "
				"Switching it reads the files again.", hook_tuning);
			add_bool(Li, "Lights", "TuningCellRules", "Light tuning: cell gains", L, &c.lights.tuning_cell_rules, false,
				"With Light tuning: also the files' [Cell] gains (per-cell brightness, a prediction until checked in "
				"game), which scale that cell's emissive surfaces too.", hook_tuning);

			// ---- [SunCycle] / [MoonCycle] ----
			add_bool("SunCycle", "SunCycle", "Enabled", "Drive the sun from the game", L, &c.sun_cycle.enabled, true,
				"Push the engine's sun direction to rtx.atmosphere.sun* every frame. Off = Remix defaults.");
			add_float("SunCycle", "SunCycle", "DiscSizeScale", "Sun disc size (x the game's)", L,
				&c.sun_cycle.disc_size_scale, 1.0f, 0.0f, 10.0f, 0.05,
				"The sun disc is drawn as large as the game draws its sun (about 6 deg across at noon, 9 deg when "
				"lower) times this. 0 = Remix's own Sun Size (3 deg).");
			add_float("SunCycle", "SunCycle", "ShadowSoftnessDeg", "Sun shadow softness (deg)", L,
				&c.sun_cycle.shadow_softness_deg, 0.27f, 0.0f, 10.0f, 0.01,
				"While the disc follows the game, the sun's shadows keep this softness (the light's angular radius) "
				"instead of following the large disc. 0.27 is the real sun. 0 = shadows follow the disc.");
			add_bool("MoonCycle", "MoonCycle", "Enabled", "Drive the moon from the game", L, &c.moon_cycle.enabled, true,
				"Push the engine's moon direction to rtx.atmosphere.moon0.* every frame. Off = Remix defaults.");

			// ---- [Weather] ----
			const char* Wx = "Weather";
			add_bool(Wx, "Weather", "Enabled", "Drive the sky's weather from the game", L, &c.weather.enabled, true,
				"Report the game's current and outgoing weather and its transition to rtx.weather.gameWeather*, so "
				"the NUMOS preset bound to the weather's class (or form ID) shows and blends with the game. Off = "
				"no game weather: the dev menu's preset or the settings alone.");
			add_bool(Wx, "Weather", "BindPresets", "Bind classes to presets", S, &c.weather.bind_presets, true,
				"At startup, write each class id (fnv.clear, fnv.rain, ...) into the weather.bindings of the preset "
				"[Weather] maps it to. The class -> preset table is edited in remix-comp.ini.");
			add_float(Wx, "Weather", "FogFarMax", "Fog: day fog far at most", L, &c.weather.fog_far_max, 20000.0f,
				0.0f, 1000000.0f, 500.0,
				"A weather whose day fog far distance (game units) is at most this is Fog, or Dust when windy.");
			add_float(Wx, "Weather", "HazeFogFarMax", "Haze: day fog far at most", L, &c.weather.haze_fog_far_max,
				60000.0f, 0.0f, 1000000.0f, 500.0,
				"Up to this day fog far distance a weather is Haze (Overcast when flagged cloudy, Dust when windy).");
			add_int(Wx, "Weather", "DustWindMin", "Dust: wind at least", L, &c.weather.dust_wind_min, 100, 0, 256, 1,
				"Wind speed (the record's 0..255 byte) from which a foggy or hazy weather is Dust. 256 = never.");
			add_int(Wx, "Weather", "StormThunderMax", "Storm: thunder frequency at most", L,
				&c.weather.storm_thunder_max, 200, -1, 255, 1,
				"A rainy weather whose thunder frequency byte is at most this is Storm, else Rain. Records without "
				"thunder carry 255; -1 = never Storm.");

			// ---- [Skinning] ----
			add_bool("Skinning", "Skinning", "Enabled", "Skinning", S, &c.skinning.enabled, true,
				"The engine hooks that capture each skinned object's bone palette (installed at startup). The "
				"Remix-API skinned path needs them: off, skinned actors are not drawn.");

			// ---- [Compatibility] ----
			add_bool("Compatibility", "Compatibility", "SkipStaleRenderPasses", "Skip freed render passes", L,
				&c.compatibility.skip_stale_render_passes, true,
				"Skip a render pass another mod left in a draw list after it was freed (a crash with JIP LN and "
				"Johnny Guitar water reflections, #129). One draw is skipped instead of a crash; a WARN names it. Works "
				"while the render-pass dispatcher hook is installed.");

			// ---- [Diagnostics] / [Tracer] ----
			add_bool("Diagnostics", "Diagnostics", "Enabled", "Diagnostic log", S, &c.diagnostics.enabled, false,
				"Register the diagnostics module (ffp_proxy.log).");
			add_int("Diagnostics", "Diagnostics", "DelayMs", "Delay (ms)", S, &c.diagnostics.delay_ms, 300000, 0,
				100000000, 1000, "Time before the diagnostic frames are logged.");
			add_int("Diagnostics", "Diagnostics", "LogFrames", "Frames logged", S, &c.diagnostics.log_frames, 3, 0,
				1000, 1, "Frames the diagnostics module logs.");
			add_bool("Diagnostics", "Diagnostics", "LightDump", "Light dump per interior cell", L, &c.diagnostics.light_dump,
				false, "Once each interior cell has settled, every registry light (form IDs, plugin, cell, values, the tuning "
				"rule applied) is written to rtx-remix\\logs\\lightdumps\\cell-<id>-cut<n>.json.");
			add_int("Tracer", "Tracer", "BacktraceDepth", "Backtrace depth", S, &c.tracer.backtrace_depth, 8, 0, 62, 1,
				"Call-stack frames recorded per traced call. 0 = none.");

			// ---- [SessionReport] ----
			const char* Sr = "SessionReport";
			add_action(Sr, kActionSaveReport, "Save Report Now",
				"Zip this session so far (the logs, session.json, load order, config snapshot, crash logs, hang dumps "
				"and screenshots) into rtx-remix\\logs\\archive\\NewVegasRTX-<version>_<start>-snapshot-<time>.zip, "
				"without leaving the game. The zip's path shows below and in remix-comp.log.");
			add_info(Sr, kInfoSavedReport, "Saved report", s_saved_labels,
				"The zip Save Report Now wrote last, where Explorer finds it.");
			add_action(Sr, kActionShowReport, "Show Saved Report",
				"Open Explorer with the zip Save Report Now wrote last selected (the archive folder before that).");
		}

		std::string build_tooltip(const Setting& s)
		{
			std::string t = s.tip ? s.tip : "";
			const char* note = nullptr;
			if (s.apply == Apply::Rebuild)
				note = "Applies to API meshes built after the change. Press RemixApi > Rebuild API meshes and textures "
					"to apply it to everything already built.";
			else if (s.apply == Apply::Restart)
				note = "Read once at startup: the change is saved to remix-comp.ini and applies after a restart.";
			if (note)
			{
				if (!t.empty()) t += "\n\n";
				t += note;
			}
			if (s.sec)
			{
				if (!t.empty()) t += "\n";
				t += std::format("ini: [{}] {}", s.sec, s.key);
			}
			if (s.kind == Kind::Info && s.enum_count)
			{
				if (!t.empty()) t += "\n\n";
				t += s.enum_labels[0];
			}
			return t;
		}

		void apply_change(IDirect3DDevice9* dev, Setting& s, double v)
		{
			const double old = s.last;
			s.last = v;
			if (s.kind == Kind::Action)
			{
				if (std::strcmp(s.key, kActionRebuild) == 0) game::api_submit::rebuild_everything();
				else if (std::strcmp(s.key, kActionSaveReport) == 0)
				{
					if (!game::session_report::save_now())
						shared::common::log("HostSettings", "Save Report Now: a report is being saved, or another game "
							"instance owns the session files", shared::common::LOG_TYPE::LOG_TYPE_WARN);
				}
				else if (std::strcmp(s.key, kActionShowReport) == 0) game::session_report::show_saved();
				else if (std::strcmp(s.key, kActionScopeSave) == 0) game::scopes::editor::save();
				else if (std::strcmp(s.key, kActionScopeReload) == 0) game::scopes::editor::reload();
				else if (std::strcmp(s.key, kActionScopeUseFit) == 0) game::scopes::editor::use_fit();
				else if (std::strcmp(s.key, kActionScopeLogFit) == 0) game::scopes::editor::log_fit();
				return;
			}
			if (s.kind == Kind::Info) return;
			if (s.apply != Apply::Restart)
			{
				if (s.hook) s.hook(dev, s, v);
				else write_field(s, v);
			}
			// A setting without an ini key (the scope editor) is not saved.
			if (!s.sec) return;
			save_to_ini(s, s.last);
			shared::common::log_event("HostSettings", std::format("[{}] {}: {} -> {}{}", s.sec, s.key, format_ini(s, old),
				format_ini(s, s.last),
				s.apply == Apply::Restart ? " (saved; applies after restart)" :
				s.apply == Apply::Rebuild ? " (new API meshes; Rebuild API meshes and textures for built ones)" : ""),
				shared::common::LOG_TYPE::LOG_TYPE_STATUS);
		}

		// Live values changed by the wrapper itself (the F4 overlay's FFP tab):
		// the menu follows; the ini is left alone, as those
		// changes never touched it.
		void follow_local_changes()
		{
			for (auto& s : s_settings)
			{
				if (!s.handle || !s.field || s.apply != Apply::Live) continue;
				const double v = read_field(s);
				if (v != s.last)
				{
					s.last = v;
					s_set(s.handle, v);
				}
			}
		}

		bool resolve()
		{
			HMODULE m = shared::globals::d3d9_chain_module;
			if (!m) return false;
			s_register = reinterpret_cast<PFN_remixapi_RegisterHostSetting>(GetProcAddress(m, "remixapi_RegisterHostSetting"));
			s_get_generation = reinterpret_cast<PFN_remixapi_GetHostSettingsGeneration>(
				GetProcAddress(m, "remixapi_GetHostSettingsGeneration"));
			s_get = reinterpret_cast<PFN_remixapi_GetHostSettingValue>(GetProcAddress(m, "remixapi_GetHostSettingValue"));
			s_set = reinterpret_cast<PFN_remixapi_SetHostSettingValue>(GetProcAddress(m, "remixapi_SetHostSettingValue"));
			s_clear = reinterpret_cast<PFN_remixapi_ClearHostSettings>(GetProcAddress(m, "remixapi_ClearHostSettings"));
			s_poll = reinterpret_cast<PFN_remixapi_PollHostSettings>(GetProcAddress(m, "remixapi_PollHostSettings"));
			if (s_register && s_get_generation && s_get && s_set && s_clear) return true;
			s_register = nullptr; s_get_generation = nullptr; s_get = nullptr; s_set = nullptr; s_clear = nullptr;
			s_poll = nullptr;
			return false;
		}

		// Values of every registered setting: one poll round trip (forced with
		// a generation it can't have), or one Get each without the poll export.
		bool read_all(uint64_t last_generation, uint64_t& generation)
		{
			if (s_poll)
			{
				if (s_poll(last_generation, &generation, s_values.data(), s_handles.data(),
					static_cast<uint32_t>(s_handles.size())) != REMIXAPI_ERROR_CODE_SUCCESS)
					return false;
				return generation != last_generation;
			}
			generation = s_get_generation();
			if (generation == last_generation) return false;
			for (size_t i = 0; i < s_handles.size(); i++)
			{
				double v = 0.0;
				s_values[i] = (s_handles[i] && s_get(s_handles[i], &v) == REMIXAPI_ERROR_CODE_SUCCESS)
					? v : std::numeric_limits<double>::quiet_NaN();
			}
			return true;
		}

		std::string setting_key(const Setting& s)
		{
			return s.sec ? std::format("FNV.{}.{}", s.sec, s.key) : std::string(s.key);
		}

		// Registers `s`, or replaces its label, tooltip and value when it is
		// registered already (same key, same handle).
		remixapi_ErrorCode register_setting(Setting& s)
		{
			const std::string tip = build_tooltip(s);
			const std::string key = setting_key(s);
			remixapi_HostSettingInfo info = {};
			info.structSize = sizeof(info);
			info.key = key.c_str();
			info.label = s.label;
			info.section = s.ui;
			info.tooltip = tip.c_str();
			info.type = s.kind == Kind::Bool ? REMIXAPI_HOST_SETTING_TYPE_BOOL
				: s.kind == Kind::Int ? REMIXAPI_HOST_SETTING_TYPE_INT
				: s.kind == Kind::Float ? REMIXAPI_HOST_SETTING_TYPE_FLOAT
				: s.kind == Kind::Enum || s.kind == Kind::Info ? REMIXAPI_HOST_SETTING_TYPE_ENUM
				: REMIXAPI_HOST_SETTING_TYPE_ACTION;
			info.flags = (s.apply == Apply::Restart ? REMIXAPI_HOST_SETTING_FLAG_REQUIRES_RESTART : 0u) |
				(s.kind == Kind::Info ? REMIXAPI_HOST_SETTING_FLAG_READ_ONLY : 0u) |
				(s.user_menu ? REMIXAPI_HOST_SETTING_FLAG_USER_MENU : 0u);
			info.minValue = s.lo;
			info.maxValue = s.hi;
			info.step = s.step;
			info.defaultValue = s.def;
			info.currentValue = s.field ? read_field(s) : 0.0;
			info.enumLabels = s.enum_labels;
			info.enumCount = s.enum_count;
			s.last = info.currentValue;
			return s_register(&info, &s.handle);
		}

		// The Saved report line follows what Save Report Now last did.
		void refresh_saved_report()
		{
			const game::session_report::Saved saved = game::session_report::saved();
			if (saved.generation == s_saved_generation) return;
			s_saved_generation = saved.generation;
			s_saved_text = saved.text;
			s_saved_labels[0] = s_saved_text.c_str();
			for (auto& s : s_settings)
				if (s.kind == Kind::Info && s.handle) register_setting(s);
		}

		// The scope editor's Editing line follows the editor's status.
		void refresh_scope_status()
		{
			const uint32_t gen = game::scopes::editor::status_generation();
			if (gen == s_scope_generation) return;
			s_scope_generation = gen;
			s_scope_text = game::scopes::editor::status();
			s_scope_labels[0] = s_scope_text.c_str();
			uint32_t node_count = 0;
			const char* const* node_labels = game::scopes::editor::node_labels(node_count);
			for (auto& s : s_settings)
			{
				if (!s.handle) continue;
				if (s.kind == Kind::Info && std::strcmp(s.key, kInfoScope) == 0) register_setting(s);
				// The Node choice lists the equipped weapon's nodes.
				if (s.kind == Kind::Enum && std::strcmp(s.key, kScopeNode) == 0)
				{
					s.enum_labels = node_labels;
					s.enum_count = node_count;
					s.hi = static_cast<double>(node_count - 1);
					register_setting(s);
				}
			}
		}

		void register_all()
		{
			if (!resolve())
			{
				shared::common::log("HostSettings", "the Remix bridge has no host-settings exports (older bridge?) -- "
					"remix-comp.ini settings are not in the Remix menu", shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
				return;
			}

			build_table();
			uint32_t ok = 0, live = 0, rebuild = 0, restart = 0, actions = 0;
			for (auto& s : s_settings)
			{
				const std::string key = setting_key(s);
				const auto rc = register_setting(s);
				if (rc != REMIXAPI_ERROR_CODE_SUCCESS || !s.handle)
				{
					s.handle = 0;
					if (ok == 0)
					{
						// The first one: the runtime behind the bridge lacks the
						// exports (the bridge asked it once). Nothing else is sent.
						shared::common::log("HostSettings", std::format(
							"the Remix runtime rejected host settings (error {}; runtime without the exports?) -- "
							"remix-comp.ini settings are not in the Remix menu", static_cast<int>(rc)),
							shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
						s_settings.clear();
						return;
					}
					shared::common::log("HostSettings", std::format("register FAILED for {} (error {})", key, static_cast<int>(rc)),
						shared::common::LOG_TYPE::LOG_TYPE_WARN, false);
					continue;
				}
				ok++;
				if (s.kind == Kind::Action) actions++;
				else if (s.kind == Kind::Info) continue;
				else if (s.apply == Apply::Live) live++;
				else if (s.apply == Apply::Rebuild) rebuild++;
				else restart++;
			}

			s_handles.resize(s_settings.size());
			s_values.assign(s_settings.size(), std::numeric_limits<double>::quiet_NaN());
			for (size_t i = 0; i < s_settings.size(); i++) s_handles[i] = s_settings[i].handle;

			// The menu clamps values outside its range: track what it shows, so
			// an unrelated change never re-applies the clamped copy. Unchanged
			// generations return no values, so ask with one it can't have.
			uint64_t generation = 0;
			if (read_all(~0ull, generation))
			{
				for (size_t i = 0; i < s_settings.size(); i++)
				{
					Setting& s = s_settings[i];
					const double shown = s_values[i];
					if (!s.handle || !s.field || std::isnan(shown) || shown == s.last) continue;
					// Scope editor rows have no ini section (s.sec null): a null
					// string in std::format throws, which crashed 1.3.0 here
					// (help issue 147: [Scopes] PathTraced=0 leaves Field stop at 0,
					// below the row's minimum of 1).
					const std::string where = s.sec
						? shared::common::log_format("[{}] {}", s.sec, shared::common::log_str(s.key))
						: std::string(shared::common::log_str(s.key));
					shared::common::log("HostSettings", shared::common::log_format(
						"{}={} is outside the menu range; the menu shows {}{}",
						where, format_ini(s, s.last), format_ini(s, shown),
						s.sec ? " (ini value kept until changed)" : ""),
						shared::common::LOG_TYPE::LOG_TYPE_WARN, false);
					s.last = shown;
				}
			}
			s_generation = generation;
			s_ready = true;
			shared::common::log("HostSettings", std::format(
				"{} settings in the Remix menu (Host Settings tab): {} live, {} on API rebuild, {} after restart, "
				"{} action(s); polled every {} frames{}; ini={}",
				ok, live, rebuild, restart, actions, kPollFrames, s_poll ? "" : " (no batched poll: one Get per setting)",
				shared::common::config::get().ini_path()), shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}

		void poll(IDirect3DDevice9* dev)
		{
			uint64_t generation = s_generation;
			if (read_all(s_generation, generation))
			{
				s_generation = generation;
				for (size_t i = 0; i < s_settings.size(); i++)
				{
					Setting& s = s_settings[i];
					const double v = s_values[i];
					if (!s.handle || std::isnan(v) || v == s.last) continue;
					apply_change(dev, s, v);
				}
			}
			follow_local_changes();
		}
	}

	namespace
	{
		void on_present_body(IDirect3DDevice9* dev)
		{
			if (!s_started)
			{
				if (++s_frames < kWarmupFrames) return;
				s_started = true;
				register_all();
				s_frames = 0;
				return;
			}
			if (!s_ready) return;

			if (++s_info_frames >= kInfoFrames)
			{
				s_info_frames = 0;
				refresh_saved_report();
				refresh_scope_status();
			}

			// The poll is a synchronous bridge round trip: it waits for the server
			// to work through every draw queued before it, a hitch on each poll
			// frame (p95 frame time in the perf log). Values only change while the
			// Remix menu is open, so poll only then, plus once on the frame it
			// closes. The bridge client answers GetUIState from its own copy of
			// the menu state, with no round trip.
			auto& bridge = shared::common::remix_api::get().m_bridge;
			const bool menu_open = bridge.GetUIState && bridge.GetUIState() != REMIXAPI_UI_STATE_NONE;
			game::scopes::editor::overlay(s_scope_overlay && menu_open);
			static bool s_menu_was_open = false;
			const bool closed_now = s_menu_was_open && !menu_open;
			s_menu_was_open = menu_open;

			if (++s_frames < kPollFrames && !closed_now) return;
			s_frames = 0;
			if (menu_open || closed_now) poll(dev);
			else follow_local_changes();
		}
	}

	// Runs after every Present, on whichever thread presents (the loading
	// screen's thread too). Nothing here may throw into the game: an
	// exception stops the menu sync for the session and is logged once.
	void on_present(IDirect3DDevice9* dev)
	{
		PROFILE_ZONE_N("host_settings::on_present");
		static bool s_failed = false;
		if (s_failed) return;
		try
		{
			on_present_body(dev);
		}
		catch (const std::exception& e)
		{
			s_failed = true;
			s_ready = false;
			shared::common::log("HostSettings", shared::common::log_format(
				"stopped: {} -- the Remix menu's Host Settings no longer follow remix-comp.ini this session",
				shared::common::log_str(e.what())), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}
		catch (...)
		{
			s_failed = true;
			s_ready = false;
			shared::common::log("HostSettings", "stopped: unknown exception -- the Remix menu's Host Settings no "
				"longer follow remix-comp.ini this session", shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}
	}
}
