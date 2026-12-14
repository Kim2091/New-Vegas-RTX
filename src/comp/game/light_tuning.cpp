#include "std_include.hpp"
#include "light_tuning.hpp"
#include "light_rules.hpp"

#include "api_material.hpp"
#include "nvse_link.hpp"
#include "session_files.hpp"
#include "tex_pack.hpp"
#include "shared/common/config.hpp"

// See light_tuning.hpp and docs/light-tuning.md.
namespace comp::game::light_tuning
{
	namespace
	{
		namespace lr = light_rules;

		void log(const std::string& s, shared::common::LOG_TYPE t = shared::common::LOG_TYPE::LOG_TYPE_DEFAULT)
		{
			shared::common::log("LightTuning", s, t);
		}

		// ---- Files --------------------------------------------------------------------

		lr::Rules g_rules;
		bool g_loaded = false;
		bool g_reload = false;
		std::unordered_map<std::string, uint32_t> g_index;   // lower-case plugin -> load index
		std::vector<std::string> g_names;                    // load index -> plugin name (as loaded)

		std::string lower(std::string s)
		{
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}

		std::wstring folder(const wchar_t* kind)
		{
			return session_files::game_dir() + L"Data\\Config\\NewVegasRTX\\" + kind + L"\\";
		}

		// The load order is "IX Name" per line, IX hex (nvse_link::load_order).
		bool read_load_order()
		{
			const std::string list = nvse_link::load_order();
			if (list.empty()) return false;
			g_index.clear();
			g_names.assign(256, std::string());
			for (size_t at = 0; at < list.size();)
			{
				const size_t end = (std::min)(list.find('\n', at), list.size());
				const std::string line = list.substr(at, end - at);
				at = end + 1;
				if (line.size() < 4 || line[2] != ' ') continue;
				const uint32_t index = static_cast<uint32_t>(std::strtoul(line.substr(0, 2).c_str(), nullptr, 16));
				std::string name = line.substr(3);
				while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
				if (name.empty() || name.front() == '(' || index > 0xFE) continue;
				g_index[lower(name)] = index;
				g_names[index] = name;
			}
			return !g_index.empty();
		}

		void load()
		{
			g_loaded = true;
			g_reload = false;
			g_rules = lr::Rules{};
			if (!read_load_order())
			{
				g_loaded = false;   // not known yet: try again next frame
				return;
			}
			std::vector<std::pair<uint32_t, std::string>> order;
			for (const auto& [n, i] : g_index) order.emplace_back(i, g_names[i]);
			std::sort(order.begin(), order.end());
			std::vector<std::string> errors, read;
			for (const auto& [index, name] : order)
				for (const wchar_t* kind : { L"Lights", L"Emissive" })
				{
					const std::wstring path = folder(kind) + session_files::wide(name) + L".ini";
					std::string text;
					if (!session_files::read_file(path, text, 64u << 20)) continue;
					lr::Parsed p;
					const std::string label = session_files::utf8(std::wstring(kind)) + "\\" + name + ".ini";
					lr::parse(text, label, p);
					// Only the base game's file (the one New Vegas RTX ships) sets the
					// global [Curve] and [Route]: the conversion is the runtime's, not a mod's.
					lr::merge(p, g_index, g_rules, index == 0);
					read.push_back(label);
					errors.insert(errors.end(), p.errors.begin(), p.errors.end());
				}
			std::string files;
			for (const auto& f : read) files += (files.empty() ? "" : ", ") + f;
			log(std::format("{} rule files ({}): curve {} (Scale {:.4f}, {} points, from {}), {} base, {} reference, {} cell "
				"rules; emissive route {} (Anchor {:.4f}, Glow {:.3f}, Unlit {:.3f}), {} texture rules; {} rules for plugins "
				"not loaded; {} problems", read.size(), files.empty() ? "none" : files, g_rules.curve.set ? "yes" : "no",
				g_rules.curve.scale, g_rules.curve.points.size(), g_rules.curve.file, g_rules.bases.size(), g_rules.refs.size(),
				g_rules.cells.size(), g_rules.route.set ? "yes" : "no", g_rules.route.anchor, g_rules.route.glow,
				g_rules.route.unlit, g_rules.glow.size() + g_rules.unlit.size(), g_rules.dropped_unloaded, errors.size()),
				read.empty() || !errors.empty() ? shared::common::LOG_TYPE::LOG_TYPE_WARN : shared::common::LOG_TYPE::LOG_TYPE_STATUS);
			for (const auto& g : g_rules.ignored_globals)
				log(g + " ignored: only the base game's file (" + (g_names.empty() ? std::string() : g_names[0]) +
					".ini) sets the global [Curve] and [Route]", shared::common::LOG_TYPE::LOG_TYPE_WARN);
			if ((!g_rules.glow.empty() || !g_rules.unlit.empty()) && !tex_pack::hook_installed())
				log("texture rules are not used: [TexturePacks] HeightMaps=0 at startup, so no texture paths are recorded "
					"(the [Route] constants still apply)", shared::common::LOG_TYPE::LOG_TYPE_WARN);
			for (size_t k = 0; k < errors.size() && k < 20; k++) log("  " + errors[k], shared::common::LOG_TYPE::LOG_TYPE_WARN);
			if (errors.size() > 20) log(std::format("  ... {} more", errors.size() - 20), shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}

		bool ensure_loaded()
		{
			if (g_reload || !g_loaded) load();
			return g_loaded;
		}

		std::string plugin_of(uint32_t form_id)
		{
			const uint32_t i = form_id >> 24;
			if (i == 0xFF) return "(run time)";
			return i < g_names.size() && !g_names[i].empty() ? g_names[i] : std::format("(index {:02X})", i);
		}

		std::string key_of(uint32_t form_id)
		{
			return form_id ? std::format("{}:{:06X}", plugin_of(form_id), form_id & 0x00FFFFFFu) : std::string();
		}

		// ---- Solo filter ----------------------------------------------------------------

		enum class SoloMode : uint8_t { Off, Base, Ref, Group };
		struct Solo
		{
			SoloMode mode = SoloMode::Off;
			uint32_t id = 0;
			lr::Group group = lr::Group::KeyLamp;
			std::string spec;
		};
		Solo g_solo;
		std::mutex g_solo_mutex;
		std::string g_solo_pending;
		bool g_solo_has_pending = false;
		bool g_solo_from_ini = false;

		// Parses a spec; the load order must be read for plugin keys.
		bool parse_solo(const std::string& spec_in, Solo& out, std::string& error)
		{
			std::string spec = spec_in;
			while (!spec.empty() && (spec.back() == ' ' || spec.back() == '\r')) spec.pop_back();
			out = Solo{};
			out.spec = spec;
			if (spec.empty() || lower(spec) == "off") return true;
			const size_t sp = spec.find(' ');
			const std::string verb = lower(spec.substr(0, sp));
			std::string arg = sp == std::string::npos ? "" : spec.substr(sp + 1);
			while (!arg.empty() && arg.front() == ' ') arg.erase(0, 1);
			if (verb == "group")
			{
				if (!lr::group_from_name(arg, out.group)) { error = "group keylamp | fillambkick | rest | emissives"; return false; }
				out.mode = SoloMode::Group;
				return true;
			}
			if (verb != "base" && verb != "ref") { error = "off | base <key> | ref <key> | group <name>"; return false; }
			out.mode = verb == "base" ? SoloMode::Base : SoloMode::Ref;
			if (arg.rfind("0x", 0) == 0 || arg.rfind("0X", 0) == 0)
			{
				out.id = static_cast<uint32_t>(std::strtoul(arg.c_str() + 2, nullptr, 16));
				if (!out.id) { error = "bad form ID"; return false; }
				return true;
			}
			std::string plugin;
			uint32_t local = 0;
			if (!lr::parse_key(arg, plugin, local)) { error = "a key is <plugin>:<local ID> or 0x<form ID>"; return false; }
			const auto it = g_index.find(plugin);
			if (it == g_index.end()) { error = "plugin not loaded (or the load order isn't known yet): " + plugin; return false; }
			out.id = (it->second << 24) | local;
			return true;
		}

		void take_pending_solo()
		{
			std::string spec;
			{
				std::lock_guard lock(g_solo_mutex);
				if (!g_solo_has_pending) return;
				spec = g_solo_pending;
				g_solo_has_pending = false;
			}
			std::string error;
			Solo s;
			if (parse_solo(spec, s, error))
			{
				g_solo = s;
				log(s.mode == SoloMode::Off ? std::string("solo filter off") : "solo filter: " + s.spec + " (debug: other "
					"lights are not sent)", shared::common::LOG_TYPE::LOG_TYPE_WARN);
			}
			else log("solo filter '" + spec + "' refused: " + error, shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}

		// ---- The frame ------------------------------------------------------------------

		struct Info
		{
			lr::LightOut out;
			bool tuned = false;          // in scope: rules evaluated
			bool keep = true;            // the solo filter keeps it
			float static_radius = 0.0f;
			float dimmer_in = 0.0f;
			float pos_in[3] = {};
		};
		std::vector<Info> g_info;

		std::unordered_map<uintptr_t, float> g_static_radius;   // NiLight -> its radius when first seen lit
		uint32_t g_cut = 0xFFFFFFFFu;
		std::unordered_map<uint32_t, uint32_t> g_cell_lights;   // cell form ID -> lit placed lights this frame
		uint32_t g_player_cell = 0;                             // the player's cell (from place()), this cut
		bool g_player_cell_read = false;
		float g_cell_emissive = 1.0f;                           // the player's cell's [Cell] gain, when it applies
		bool g_cell_emissive_latched = false;
		// [Cell] fingerprints, latched once per cell after it settled: a count
		// per frame would flap as lights cull, and each new emissive gain
		// would make new materials.
		std::unordered_map<uint32_t, bool> g_cell_ok;
		bool g_interior = false;

		bool interior_now()
		{
			// From the facts, not the last update_lights: lights can be off at
			// run time while emissives still draw.
			if (!nvse_link::linked()) return false;
			const FnvRemixFacts& f = nvse_link::facts();
			return f.ready && f.interior;
		}
		std::unordered_set<uint64_t> g_failed_logged;           // (kind << 32 | form ID)
		bool g_logged_intensity = false;

		// Stats for the 600-frame line.
		uint32_t g_frames = 0;
		uint64_t g_tuned = 0, g_with_base = 0, g_with_ref = 0, g_with_cell = 0, g_moved = 0, g_failed = 0;

		// The light dump.
		std::mutex g_dump_mutex;
		std::string g_dump_request;
		std::string g_dump_last;
		uint32_t g_dump_last_lights = 0;
		uint32_t g_dumped_cut = 0xFFFFFFFFu;

		uint32_t parse_place_cell(const FnvRemixPlace& p)
		{
			// "'Name' (0x0011ABCD)", or the form ID alone.
			const std::string c = p.cell;
			const size_t x = c.rfind("0x");
			return x == std::string::npos ? 0u : static_cast<uint32_t>(std::strtoul(c.c_str() + x + 2, nullptr, 16));
		}

		bool emissive_on() { return shared::common::config::get().remix_api.emissive_tuning; }

		void log_failed(uint8_t kind, uint32_t id, const FnvRemixLight& l, const lr::LightIn& in, const lr::LightRule& r)
		{
			if (g_failed_logged.size() > 4096 || !g_failed_logged.insert((static_cast<uint64_t>(kind) << 32) | id).second) return;
			const lr::Expect& e = r.expect;
			log(std::format("{} rule {} ({}) not applied: the light doesn't match its Expect | light: ref {} base {} pos "
				"({:.0f}, {:.0f}, {:.0f}) radius {:.1f} colour ({:.1f}, {:.1f}, {:.1f}) dimmer {:.3f}{} | expected: {}{}{}{}{}{}",
				kind == lr::kFailBase ? "[Base]" : kind == lr::kFailRef ? "[Ref]" : "[Cell]", key_of(id), r.file,
				key_of(in.ref_id), key_of(in.base_id), in.ref_pos[0], in.ref_pos[1], in.ref_pos[2], in.radius,
				l.diffuse[0] * 255.0f, l.diffuse[1] * 255.0f, l.diffuse[2] * 255.0f, l.dimmer,
				kind == lr::kFailCell ? std::format(" | lit placed lights in the cell {}", g_cell_lights[in.cell_id]) : "",
				e.has_base ? std::format("base {:06X} ", e.base_local) : "",
				e.has_pos ? std::format("pos ({:.0f}, {:.0f}, {:.0f}) ", e.pos[0], e.pos[1], e.pos[2]) : "",
				e.has_radius ? std::format("radius {:.0f} ", e.radius) : "",
				e.has_colour ? std::format("colour ({}, {}, {}) ", e.colour[0], e.colour[1], e.colour[2]) : "",
				e.has_fade ? std::format("fade {:.3f} ", e.fade) : "",
				e.has_lights ? std::format("lights {}", e.lights) : ""), shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}

		std::string fmt3(const float* v) { return std::format("[{:.2f},{:.2f},{:.2f}]", v[0], v[1], v[2]); }

		std::string json_escape(const std::string& s)
		{
			std::string o;
			for (const char c : s)
			{
				if (c == '"' || c == '\\') { o += '\\'; o += c; }
				else if (static_cast<unsigned char>(c) < 0x20) o += std::format("\\u{:04x}", c);
				else o += c;
			}
			return o;
		}

		void write_dump(const std::string& name, const FnvRemixLight* reg, uint32_t n, const std::vector<uint8_t>& sent,
			const FnvRemixFacts& facts)
		{
			const std::wstring dir = session_files::game_dir() + L"rtx-remix\\logs\\lightdumps\\";
			CreateDirectoryW((session_files::game_dir() + L"rtx-remix").c_str(), nullptr);
			CreateDirectoryW((session_files::game_dir() + L"rtx-remix\\logs").c_str(), nullptr);
			CreateDirectoryW(dir.c_str(), nullptr);
			std::string safe;
			for (const char c : name) safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
			if (safe.empty()) safe = "dump";
			const std::wstring path = dir + session_files::wide(safe) + L".json";
			const auto& cfg = shared::common::config::get();
			FnvRemixPlace place{};
			const bool have_place = nvse_link::place(place);
			std::string j = std::format("{{\"name\":\"{}\",\"frame\":{},\"interior\":{},\"settled\":{},\"cell\":\"{}\","
				"\"cell_key\":\"{}\",\"camera\":{},\"tuning\":{},\"cell_rules\":{},\"emissive_tuning\":{},\"intensity_percent\":{},"
				"\"solo\":\"{}\",\"rule_files\":{},\"curve_scale\":{:.4f},\"lights\":[\n", json_escape(name), facts.frame,
				facts.interior ? 1 : 0, facts.settled ? 1 : 0, have_place ? json_escape(place.cell) : "",
				key_of(g_player_cell), fmt3(facts.world_cam_pos), cfg.lights.tuning ? 1 : 0, cfg.lights.tuning_cell_rules ? 1 : 0,
				cfg.remix_api.emissive_tuning ? 1 : 0, cfg.lights.intensity_percent, json_escape(g_solo.spec), g_rules.files,
				g_rules.curve.scale);
			uint32_t count = 0;
			for (uint32_t k = 0; k < n; k++)
			{
				const FnvRemixLight& l = reg[k];
				const Info& i = k < g_info.size() ? g_info[k] : Info{};
				const char* kind = l.kind == FNVR_LK_PLACED ? "placed" : l.kind == FNVR_LK_PLAYER ? "player" : "effect";
				std::string rules;
				auto add = [&](const char* s) { rules += (rules.empty() ? "" : ","); rules += '"'; rules += s; rules += '"'; };
				if (i.out.applied & lr::kCurve) add("curve");
				if (i.out.applied & lr::kBase) add("base");
				if (i.out.applied & lr::kRef) add("ref");
				if (i.out.applied & lr::kCell) add("cell");
				if (i.out.applied & lr::kOffset) add("offset");
				std::string failed;
				auto addf = [&](const char* s) { failed += (failed.empty() ? "" : ","); failed += '"'; failed += s; failed += '"'; };
				if (i.out.failed & lr::kFailBase) addf("base");
				if (i.out.failed & lr::kFailRef) addf("ref");
				if (i.out.failed & lr::kFailCell) addf("cell");
				j += std::format("{}{{\"id\":\"0x{:X}\",\"kind\":\"{}\",\"ref\":\"{}\",\"base\":\"{}\",\"cell\":\"{}\","
					"\"ref_id\":\"{:08X}\",\"base_id\":\"{:08X}\",\"cell_id\":\"{:08X}\",\"ref_pos\":{},\"ref_rot\":[{:.4f},{:.4f},{:.4f}],"
					"\"ref_scale\":{:.3f},\"pos\":{},\"pos_sent\":{},\"diffuse\":[{:.4f},{:.4f},{:.4f}],\"colour255\":{},"
					"\"dimmer\":{:.4f},\"dimmer_sent\":{:.4f},\"radius\":{:.2f},\"static_radius\":{:.2f},\"atten\":[{:g},{:g},{:g}],"
					"\"anim\":{},\"lit\":{},\"listed\":{},\"asset_key\":\"{:016X}\",\"in_scope\":{},\"class\":\"{}\",\"gain\":{:.4f},"
					"\"applied\":[{}],\"failed\":[{}],\"rule_file\":\"{}\",\"lamp\":\"{}\",\"solo_keep\":{},\"sent\":{}}}",
					count ? ",\n" : "", l.id, kind, key_of(l.ref_id), key_of(l.base_id), key_of(l.cell_id), l.ref_id, l.base_id,
					l.cell_id, fmt3(l.ref_pos), l.ref_rot[0], l.ref_rot[1], l.ref_rot[2], l.ref_scale,
					fmt3(i.tuned ? i.pos_in : l.pos), fmt3(l.pos), l.diffuse[0], l.diffuse[1], l.diffuse[2],
					std::format("[{:.1f},{:.1f},{:.1f}]", l.diffuse[0] * 255.0f, l.diffuse[1] * 255.0f, l.diffuse[2] * 255.0f),
					i.tuned ? i.dimmer_in : l.dimmer, l.dimmer, l.radius, i.static_radius, l.atten[0], l.atten[1], l.atten[2],
					l.anim, l.lit, l.listed_by_engine, l.asset_key, i.tuned ? 1 : 0, lr::class_name(i.out.cls), i.out.gain, rules,
					failed, json_escape(i.out.ref ? i.out.ref->file : i.out.base ? i.out.base->file : ""),
					json_escape(i.out.ref ? i.out.ref->lamp : ""), i.keep ? 1 : 0, k < sent.size() ? sent[k] : 0);
				count++;
			}
			j += "\n]}\n";
			const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL, nullptr);
			bool ok = false;
			if (h != INVALID_HANDLE_VALUE)
			{
				DWORD w = 0;
				ok = WriteFile(h, j.data(), static_cast<DWORD>(j.size()), &w, nullptr) && w == j.size();
				CloseHandle(h);
			}
			const std::string p8 = session_files::utf8(path);
			{
				std::lock_guard lock(g_dump_mutex);
				g_dump_last = ok ? p8 : std::string();
				g_dump_last_lights = ok ? count : 0;
			}
			log(std::format("light dump {}: {} lights -> {}", ok ? "written" : "FAILED", count, p8),
				ok ? shared::common::LOG_TYPE::LOG_TYPE_STATUS : shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}
	}

	void apply(FnvRemixLight* reg, uint32_t n, const FnvRemixFacts& facts)
	{
		const auto& cfg = shared::common::config::get();
		g_info.assign(n, Info{});
		g_interior = facts.ready && facts.interior;

		// The INI's solo filter, once the load order can name its plugins.
		if (!g_solo_from_ini && !cfg.lights.solo.empty() && read_load_order())
		{
			g_solo_from_ini = true;
			std::string e;
			set_solo(cfg.lights.solo, e);
		}
		take_pending_solo();

		if (facts.cut_serial != g_cut)
		{
			g_cut = facts.cut_serial;
			g_static_radius.clear();
			g_player_cell = 0;
			g_player_cell_read = false;
			g_cell_emissive = 1.0f;
			g_cell_emissive_latched = false;
			g_cell_ok.clear();
		}

		const bool tuning = cfg.lights.tuning;
		const bool cell_rules = cfg.lights.tuning_cell_rules;
		// The solo groups need the files' classes too.
		if ((tuning || emissive_on() || g_solo.mode == SoloMode::Group) && !ensure_loaded()) return;
		if (tuning && !g_logged_intensity && cfg.lights.intensity_percent != 100)
		{
			g_logged_intensity = true;
			log(std::format("[Lights] IntensityPercent={} multiplies the tuned lights as well (tuning brings them to vanilla's "
				"level at 100)", cfg.lights.intensity_percent), shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}

		// Lit placed lights per cell, for the [Cell] fingerprint.
		g_cell_lights.clear();
		if (tuning && cell_rules && g_interior)
			for (uint32_t k = 0; k < n; k++)
				if (reg[k].kind == FNVR_LK_PLACED && reg[k].lit && reg[k].radius > 0.0f && reg[k].cell_id)
					g_cell_lights[reg[k].cell_id]++;
		if (g_interior && cell_rules && !g_player_cell_read && facts.settled)
		{
			FnvRemixPlace p{};
			if (nvse_link::place(p)) g_player_cell = parse_place_cell(p);
			g_player_cell_read = true;
		}

		for (uint32_t k = 0; k < n; k++)
		{
			FnvRemixLight& l = reg[k];
			Info& i = g_info[k];
			// The static radius: the one first seen while lit, until the next cut.
			if (l.kind == FNVR_LK_PLACED)
			{
				auto [it, fresh] = g_static_radius.try_emplace(l.id, l.radius);
				if (!fresh && !it->second && l.lit) it->second = l.radius;
				if (fresh && !l.lit) it->second = 0.0f;
				i.static_radius = it->second ? it->second : l.radius;
			}
			const bool in_scope = tuning && g_interior && l.kind == FNVR_LK_PLACED && !(l.anim & FNVR_LA_JIP) && l.ref_id;
			if (in_scope)
			{
				lr::LightIn in;
				in.ref_id = l.ref_id;
				in.base_id = l.base_id;
				in.cell_id = l.cell_id;
				in.radius = i.static_radius;
				std::memcpy(in.diffuse, l.diffuse, sizeof(in.diffuse));
				in.dimmer = l.dimmer;
				std::memcpy(in.ref_pos, l.ref_pos, sizeof(in.ref_pos));
				in.animated = (l.anim & (FNVR_LA_ATTEN | FNVR_LA_AMBIENT | FNVR_LA_GUESS)) != 0;
				if (cell_rules)
					if (const auto c = g_rules.cells.find(l.cell_id); c != g_rules.cells.end())
					{
						auto ok = g_cell_ok.find(l.cell_id);
						if (ok == g_cell_ok.end() && facts.settled)
						{
							ok = g_cell_ok.emplace(l.cell_id, c->second.expect.has_lights &&
								g_cell_lights[l.cell_id] == c->second.expect.lights).first;
							log(std::format("[Cell] {} {}: {} lit placed lights after the cell settled, the rule expects {}",
								key_of(l.cell_id), ok->second ? "applies" : "does NOT apply", g_cell_lights[l.cell_id],
								c->second.expect.lights), ok->second ? shared::common::LOG_TYPE::LOG_TYPE_STATUS
								: shared::common::LOG_TYPE::LOG_TYPE_WARN);
						}
						in.cell_ok = ok != g_cell_ok.end() && ok->second;
					}
				// Before the cell's fingerprint is latched its rule is neither applied nor failed.
				i.out = lr::evaluate(g_rules, in, cell_rules && (g_cell_ok.count(l.cell_id) || !g_rules.cells.count(l.cell_id)));
				i.tuned = true;
				i.dimmer_in = l.dimmer;
				std::memcpy(i.pos_in, l.pos, sizeof(i.pos_in));
				l.dimmer *= i.out.gain;
				for (int a = 0; a < 3; a++) l.pos[a] += i.out.offset[a];
				if (i.out.failed)
				{
					if (i.out.failed & lr::kFailBase) log_failed(lr::kFailBase, l.base_id, l, in, g_rules.bases.at(l.base_id));
					if (i.out.failed & lr::kFailRef) log_failed(lr::kFailRef, l.ref_id, l, in, g_rules.refs.at(l.ref_id));
					if (i.out.failed & lr::kFailCell) log_failed(lr::kFailCell, l.cell_id, l, in, g_rules.cells.at(l.cell_id));
				}
				if (l.lit)
				{
					g_tuned++;
					if (i.out.applied & lr::kBase) g_with_base++;
					if (i.out.applied & lr::kRef) g_with_ref++;
					if (i.out.applied & lr::kCell) g_with_cell++;
					if (i.out.applied & lr::kOffset) g_moved++;
					if (i.out.failed) g_failed++;
				}
				if ((i.out.applied & lr::kCell) && l.cell_id == g_player_cell && !g_cell_emissive_latched)
				{
					g_cell_emissive = i.out.cell->gain;
					g_cell_emissive_latched = true;
				}
			}
			else if (g_solo.mode != SoloMode::Off && l.kind == FNVR_LK_PLACED && l.ref_id)
			{
				// The class for the solo groups, without tuning.
				if (const auto b = g_rules.bases.find(l.base_id); b != g_rules.bases.end()) i.out.cls = b->second.cls;
			}

			switch (g_solo.mode)
			{
			case SoloMode::Off: break;
			case SoloMode::Base: i.keep = l.kind == FNVR_LK_PLACED && l.base_id == g_solo.id; break;
			case SoloMode::Ref: i.keep = l.kind == FNVR_LK_PLACED && l.ref_id == g_solo.id; break;
			case SoloMode::Group:
				i.keep = l.kind != FNVR_LK_PLAYER && g_solo.group != lr::Group::Emissives &&
					(l.kind == FNVR_LK_PLACED ? lr::group_of(i.out.cls) : lr::Group::Rest) == g_solo.group;
				break;
			}
		}
		if (!(g_interior && cell_rules)) { g_cell_emissive = 1.0f; g_cell_emissive_latched = false; }

		if (++g_frames >= 600)
		{
			if (tuning && g_tuned)
				log(std::format("last {} frames: tuned light-frames {} (base rule {}, reference rule {}, cell rule {}, moved {}, "
					"a rule not applied {})", g_frames, g_tuned, g_with_base, g_with_ref, g_with_cell, g_moved, g_failed));
			g_frames = 0;
			g_tuned = g_with_base = g_with_ref = g_with_cell = g_moved = g_failed = 0;
		}
	}

	bool keep(uint32_t k, const FnvRemixLight& l)
	{
		if (g_solo.mode == SoloMode::Off) return true;
		if (l.kind == FNVR_LK_PLAYER) return false;
		return k < g_info.size() ? g_info[k].keep : false;
	}

	void after_emit(const FnvRemixLight* reg, uint32_t n, const std::vector<uint8_t>& sent, const FnvRemixFacts& facts)
	{
		std::string name;
		{
			std::lock_guard lock(g_dump_mutex);
			name.swap(g_dump_request);
		}
		// [Diagnostics] LightDump: once per interior cell, after it settled.
		if (name.empty() && shared::common::config::get().diagnostics.light_dump && g_interior && facts.settled &&
			g_dumped_cut != facts.cut_serial)
		{
			g_dumped_cut = facts.cut_serial;
			FnvRemixPlace p{};
			const uint32_t cell = nvse_link::place(p) ? parse_place_cell(p) : 0;
			name = std::format("cell-{:08X}-cut{}", cell, facts.cut_serial);
		}
		if (name.empty()) return;
		if (!g_loaded) ensure_loaded();
		write_dump(name, reg, n, sent, facts);
	}

	float emissive_factor(const api::material::Desc& m)
	{
		const bool solo_lights = g_solo.mode == SoloMode::Base || g_solo.mode == SoloMode::Ref ||
			(g_solo.mode == SoloMode::Group && g_solo.group != lr::Group::Emissives);
		if (solo_lights) return 0.0f;   // a light capture: no emissive surfaces
		if (!emissive_on() || !g_loaded) return 1.0f;
		// Placed non-actor references only (scene statics, unlit FX on them): a
		// carried glow (the Pip-Boy, a weapon, an actor's) keeps one brightness
		// through every door.
		if (!m.placed_ref || !interior_now()) return 1.0f;
		const bool unlit = m.emissive_intensity >= 0.0f;
		std::string path;
		if (!(unlit ? g_rules.unlit : g_rules.glow).empty()) path = tex_pack::path_of(m.glow);
		return lr::emissive_factor(g_rules, unlit, path) * g_cell_emissive;
	}

	void request_dump(const std::string& name)
	{
		std::lock_guard lock(g_dump_mutex);
		g_dump_request = name.empty() ? "dump" : name;
		g_dump_last.clear();
		g_dump_last_lights = 0;
	}

	std::string last_dump(uint32_t* lights)
	{
		std::lock_guard lock(g_dump_mutex);
		if (lights) *lights = g_dump_last_lights;
		return g_dump_last;
	}

	bool set_solo(const std::string& spec, std::string& error)
	{
		// Checked here for the syntax (plugin keys are resolved on the frame).
		Solo probe;
		std::string s = spec;
		const std::string verb = lower(s.substr(0, s.find(' ')));
		if (verb == "group" || verb == "off" || s.empty() || s.find("0x") != std::string::npos || s.find("0X") != std::string::npos)
		{
			if (!parse_solo(s, probe, error)) return false;
		}
		else if (verb != "base" && verb != "ref")
		{
			error = "off | base <key> | ref <key> | group <name>";
			return false;
		}
		std::lock_guard lock(g_solo_mutex);
		g_solo_pending = s;
		g_solo_has_pending = true;
		return true;
	}

	void reload()
	{
		g_reload = true;
		g_failed_logged.clear();
	}
}
