#pragma once

// The light and emissive tuning rules (docs/light-tuning.md): parsing the
// files and evaluating them for one light. No engine, device or Windows
// calls, so tests/light_tuning builds it on its own; light_tuning.cpp does
// the reading, the load order and the frame.
//
// Files: Data\Config\NewVegasRTX\Lights\<plugin>.ini and
// Data\Config\NewVegasRTX\Emissive\<plugin>.ini, read for every loaded
// plugin in load order. Keys are "<plugin>:<local form ID>" (hex, the low 24
// bits); resolve() turns them into run-time form IDs with the load order.
//
//   Lights file
//     [Curve]            Scale=<f>  Points=<radius>:<gain> ...   (global: the last file with one wins)
//     [Base <key>]       Class=<name>  Gain=<f>  Expect=radius:<r> colour:<r>,<g>,<b> fade:<f>
//     [Ref <key>]        Gain=<f>  Offset=<x>,<y>,<z>  Lamp=<model>  Expect=base:<local> pos:<x>,<y>,<z> radius:<r>
//     [Cell <key>]       Gain=<f>  Expect=lights:<n>     (only with [Lights] TuningCellRules=1)
//   Emissive file
//     [Route]            Anchor=<f> FollowScale=0|1 Glow=<f> Unlit=<f>   (global: the last file with one wins)
//     [Glow <path>] / [Unlit <path>]   Gain=<f>   (path: lower case, backslashes, "textures\...")
//
// A light's gain = curve(static radius) x Scale x [Base] Gain x [Ref] Gain
// (x [Cell] Gain with cell rules on). A rule whose Expect doesn't match the
// light is not applied (the light's mod changed it).
namespace comp::game::light_rules
{
	// Light classes, from [Base] Class=. Groups for the solo filter's captures.
	enum class LightClass : uint8_t { None, Key, Lamp, Spot, Fill, Ambient, Kicker, Fire, Fungus, Neon, Other };
	LightClass class_from_name(const std::string& name);
	const char* class_name(LightClass c);

	enum class Group : uint8_t { KeyLamp, FillAmbKick, Rest, Emissives };
	bool group_from_name(const std::string& name, Group& out);
	const char* group_name(Group g);
	// Effect and unclassified lights are in Rest.
	Group group_of(LightClass c);

	struct Expect
	{
		bool has_radius = false, has_colour = false, has_fade = false, has_pos = false, has_base = false, has_lights = false;
		float radius = 0.0f, fade = 0.0f, pos[3] = {};
		uint8_t colour[3] = {};
		uint32_t base_local = 0;    // the base form's local ID (low 24 bits)
		uint32_t lights = 0;
	};

	struct LightRule
	{
		float gain = 1.0f;
		bool has_offset = false;
		float offset[3] = {};
		LightClass cls = LightClass::None;
		Expect expect;
		std::string lamp;           // the fixture model a light was moved into (information only)
		std::string file;           // the file it came from, for the dump and the log
	};

	struct Curve
	{
		bool set = false;
		float scale = 1.0f;
		std::vector<std::pair<float, float>> points;   // radius ascending, gains > 0
		std::string file;
		// Log-log interpolation, flat past the ends; 1 with no points.
		float at(float radius) const;
	};

	struct Route
	{
		bool set = false;
		float anchor = 1.0f, glow = 1.0f, unlit = 1.0f;
		bool follow_scale = true;
		std::string file;
	};

	// One file's rules before the load order is known: keyed "<plugin lower>:<local>".
	struct Parsed
	{
		Curve curve;
		Route route;
		std::map<std::pair<std::string, uint32_t>, LightRule> bases, refs, cells;
		std::unordered_map<std::string, float> glow, unlit;   // texture path -> gain
		std::vector<std::string> errors;                       // "line N: ..." (bad lines are skipped)
	};

	// Parses one file's text (either kind). `file` names it in errors and rules.
	void parse(const std::string& text, const std::string& file, Parsed& out);

	// "Plugin.esm:00ABCD" -> (lower-case plugin, local ID). False if malformed.
	bool parse_key(const std::string& key, std::string& plugin, uint32_t& local);

	// The rules of all files, by run-time form ID.
	struct Rules
	{
		Curve curve;
		Route route;
		std::unordered_map<uint32_t, LightRule> bases, refs, cells;
		std::unordered_map<std::string, float> glow, unlit;
		uint32_t dropped_unloaded = 0;   // rules for plugins not in the load order
		std::vector<std::string> ignored_globals;   // [Curve] / [Route] in a file that may not set them
		size_t files = 0;
		bool empty() const { return !curve.set && !route.set && bases.empty() && refs.empty() && cells.empty() &&
			glow.empty() && unlit.empty(); }
	};

	// Adds one parsed file in load order (later files override earlier ones,
	// rule by rule). `load_index`: lower-case plugin name -> its load index.
	// `globals`: the file may set [Curve] and [Route] (only the base game's
	// file, the one New Vegas RTX ships); other files' are listed in
	// ignored_globals.
	void merge(const Parsed& p, const std::unordered_map<std::string, uint32_t>& load_index, Rules& into, bool globals);

	// ---- Evaluation --------------------------------------------------------------

	struct LightIn
	{
		uint32_t ref_id = 0, base_id = 0, cell_id = 0;
		float radius = 0.0f;        // the static radius (first seen while lit)
		float diffuse[3] = {};      // the NiLight's colour, 0..1
		float dimmer = 1.0f;
		float ref_pos[3] = {};
		bool animated = false;      // the dimmer / colour may be an animation's
		bool cell_ok = false;       // the cell's [Cell] Expect holds (counted by the caller)
	};

	enum Applied : uint8_t { kCurve = 1, kBase = 2, kRef = 4, kCell = 8, kOffset = 16 };
	enum Failed : uint8_t { kFailBase = 1, kFailRef = 2, kFailCell = 4 };

	struct LightOut
	{
		float gain = 1.0f;
		float offset[3] = {};
		uint8_t applied = 0;        // Applied bits
		uint8_t failed = 0;         // Failed bits: a rule whose Expect did not match
		LightClass cls = LightClass::None;
		const LightRule* base = nullptr;
		const LightRule* ref = nullptr;
		const LightRule* cell = nullptr;
	};

	// Tolerances of the fingerprints (the files write positions and radii to
	// the unit, colours as 0-255 and fades to 0.001).
	constexpr float kPosTolerance = 2.0f;
	constexpr float kRadiusTolerance = 1.0f;
	constexpr float kColourTolerance = 2.0f;   // in 0..255 levels
	constexpr float kFadeTolerance = 0.01f;
	constexpr float kHueTolerance = 0.03f;      // animated lights: colour / its brightest channel

	bool base_matches(const Expect& e, const LightIn& l);
	bool ref_matches(const Expect& e, const LightIn& l);

	// The light's gain and offset. `cell_rules`: [Cell] rules are on.
	LightOut evaluate(const Rules& r, const LightIn& l, bool cell_rules);

	// The emissive factor of a surface: Anchor x (Scale) x the route's value x
	// the texture's Gain. `unlit`: the unlit route (else glow). `path`: the
	// texture's normalised path, or empty.
	float emissive_factor(const Rules& r, bool unlit, const std::string& path);

	// Lower case, '/' -> '\', no leading '\' or "data\", "textures\" prefixed.
	std::string normalise_texture_path(std::string p);
}
