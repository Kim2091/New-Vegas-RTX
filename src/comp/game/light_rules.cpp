#include "std_include.hpp"
#include "light_rules.hpp"

#include <cmath>
#include <cstdlib>

// See light_rules.hpp and docs/light-tuning.md.
namespace comp::game::light_rules
{
	namespace
	{
		std::string lower(std::string s)
		{
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}

		std::string trim(const std::string& s)
		{
			size_t a = 0, b = s.size();
			while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
			while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
			return s.substr(a, b - a);
		}

		std::vector<std::string> split(const std::string& s, char sep)
		{
			std::vector<std::string> out;
			size_t at = 0;
			while (at <= s.size())
			{
				const size_t e = (std::min)(s.find(sep, at), s.size());
				const std::string part = trim(s.substr(at, e - at));
				if (!part.empty()) out.push_back(part);
				at = e + 1;
			}
			return out;
		}

		// Whitespace-separated words.
		std::vector<std::string> words(const std::string& s)
		{
			std::vector<std::string> out;
			std::string cur;
			for (const char c : s)
			{
				if (c == ' ' || c == '\t')
				{
					if (!cur.empty()) out.push_back(std::move(cur));
					cur.clear();
				}
				else cur += c;
			}
			if (!cur.empty()) out.push_back(std::move(cur));
			return out;
		}

		bool to_float(const std::string& s, float& out)
		{
			if (s.empty()) return false;
			char* end = nullptr;
			const float v = std::strtof(s.c_str(), &end);
			if (end != s.c_str() + s.size() || !std::isfinite(v)) return false;
			out = v;
			return true;
		}

		bool to_hex(const std::string& s, uint32_t& out)
		{
			if (s.empty() || s.size() > 8) return false;
			char* end = nullptr;
			const unsigned long v = std::strtoul(s.c_str(), &end, 16);
			if (end != s.c_str() + s.size()) return false;
			out = static_cast<uint32_t>(v);
			return true;
		}

		bool floats(const std::string& s, char sep, float* out, size_t n)
		{
			const auto parts = split(s, sep);
			if (parts.size() != n) return false;
			for (size_t k = 0; k < n; k++)
				if (!to_float(parts[k], out[k])) return false;
			return true;
		}

		bool parse_expect(const std::string& v, Expect& e)
		{
			for (const auto& w : words(v))
			{
				const size_t c = w.find(':');
				if (c == std::string::npos) return false;
				const std::string k = lower(w.substr(0, c)), x = w.substr(c + 1);
				if (k == "radius") { if (!to_float(x, e.radius)) return false; e.has_radius = true; }
				else if (k == "fade") { if (!to_float(x, e.fade)) return false; e.has_fade = true; }
				else if (k == "pos") { if (!floats(x, ',', e.pos, 3)) return false; e.has_pos = true; }
				else if (k == "colour" || k == "color")
				{
					float c3[3];
					if (!floats(x, ',', c3, 3)) return false;
					for (int i = 0; i < 3; i++)
					{
						if (c3[i] < 0.0f || c3[i] > 255.0f) return false;
						e.colour[i] = static_cast<uint8_t>(c3[i] + 0.5f);
					}
					e.has_colour = true;
				}
				else if (k == "base")
				{
					if (!to_hex(x, e.base_local)) return false;
					e.base_local &= 0x00FFFFFFu;
					e.has_base = true;
				}
				else if (k == "lights")
				{
					float n;
					if (!to_float(x, n) || n < 0.0f) return false;
					e.lights = static_cast<uint32_t>(n);
					e.has_lights = true;
				}
				else return false;
			}
			return true;
		}

		bool parse_points(const std::string& v, std::vector<std::pair<float, float>>& out)
		{
			out.clear();
			for (const auto& w : words(v))
			{
				const size_t c = w.find(':');
				float r, g;
				if (c == std::string::npos || !to_float(w.substr(0, c), r) || !to_float(w.substr(c + 1), g) || r <= 0.0f ||
					g <= 0.0f)
					return false;
				out.emplace_back(r, g);
			}
			std::sort(out.begin(), out.end());
			for (size_t k = 1; k < out.size(); k++)
				if (out[k].first == out[k - 1].first) return false;
			return !out.empty();
		}

		enum class Sec { None, Skip, Curve, Route, Base, Ref, Cell, Glow, Unlit };
	}

	LightClass class_from_name(const std::string& name)
	{
		static const std::pair<const char*, LightClass> kNames[] = {
			{ "key", LightClass::Key }, { "lamp", LightClass::Lamp }, { "spot", LightClass::Spot },
			{ "fill", LightClass::Fill }, { "ambient", LightClass::Ambient }, { "kicker", LightClass::Kicker },
			{ "fire", LightClass::Fire }, { "fungus", LightClass::Fungus }, { "neon", LightClass::Neon },
			{ "other", LightClass::Other } };
		const std::string n = lower(trim(name));
		for (const auto& [s, c] : kNames)
			if (n == s) return c;
		return LightClass::None;
	}

	const char* class_name(LightClass c)
	{
		switch (c)
		{
		case LightClass::Key: return "key";
		case LightClass::Lamp: return "lamp";
		case LightClass::Spot: return "spot";
		case LightClass::Fill: return "fill";
		case LightClass::Ambient: return "ambient";
		case LightClass::Kicker: return "kicker";
		case LightClass::Fire: return "fire";
		case LightClass::Fungus: return "fungus";
		case LightClass::Neon: return "neon";
		case LightClass::Other: return "other";
		default: return "";
		}
	}

	bool group_from_name(const std::string& name, Group& out)
	{
		const std::string n = lower(trim(name));
		if (n == "keylamp") out = Group::KeyLamp;
		else if (n == "fillambkick") out = Group::FillAmbKick;
		else if (n == "rest") out = Group::Rest;
		else if (n == "emissives") out = Group::Emissives;
		else return false;
		return true;
	}

	const char* group_name(Group g)
	{
		switch (g)
		{
		case Group::KeyLamp: return "keylamp";
		case Group::FillAmbKick: return "fillambkick";
		case Group::Rest: return "rest";
		default: return "emissives";
		}
	}

	Group group_of(LightClass c)
	{
		switch (c)
		{
		case LightClass::Key: case LightClass::Lamp: case LightClass::Spot: return Group::KeyLamp;
		case LightClass::Fill: case LightClass::Ambient: case LightClass::Kicker: return Group::FillAmbKick;
		default: return Group::Rest;
		}
	}

	float Curve::at(float radius) const
	{
		if (points.empty() || !(radius > 0.0f)) return points.empty() ? 1.0f : points.front().second;
		if (radius <= points.front().first) return points.front().second;
		if (radius >= points.back().first) return points.back().second;
		for (size_t k = 1; k < points.size(); k++)
		{
			const auto& [r1, g1] = points[k];
			if (radius > r1) continue;
			const auto& [r0, g0] = points[k - 1];
			const float t = std::log(radius / r0) / std::log(r1 / r0);
			return std::exp(std::log(g0) + t * (std::log(g1) - std::log(g0)));
		}
		return points.back().second;
	}

	bool parse_key(const std::string& key, std::string& plugin, uint32_t& local)
	{
		const size_t c = key.rfind(':');
		if (c == std::string::npos || c == 0) return false;
		plugin = lower(trim(key.substr(0, c)));
		if (!to_hex(trim(key.substr(c + 1)), local)) return false;
		local &= 0x00FFFFFFu;
		return !plugin.empty();
	}

	std::string normalise_texture_path(std::string p)
	{
		p = lower(trim(p));
		for (char& c : p)
			if (c == '/') c = '\\';
		while (!p.empty() && p.front() == '\\') p.erase(0, 1);
		if (p.rfind("data\\", 0) == 0) p.erase(0, 5);
		if (p.rfind("textures\\", 0) != 0) p = "textures\\" + p;
		return p;
	}

	void parse(const std::string& text, const std::string& file, Parsed& out)
	{
		Sec sec = Sec::None;
		LightRule* rule = nullptr;
		std::string tex;
		int line_no = 0;
		auto err = [&](const std::string& what) { out.errors.push_back(std::format("{} line {}: {}", file, line_no, what)); };
		size_t at = 0;
		while (at < text.size())
		{
			const size_t e = (std::min)(text.find('\n', at), text.size());
			std::string line = trim(text.substr(at, e - at));
			at = e + 1;
			line_no++;
			if (line.empty() || line[0] == ';' || line[0] == '#') continue;
			if (line.front() == '[')
			{
				rule = nullptr;
				sec = Sec::Skip;
				if (line.back() != ']') { err("a section header without ']'"); continue; }
				const std::string body = trim(line.substr(1, line.size() - 2));
				const size_t sp = body.find(' ');
				const std::string kind = lower(body.substr(0, sp));
				const std::string arg = sp == std::string::npos ? "" : trim(body.substr(sp + 1));
				if (kind == "curve" && arg.empty()) { sec = Sec::Curve; out.curve.set = true; out.curve.file = file; }
				else if (kind == "route" && arg.empty()) { sec = Sec::Route; out.route.set = true; out.route.file = file; }
				else if (kind == "base" || kind == "ref" || kind == "cell")
				{
					std::string plugin;
					uint32_t local = 0;
					if (!parse_key(arg, plugin, local)) { err("bad key '" + arg + "'"); continue; }
					auto& m = kind == "base" ? out.bases : kind == "ref" ? out.refs : out.cells;
					rule = &m[{ plugin, local }];
					*rule = LightRule{};
					rule->file = file;
					sec = kind == "base" ? Sec::Base : kind == "ref" ? Sec::Ref : Sec::Cell;
				}
				else if (kind == "glow" || kind == "unlit")
				{
					if (arg.empty()) { err("a texture section without a path"); continue; }
					tex = normalise_texture_path(arg);
					sec = kind == "glow" ? Sec::Glow : Sec::Unlit;
					(sec == Sec::Glow ? out.glow : out.unlit)[tex] = 1.0f;
				}
				else err("unknown section [" + body + "]");
				continue;
			}
			const size_t eq = line.find('=');
			if (eq == std::string::npos) { err("not key=value"); continue; }
			const std::string k = lower(trim(line.substr(0, eq)));
			const std::string v = trim(line.substr(eq + 1));
			float f = 0.0f;
			switch (sec)
			{
			case Sec::None:
				err("a key outside a section");
				break;
			case Sec::Skip:
				break;
			case Sec::Curve:
				if (k == "scale") { if (!to_float(v, f) || f <= 0.0f) err("bad Scale"); else out.curve.scale = f; }
				else if (k == "points") { if (!parse_points(v, out.curve.points)) err("bad Points"); }
				else err("unknown key " + k);
				break;
			case Sec::Route:
				if (k == "anchor" || k == "glow" || k == "unlit")
				{
					if (!to_float(v, f) || f < 0.0f) { err("bad " + k); break; }
					(k == "anchor" ? out.route.anchor : k == "glow" ? out.route.glow : out.route.unlit) = f;
				}
				else if (k == "followscale") out.route.follow_scale = v != "0";
				else err("unknown key " + k);
				break;
			case Sec::Base: case Sec::Ref: case Sec::Cell:
				if (!rule) break;
				if (k == "gain") { if (!to_float(v, f) || f < 0.0f) err("bad Gain"); else rule->gain = f; }
				else if (k == "expect") { if (!parse_expect(v, rule->expect)) { err("bad Expect"); rule->expect = Expect{}; rule->gain = 1.0f; } }
				else if (k == "class" && sec == Sec::Base)
				{
					rule->cls = class_from_name(v);
					if (rule->cls == LightClass::None) err("unknown Class " + v);
				}
				else if (k == "offset" && sec == Sec::Ref)
				{
					if (!floats(v, ',', rule->offset, 3)) err("bad Offset");
					else rule->has_offset = true;
				}
				else if (k == "lamp" && sec == Sec::Ref) rule->lamp = v;
				else err("unknown key " + k);
				break;
			case Sec::Glow: case Sec::Unlit:
				if (k == "gain") { if (!to_float(v, f) || f < 0.0f) err("bad Gain"); else (sec == Sec::Glow ? out.glow : out.unlit)[tex] = f; }
				else err("unknown key " + k);
				break;
			}
		}
		// A [Curve] without usable Points would leave Scale alone on every
		// light: no curve at all.
		if (out.curve.set && out.curve.points.empty())
		{
			out.errors.push_back(std::format("{}: [Curve] has no usable Points: the curve is not used", file));
			out.curve = Curve{};
		}
		// A rule whose Expect line was bad keeps no fingerprint; one that names
		// none at all would apply to anything a mod put at that ID: both are
		// dropped rather than guessed.
		for (auto* m : { &out.bases, &out.refs, &out.cells })
			for (auto it = m->begin(); it != m->end();)
			{
				const Expect& x = it->second.expect;
				const bool any = x.has_radius || x.has_colour || x.has_fade || x.has_pos || x.has_base || x.has_lights;
				if (!any)
				{
					out.errors.push_back(std::format("{}: rule {}:{:06X} has no Expect: not used", file, it->first.first,
						it->first.second));
					it = m->erase(it);
				}
				else ++it;
			}
	}

	void merge(const Parsed& p, const std::unordered_map<std::string, uint32_t>& load_index, Rules& into, bool globals)
	{
		into.files++;
		if (globals)
		{
			if (p.curve.set) into.curve = p.curve;
			if (p.route.set) into.route = p.route;
		}
		else
		{
			if (p.curve.set) into.ignored_globals.push_back(p.curve.file + " [Curve]");
			if (p.route.set) into.ignored_globals.push_back(p.route.file + " [Route]");
		}
		auto add = [&](const std::map<std::pair<std::string, uint32_t>, LightRule>& from,
			std::unordered_map<uint32_t, LightRule>& to) {
			for (const auto& [key, rule] : from)
			{
				const auto it = load_index.find(key.first);
				if (it == load_index.end() || it->second > 0xFE) { into.dropped_unloaded++; continue; }
				to[(it->second << 24) | key.second] = rule;
			}
		};
		add(p.bases, into.bases);
		add(p.refs, into.refs);
		add(p.cells, into.cells);
		for (const auto& [t, g] : p.glow) into.glow[t] = g;
		for (const auto& [t, g] : p.unlit) into.unlit[t] = g;
	}

	bool base_matches(const Expect& e, const LightIn& l)
	{
		// An animated light's colour and dimmer move with its animation; its
		// hue doesn't: the colour is compared normalised to its brightest
		// channel, and the fade is not compared.
		if (l.animated)
		{
			if (!e.has_colour) return true;
			const float lm = (std::max)({ l.diffuse[0], l.diffuse[1], l.diffuse[2] });
			const float em = static_cast<float>((std::max)({ e.colour[0], e.colour[1], e.colour[2] }));
			if (!(lm > 0.0f) || !(em > 0.0f)) return lm <= 0.0f && em <= 0.0f;
			for (int k = 0; k < 3; k++)
				if (std::fabs(l.diffuse[k] / lm - static_cast<float>(e.colour[k]) / em) > kHueTolerance) return false;
			return true;
		}
		if (e.has_colour)
			for (int k = 0; k < 3; k++)
				if (std::fabs(l.diffuse[k] * 255.0f - static_cast<float>(e.colour[k])) > kColourTolerance) return false;
		if (e.has_fade && std::fabs(l.dimmer - e.fade) > kFadeTolerance) return false;
		return true;
	}

	bool ref_matches(const Expect& e, const LightIn& l)
	{
		if (e.has_base && (l.base_id & 0x00FFFFFFu) != e.base_local) return false;
		if (e.has_pos)
			for (int k = 0; k < 3; k++)
				if (std::fabs(l.ref_pos[k] - e.pos[k]) > kPosTolerance) return false;
		if (e.has_radius && std::fabs(l.radius - e.radius) > kRadiusTolerance) return false;
		return true;
	}

	LightOut evaluate(const Rules& r, const LightIn& l, bool cell_rules)
	{
		LightOut o;
		if (r.curve.set)
		{
			o.gain = r.curve.at(l.radius) * r.curve.scale;
			o.applied |= kCurve;
		}
		if (const auto it = r.bases.find(l.base_id); l.base_id && it != r.bases.end())
		{
			if (base_matches(it->second.expect, l))
			{
				o.base = &it->second;
				o.cls = it->second.cls;
				o.gain *= it->second.gain;
				o.applied |= kBase;
			}
			else o.failed |= kFailBase;
		}
		// Run-time references (FF) carry no file's rules.
		if (const auto it = r.refs.find(l.ref_id); l.ref_id && (l.ref_id >> 24) != 0xFF && it != r.refs.end())
		{
			if (ref_matches(it->second.expect, l))
			{
				o.ref = &it->second;
				// A changed base (its fingerprint failed) makes the reference's
				// gain, a cap fitted to the old light, meaningless; the offset
				// is about the lamp mesh and stays.
				if (!(o.failed & kFailBase)) o.gain *= it->second.gain;
				o.applied |= kRef;
				if (it->second.has_offset)
				{
					std::memcpy(o.offset, it->second.offset, sizeof(o.offset));
					o.applied |= kOffset;
				}
			}
			else o.failed |= kFailRef;
		}
		if (cell_rules)
			if (const auto it = r.cells.find(l.cell_id); l.cell_id && it != r.cells.end())
			{
				if (l.cell_ok)
				{
					o.cell = &it->second;
					o.gain *= it->second.gain;
					o.applied |= kCell;
				}
				else o.failed |= kFailCell;
			}
		return o;
	}

	float emissive_factor(const Rules& r, bool unlit, const std::string& path)
	{
		float f = 1.0f;
		if (r.route.set)
			f = r.route.anchor * (r.route.follow_scale && r.curve.set ? r.curve.scale : 1.0f) *
				(unlit ? r.route.unlit : r.route.glow);
		if (!path.empty())
		{
			const auto& m = unlit ? r.unlit : r.glow;
			if (const auto it = m.find(path); it != m.end()) f *= it->second;
		}
		return f;
	}
}
