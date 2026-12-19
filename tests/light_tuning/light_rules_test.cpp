// Standalone test of comp/game/light_rules.cpp: parsing, merging by load
// order, the fingerprints and the gain of a light. CPU only; built by
// build_test.sh (Linux) or build_test.bat (MSVC), not part of the DLLs.
// With arguments: each file is also parsed and must give no errors (the
// generated files of the tools, deploy/testrun-fnv/tools/lighting).
// Exit code: the number of failed checks.

#include "std_include.hpp"
#include "comp/game/light_rules.hpp"

#include <fstream>
#include <sstream>

namespace lr = comp::game::light_rules;

namespace
{
	int g_failed = 0;

	void check(bool ok, const std::string& what)
	{
		std::printf("%s %s\n", ok ? "  ok  " : "FAILED", what.c_str());
		if (!ok) g_failed++;
	}

	bool near(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }

	const char* kLights = R"(; generated
[Curve]
Scale=0.5
Points=100:1.0 400:4.0

[Base FalloutNV.esm:0695BE]
; BasementLightFillWarm
Class=fill
Expect=radius:200 colour:177,163,112 fade:1.250
Gain=0.8

[Ref FalloutNV.esm:0A46BC]
Expect=base:0695BE pos:4379,-1500,15386 radius:436
Gain=0.5
Offset=0.0,0.0,-12.0
Lamp=Dungeons\Office\Lights\OffRmLight01.NIF

[Ref FalloutNV.esm:000001]
Gain=3

[Cell FalloutNV.esm:11641C]
Expect=lights:2
Gain=1.5

[Base Missing.esp:000800]
Class=key
Expect=colour:1,2,3

[Bogus]
Gain=2
Points=nonsense
)";

	const char* kEmissive = R"([Route]
Anchor=0.8117
FollowScale=1
Glow=1.0
Unlit=0.5

[Glow Textures/Clutter/VaultLamp01_g.dds]
Gain=0.25
)";

	lr::LightIn fill_light()
	{
		lr::LightIn l;
		l.ref_id = 0x000A46BC;
		l.base_id = 0x000695BE;
		l.cell_id = 0x0011641C;
		l.radius = 200.0f;
		l.diffuse[0] = 177.0f / 255.0f;
		l.diffuse[1] = 163.0f / 255.0f;
		l.diffuse[2] = 112.0f / 255.0f;
		l.dimmer = 1.25f;
		l.ref_pos[0] = 4379.4f;
		l.ref_pos[1] = -1500.2f;
		l.ref_pos[2] = 15386.0f;
		return l;
	}
}

int main(int argc, char** argv)
{
	// ---- Parsing ----
	lr::Parsed p;
	lr::parse(kLights, "FalloutNV.esm.ini", p);
	check(p.curve.set && near(p.curve.scale, 0.5f) && p.curve.points.size() == 2, "curve parsed");
	check(p.bases.size() == 2, "two base rules (one for a plugin not loaded)");
	check(p.refs.size() == 1, "the ref rule without Expect is dropped");
	check(p.cells.size() == 1, "cell rule parsed");
	const auto& base = p.bases.at({ "falloutnv.esm", 0x0695BE });
	check(base.cls == lr::LightClass::Fill && near(base.gain, 0.8f) && base.expect.has_colour &&
		base.expect.colour[0] == 177 && near(base.expect.fade, 1.25f), "base rule fields");
	const auto& ref = p.refs.at({ "falloutnv.esm", 0x0A46BC });
	check(ref.has_offset && near(ref.offset[2], -12.0f) && ref.expect.has_base && ref.expect.base_local == 0x0695BE &&
		ref.lamp == "Dungeons\\Office\\Lights\\OffRmLight01.NIF", "ref rule fields");
	check(!p.errors.empty(), "errors reported for the bad section and the rule without Expect");

	std::string plugin;
	uint32_t local = 0;
	check(lr::parse_key("FalloutNV.esm:FF0695BE", plugin, local) && plugin == "falloutnv.esm" && local == 0x0695BE,
		"key: the load index is ignored");
	check(!lr::parse_key("FalloutNV.esm", plugin, local) && !lr::parse_key("x:zz", plugin, local), "bad keys refused");

	// ---- Curve ----
	check(near(p.curve.at(50.0f), 1.0f) && near(p.curve.at(1000.0f), 4.0f), "curve flat past the ends");
	check(near(p.curve.at(200.0f), 2.0f, 1e-3f), "curve log-log interpolation (200 between 100:1 and 400:4 -> 2)");

	// ---- Merge with a load order ----
	lr::Parsed e;
	lr::parse(kEmissive, "FalloutNV.esm.ini", e);
	check(e.errors.empty(), "emissive file parses cleanly");
	check(e.glow.count("textures\\clutter\\vaultlamp01_g.dds") == 1, "texture path normalised");
	std::unordered_map<std::string, uint32_t> index = { { "falloutnv.esm", 0 }, { "deadmoney.esm", 1 } };
	lr::Rules r;
	lr::merge(p, index, r, true);
	lr::merge(e, index, r, true);
	check(r.bases.count(0x000695BE) && r.refs.count(0x000A46BC) && r.cells.count(0x0011641C), "rules keyed by form ID");
	check(r.dropped_unloaded == 1, "rule for a plugin not loaded dropped");

	// A later plugin overrides a rule (a patch for a mod).
	lr::Parsed later;
	lr::parse("[Base FalloutNV.esm:0695BE]\nExpect=fade:1.25\nGain=2\n", "Patch.esp.ini", later);
	lr::Rules r2 = r;
	lr::merge(later, index, r2, false);
	check(near(r2.bases.at(0x000695BE).gain, 2.0f) && r2.curve.set, "later file overrides a rule, curve kept");

	// Only the base game's file sets the global curve and route.
	lr::Parsed mod;
	lr::parse("[Curve]\nScale=9\nPoints=100:1\n[Route]\nAnchor=3\n", "Mod.esp.ini", mod);
	lr::Rules r3 = r;
	lr::merge(mod, index, r3, false);
	check(near(r3.curve.scale, 0.5f) && near(r3.route.anchor, 0.8117f) && r3.ignored_globals.size() == 2,
		"a mod's [Curve] / [Route] are ignored and listed");

	// A [Curve] whose Points don't parse is no curve (not Scale alone).
	lr::Parsed bad;
	lr::parse("[Curve]\nScale=0.6\nPoints=100:x\n", "Bad.ini", bad);
	check(!bad.curve.set && !bad.errors.empty(), "bad Points: the curve is unset");
	lr::Parsed nopts;
	lr::parse("[Curve]\nScale=0.6\n", "NoPoints.ini", nopts);
	check(!nopts.curve.set, "no Points: the curve is unset");

	// ---- Evaluation ----
	lr::LightIn l = fill_light();
	l.radius = 436.0f;   // the ref's Expect radius
	auto o = lr::evaluate(r, l, false);
	const float want = r.curve.at(436.0f) * 0.5f * 0.8f * 0.5f;
	check(near(o.gain, want) && (o.applied & lr::kCurve) && (o.applied & lr::kBase) && (o.applied & lr::kRef) &&
		(o.applied & lr::kOffset) && !o.failed, "gain = curve x scale x base x ref, with the offset");
	check(o.cls == lr::LightClass::Fill && lr::group_of(o.cls) == lr::Group::FillAmbKick, "class and group");

	lr::LightIn moved = l;
	moved.ref_pos[0] += 10.0f;
	o = lr::evaluate(r, moved, false);
	check(!(o.applied & lr::kRef) && (o.failed & lr::kFailRef) && !(o.applied & lr::kOffset),
		"ref fingerprint: a moved reference loses its rule");

	lr::LightIn recoloured = l;
	recoloured.diffuse[0] = 1.0f;
	o = lr::evaluate(r, recoloured, false);
	check(!(o.applied & lr::kBase) && (o.failed & lr::kFailBase), "base fingerprint: a recoloured base loses its rule");
	recoloured.animated = true;
	o = lr::evaluate(r, recoloured, false);
	check(!(o.applied & lr::kBase) && (o.failed & lr::kFailBase), "an animated light is fingerprinted by its hue");
	lr::LightIn dimmed = l;
	dimmed.animated = true;
	for (float& c : dimmed.diffuse) c *= 0.4f;
	dimmed.dimmer = 0.3f;
	o = lr::evaluate(r, dimmed, false);
	check((o.applied & lr::kBase) != 0, "an animated light's brightness and fade are not checked");

	// A changed base drops the reference's gain (a cap fitted to the old light), keeps its offset.
	lr::LightIn changed = recoloured;
	changed.animated = false;
	o = lr::evaluate(r, changed, false);
	check((o.failed & lr::kFailBase) && (o.applied & lr::kRef) && (o.applied & lr::kOffset) &&
		near(o.gain, r.curve.at(436.0f) * 0.5f), "base fingerprint failed: no ref gain, offset kept");

	lr::LightIn ff = l;
	ff.ref_id = 0xFF0A46BC;
	o = lr::evaluate(r, ff, false);
	check(!(o.applied & lr::kRef) && (o.applied & lr::kBase), "run-time reference: base and curve only");

	lr::LightIn dlc = l;
	dlc.ref_id = 0x01000ABC;
	dlc.base_id = 0x01000DEF;
	o = lr::evaluate(r, dlc, false);
	check(o.applied == lr::kCurve && near(o.gain, r.curve.at(436.0f) * 0.5f), "a DLC light without rules: curve only");

	o = lr::evaluate(r, l, true);
	check((o.failed & lr::kFailCell) && !(o.applied & lr::kCell), "cell rule needs its Expect to hold");
	l.cell_ok = true;
	o = lr::evaluate(r, l, true);
	check((o.applied & lr::kCell) && near(o.gain, want * 1.5f), "cell rule applied when on and matched");
	o = lr::evaluate(r, l, false);
	check(!(o.applied & lr::kCell) && !(o.failed & lr::kFailCell), "cell rules off by default");

	// ---- Emissive ----
	const float anchor = 0.8117f * 0.5f;
	check(near(lr::emissive_factor(r, false, ""), anchor), "glow route = anchor x scale");
	check(near(lr::emissive_factor(r, true, ""), anchor * 0.5f), "unlit route value");
	check(near(lr::emissive_factor(r, false, "textures\\clutter\\vaultlamp01_g.dds"), anchor * 0.25f), "texture gain");
	check(near(lr::emissive_factor(r, true, "textures\\clutter\\vaultlamp01_g.dds"), anchor * 0.5f),
		"a glow texture rule doesn't touch the unlit route");
	lr::Rules none;
	check(near(lr::emissive_factor(none, false, "x"), 1.0f), "no files: factor 1");

	// ---- Names ----
	lr::Group g;
	check(lr::group_from_name("KeyLamp", g) && g == lr::Group::KeyLamp && lr::group_from_name("emissives", g) &&
		!lr::group_from_name("all", g), "group names");
	check(lr::class_from_name("Fungus") == lr::LightClass::Fungus && lr::class_from_name("x") == lr::LightClass::None,
		"class names");
	check(lr::normalise_texture_path("/Data/Textures/A/B.DDS") == "textures\\a\\b.dds" &&
		lr::normalise_texture_path("a\\b.dds") == "textures\\a\\b.dds", "texture path forms");

	for (int a = 1; a < argc; a++)
	{
		std::ifstream f(argv[a], std::ios::binary);
		std::stringstream ss;
		ss << f.rdbuf();
		lr::Parsed fp;
		lr::parse(ss.str(), argv[a], fp);
		for (const auto& x : fp.errors) std::printf("        %s\n", x.c_str());
		check(f.good() && fp.errors.empty(), std::format("{}: {} base, {} ref, {} cell, {} texture rules, curve {}, route {}",
			argv[a], fp.bases.size(), fp.refs.size(), fp.cells.size(), fp.glow.size() + fp.unlit.size(), fp.curve.set,
			fp.route.set));
	}

	std::printf("%s: %d failed\n", g_failed ? "FAILED" : "passed", g_failed);
	return g_failed;
}
