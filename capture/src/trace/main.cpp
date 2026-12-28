// Render trace: a d3d9.dll that watches, and for Fallout: New Vegas only puts the camera position back into the
// view matrix (fnv.cpp). It loads the Remix bridge client (d3d9_remix.dll next to
// this DLL) or, without one, the system d3d9.dll, patches a few device methods to count and log, and
// changes nothing else the game sees. Report: <exe name>_trace.log next to the game's exe.
// See docs/how-it-works.md.
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <intrin.h>
#include "../framecap/recorder.hpp"
#include "../hooks/slot_table.hpp"
#include "../report/report.hpp"
#include "fnv.hpp"
#include "frame_times.hpp"
#include "precomp.hpp"

namespace
{
	// ---------------------------------------------------------------- log
	FILE* g_log = nullptr;
	FrameTimes g_frame_times;
	std::recursive_mutex g_mtx;

	void logf(const char* fmt, ...)
	{
		if (!g_log) return;
		va_list a;
		va_start(a, fmt);
		vfprintf(g_log, fmt, a);
		va_end(a);
	}

	std::wstring exe_dir()
	{
		wchar_t p[MAX_PATH];
		GetModuleFileNameW(nullptr, p, MAX_PATH);
		std::wstring s = p;
		return s.substr(0, s.find_last_of(L"\\/") + 1);
	}

	// ---------------------------------------------------------------- names
	const char* kNames[] = {
		"SkinMatrices", "ObjectToClipSpaceMatrix", "ObjectToWorldSpaceMatrix", "WorldToClipSpaceMatrix",
		"WorldSpaceCameraPosition", "doFourBoneSkinning", "morphWeights", "LocalToClipSpaceMatrix",
		"ViewToClipSpaceMatrix", "ViewToWorldSpaceMatrix", "DisplayToWorldSpaceMatrix", "InstacedModelOffsetMatrix",
		"instancePositions", "instanceOrientsAndHighlight", "FogParams", "PrecipitationFogParams", "DiffuseUVSelector",
		"DiffuseUVScale", "VertexLightDirections", "VertexLightColors", "WorldToLightSpaceMatrix",
		"LocalToLightSpaceMatrix", "MinspecHorizonColor", "SpecularUVScale", "SpecularUVSelector", "GameTimeData",
		"NormalUVScale", "NormalMapUVSelector", "InteriorPrecipitationFogParams", "LightmapSizeParameters", "SeaLevel",
		"LightMapXform", "LampColor", "ShaderDayNightParameters", "StiltedFoundationTopHeight", "GlobalWeatherParams",
		"Births", "ForceVector", "TimelineLength", "PositionTweak", "UVScrollSpeed", "TextureSpeedScale",
		"ObjectWeatherParams", "WaterColorTint", "TreeLocations", "TreeLightDirections", "TreeLightColors",
		"WindMatrices", "TerrainNormals", "ExteriorLightData", "UVScales", "LeafRockRustleRotations",
		"CutoutValidHeights", "TerrainGeomorphDistances", "TerrainChunkTranslation", "renderPickId", "kMaxSnowDepth",
		"posScale", "VertexAnimBlendWeights", "WindStrength", "BillboardLodLimits", "ReflectionPass",
		"thumbnailViewportAdjust", "DeformerOffset", "BouncePower", "RippleHeights", "kFinOffsets", "forceWallUpDown",
		"SizeScaleStart", "SizeScaleEnd", "VisibleOnlyAtNight", "OverrideVelocity", "OverrideFactor",
		"FramesPerSecond", "FramesRandomStartFactor", "FrameData", "LightScalars", "PlatformOffsetFactor",
		"normalTexMapping", "DynamicParticleJetRateControl", "LifetimeSecondsOverride", "SeaMurkScale",
		"TreeRandomFactors", "CounterMatrixRow1", "CounterMatrixRow2" };
	std::unordered_map<uint32_t, const char*> g_name_of;

	std::string name_str(uint32_t h)
	{
		auto it = g_name_of.find(h);
		if (it != g_name_of.end()) return it->second;
		char b[16];
		snprintf(b, sizeof b, "?%08x", h);
		return b;
	}

	uint32_t H(const char* n) { return precomp::name_hash(n); }

	// ---------------------------------------------------------------- families
	enum Family : uint8_t
	{
		F_NoVS, F_Unknown, F_Object, F_Skinned, F_Morph, F_MorphSkinned, F_Instanced, F_Particle, F_Tree, F_Terrain,
		F_LightSpace, F_Pick, F_Other, F_Count
	};
	const char* kFamily[F_Count] = { "no-vs(ffp)", "not-in-db", "object", "skinned", "morph", "morph+skin",
		"instanced", "particle", "tree/wind", "terrain", "lightspace", "pick", "other" };

	Family classify(const precomp::VsLayout* l)
	{
		if (!l) return F_Unknown;
		auto has = [&](const char* n) { return l->find(H(n)) != nullptr; };
		if (has("renderPickId")) return F_Pick;
		const bool skin = has("SkinMatrices");
		if (has("morphWeights")) return skin ? F_MorphSkinned : F_Morph;
		if (has("InstacedModelOffsetMatrix") || has("instancePositions")) return F_Instanced;
		if (has("Births")) return F_Particle;
		if (has("TreeLocations") || has("WindMatrices") || has("LeafRockRustleRotations")) return F_Tree;
		if (has("TerrainGeomorphDistances") || has("TerrainChunkTranslation")) return F_Terrain;
		if (skin) return F_Skinned;
		const bool clip = has("ObjectToClipSpaceMatrix") || has("WorldToClipSpaceMatrix") ||
			has("LocalToClipSpaceMatrix") || has("ViewToClipSpaceMatrix");
		if (!clip && (has("WorldToLightSpaceMatrix") || has("LocalToLightSpaceMatrix"))) return F_LightSpace;
		if (has("ObjectToWorldSpaceMatrix")) return F_Object;
		return F_Other;
	}

	// ---------------------------------------------------------------- state
	precomp::Database g_db;
	struct VsInfo { const precomp::VsLayout* layout; Family family; uint32_t version; uint64_t hash; };
	std::unordered_map<void*, VsInfo> g_vs;
	struct VsCounts { uint32_t created = 0, in_db = 0, missing = 0, sm1 = 0; } g_vs_counts;
	uint32_t g_missing_logged = 0;

	float g_c[256][4] = {};
	BOOL g_b[16] = {};
	const VsInfo* g_cur_vs = nullptr;
	void* g_vb0 = nullptr;
	UINT g_vb0_off = 0, g_vb0_stride = 0;
	void* g_ib = nullptr;
	bool g_freq_instancing = false;
	bool g_target_dirty = true;
	bool g_state_dirty = true;   // a state block was applied: re-read the shadowed state at the next draw

	struct Segment
	{
		void* rt = nullptr; UINT w = 0, h = 0; D3DFORMAT fmt = D3DFMT_UNKNOWN;
		void* ds = nullptr; UINT dw = 0, dh = 0;
		uint32_t draws = 0, prims = 0, clears = 0, stretch = 0;
		uint32_t fam[F_Count] = {};
	};
	std::vector<Segment> g_segs;
	UINT g_bb_w = 0, g_bb_h = 0;

	// Per-draw constant change tracking, keyed by draw (shader, buffers, range, nth time this frame).
	struct DrawRec { uint32_t n = 0; uint32_t h[48]; };
	std::unordered_map<uint64_t, DrawRec> g_prev, g_cur;
	std::unordered_map<uint64_t, uint32_t> g_occ;     // base key -> draws this frame
	struct Pair { uint64_t seen = 0, changed = 0; };
	std::unordered_map<uint64_t, Pair> g_param_change;   // (family << 32 | name) -> counts

	struct Window
	{
		uint32_t frames = 0;
		uint64_t draws[F_Count] = {}, prims[F_Count] = {};
		uint64_t matched[F_Count] = {}, fresh[F_Count] = {};      // draw key seen last frame or not
		uint64_t lookalike[F_Count] = {};                          // draws sharing a mesh range with another this frame
		uint64_t up_draws = 0, freq_draws = 0, freq_calls = 0, stretch = 0, sb_apply = 0, sb_reread = 0;
		uint64_t vb_lock[2][4] = {}, ib_lock[2][4] = {};           // [static, dynamic][locks, discard, nooverwrite, readonly]
		uint64_t vb_lock_bytes[2] = {}, ib_lock_bytes[2] = {};
		uint32_t max_segments = 0;
	} g_win;
	uint64_t g_frame = 0;
	bool g_dumping = false, g_key_down = false;
	uint32_t g_dump_frames = 0;   // frames still to be dumped
	std::wstring g_trigger_path;
	std::wstring g_skip_path;
	bool g_keys = false;          // F10 and F11 write dumps only for someone who asked for the keys
	// Whether every draw call is watched, for the report, the dumps, the skip list and the frame recorder. It costs time in
	// every call and memory for a copy of every dynamic buffer, so a game that is only played goes without it.
	bool g_watch = true;
	std::vector<uint64_t> g_skip_vs;  // vertex shaders whose draws are left out, from <trace name>_skip.txt
	uint32_t g_dump_lines = 0;

	HMODULE g_real = nullptr;     // the module every export goes to: the Remix bridge client or the system d3d9.dll
	HMODULE g_system = nullptr;   // the system d3d9.dll, for exports the bridge client does not have
	std::wstring trace_name();

	// ---------------------------------------------------------------- originals
	hooks::SlotTable g_slots;
#define ORIG(obj, name) g_slots.original(&(obj)->lpVtbl->name)
#define PATCH(obj, name, fn) g_slots.patch(&(obj)->lpVtbl->name, &fn)

	// ---------------------------------------------------------------- helpers
	uint64_t mix(uint64_t h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h; }

	uint32_t hash_regs(uint16_t reg, uint16_t count, bool is_bool)
	{
		uint32_t h = 0x811c9dc5u;
		if (is_bool)
		{
			for (uint16_t r = reg; r < reg + count && r < 16; ++r) { h ^= static_cast<uint32_t>(g_b[r]); h *= 0x01000193u; }
			return h;
		}
		const auto* p = reinterpret_cast<const uint8_t*>(&g_c[0][0]);
		for (uint32_t i = reg * 16u; i < (std::min)(256u, static_cast<uint32_t>(reg + count)) * 16u; ++i)
		{
			h ^= p[i];
			h *= 0x01000193u;
		}
		return h;
	}

	void describe_surface(IDirect3DSurface9* s, UINT& w, UINT& h, D3DFORMAT* fmt)
	{
		D3DSURFACE_DESC d{};
		if (s && SUCCEEDED(IDirect3DSurface9_GetDesc(s, &d))) { w = d.Width; h = d.Height; if (fmt) *fmt = d.Format; }
	}

	Segment& current_segment(IDirect3DDevice9* dev)
	{
		if (g_target_dirty || g_segs.empty())
		{
			g_target_dirty = false;
			IDirect3DSurface9* rt = nullptr;
			IDirect3DSurface9* ds = nullptr;
			IDirect3DDevice9_GetRenderTarget(dev, 0, &rt);
			IDirect3DDevice9_GetDepthStencilSurface(dev, &ds);
			if (g_segs.empty() || g_segs.back().rt != rt || g_segs.back().ds != ds)
			{
				Segment s;
				s.rt = rt;
				s.ds = ds;
				describe_surface(rt, s.w, s.h, &s.fmt);
				describe_surface(ds, s.dw, s.dh, nullptr);
				g_segs.push_back(s);
			}
			if (rt) IDirect3DSurface9_Release(rt);
			if (ds) IDirect3DSurface9_Release(ds);
		}
		return g_segs.back();
	}

	// After IDirect3DStateBlock9::Apply the device's shader, constants, buffers and targets may differ from what
	// the setters showed us, so they are read back from the device once.
	void reread_state(IDirect3DDevice9* dev)
	{
		g_state_dirty = false;
		g_target_dirty = true;
		g_win.sb_reread++;
		IDirect3DVertexShader9* vs = nullptr;
		IDirect3DDevice9_GetVertexShader(dev, &vs);
		const auto it = g_vs.find(vs);
		g_cur_vs = it != g_vs.end() ? &it->second : nullptr;
		if (vs) IDirect3DVertexShader9_Release(vs);
		IDirect3DVertexBuffer9* vb = nullptr;
		UINT off = 0, stride = 0;
		IDirect3DDevice9_GetStreamSource(dev, 0, &vb, &off, &stride);
		g_vb0 = vb; g_vb0_off = off; g_vb0_stride = stride;
		if (vb) IDirect3DVertexBuffer9_Release(vb);
		IDirect3DIndexBuffer9* ib = nullptr;
		IDirect3DDevice9_GetIndices(dev, &ib);
		g_ib = ib;
		if (ib) IDirect3DIndexBuffer9_Release(ib);
		IDirect3DDevice9_GetVertexShaderConstantF(dev, 0, &g_c[0][0], 256);
		IDirect3DDevice9_GetVertexShaderConstantB(dev, 0, g_b, 16);
	}

	void on_draw(IDirect3DDevice9* dev, UINT prims, uint64_t range_key, bool up)
	{
		std::lock_guard lock(g_mtx);
		if (g_state_dirty) reread_state(dev);
		Segment& seg = current_segment(dev);
		const Family fam = g_cur_vs ? g_cur_vs->family : F_NoVS;
		seg.draws++;
		seg.prims += prims;
		seg.fam[fam]++;
		g_win.draws[fam]++;
		g_win.prims[fam] += prims;
		if (up) g_win.up_draws++;
		if (g_freq_instancing) g_win.freq_draws++;

		uint64_t base = mix(mix(reinterpret_cast<uintptr_t>(g_cur_vs), reinterpret_cast<uintptr_t>(g_vb0)), g_vb0_off);
		base = mix(mix(base, reinterpret_cast<uintptr_t>(g_ib)), range_key);
		const uint32_t occ = g_occ[base]++;
		if (occ == 1) g_win.lookalike[fam] += 2;
		else if (occ > 1) g_win.lookalike[fam]++;
		const uint64_t key = mix(base, occ);

		const precomp::VsLayout* l = g_cur_vs ? g_cur_vs->layout : nullptr;
		DrawRec rec;
		if (l)
		{
			rec.n = static_cast<uint32_t>((std::min)(l->params.size(), size_t{ 48 }));
			for (uint32_t i = 0; i < rec.n; ++i)
			{
				const auto& p = l->params[i];
				rec.h[i] = hash_regs(p.reg, p.count, (p.type & 0x3f00) == 0x1000);
			}
		}
		const auto it = g_prev.find(key);
		if (it != g_prev.end())
		{
			g_win.matched[fam]++;
			if (l && it->second.n == rec.n)
				for (uint32_t i = 0; i < rec.n; ++i)
				{
					Pair& pc = g_param_change[(static_cast<uint64_t>(fam) << 32) | l->params[i].name];
					pc.seen++;
					if (it->second.h[i] != rec.h[i]) pc.changed++;
				}
		}
		else g_win.fresh[fam]++;
		g_cur[key] = rec;

		if (g_dumping && g_dump_lines < 30000)
		{
			g_dump_lines++;
			const precomp::Param* o2w = l ? l->find(H("ObjectToWorldSpaceMatrix")) : nullptr;
			const precomp::Param* mw = l ? l->find(H("morphWeights")) : nullptr;
			logf("  seg %2u  %-11s vs#%-5d prims %6u  vb %p+%u stride %2u  ib %p  range %016llx occ %u",
				static_cast<unsigned>(g_segs.size() - 1), kFamily[fam], l ? static_cast<int>(l->index) : -1, prims,
				g_vb0, g_vb0_off, g_vb0_stride, g_ib, static_cast<unsigned long long>(range_key), occ);
			if (o2w) logf("  pos (%.2f %.2f %.2f)", g_c[o2w->reg][3], g_c[o2w->reg + 1][3], g_c[o2w->reg + 2][3]);
			if (mw) logf("  morph (%.3f %.3f %.3f %.3f)", g_c[mw->reg][0], g_c[mw->reg][1], g_c[mw->reg][2], g_c[mw->reg][3]);
			if (g_freq_instancing) logf("  freq-instanced");
			if (up) logf("  UP");
			logf("\n");
			if (g_cur_vs) fnv::dump_draw(g_log, g_cur_vs->hash, g_c);
			if (fnv::known_exe())
			{
				// The textures bound for the pixel shader, as the device holds them (state blocks included).
				logf("    textures");
				for (DWORD stage = 0; stage < 4; ++stage)
				{
					IDirect3DBaseTexture9* t = nullptr;
					if (FAILED(IDirect3DDevice9_GetTexture(dev, stage, &t)) || !t) { logf(" s%lu none", stage); continue; }
					D3DSURFACE_DESC desc = {};
					if (IDirect3DBaseTexture9_GetType(t) == D3DRTYPE_TEXTURE)
						IDirect3DTexture9_GetLevelDesc(reinterpret_cast<IDirect3DTexture9*>(t), 0, &desc);
					logf(" s%lu %p %ux%u fmt %u", stage, static_cast<void*>(t), desc.Width, desc.Height, static_cast<unsigned>(desc.Format));
					IDirect3DBaseTexture9_Release(t);
				}
				IDirect3DPixelShader9* ps = nullptr;
				IDirect3DDevice9_GetPixelShader(dev, &ps);
				// FNV-1a of the bytecode, as tools/fnv/shader_hashes.py prints it.
				uint64_t ps_hash = 0;
				UINT size = 0;
				if (ps && SUCCEEDED(IDirect3DPixelShader9_GetFunction(ps, nullptr, &size)))
				{
					std::vector<unsigned char> code(size);
					IDirect3DPixelShader9_GetFunction(ps, code.data(), &size);
					ps_hash = 0xcbf29ce484222325ull;
					for (const unsigned char b : code) ps_hash = (ps_hash ^ b) * 0x100000001b3ull;
				}
				logf("  ps %016llx\n", static_cast<unsigned long long>(ps_hash));
				if (ps) IDirect3DPixelShader9_Release(ps);
			}
		}
	}

	void log_passes()
	{
		logf("passes of the last frame (back buffer %ux%u):\n", g_bb_w, g_bb_h);
		for (size_t i = 0; i < g_segs.size(); ++i)
		{
			const Segment& s = g_segs[i];
			logf("  seg %2zu rt %p %4ux%-4u fmt %3d  ds %p %4ux%-4u  draws %5u prims %7u clears %u  |", i, s.rt, s.w, s.h,
				static_cast<int>(s.fmt), s.ds, s.dw, s.dh, s.draws, s.prims, s.clears);
			for (int k = 0; k < F_Count; ++k)
				if (s.fam[k]) logf(" %s %u", kFamily[k], s.fam[k]);
			logf("\n");
		}
	}

	void report_window()
	{
		logf("\n==== frames %llu..%llu (%u frames) ====\n", static_cast<unsigned long long>(g_frame + 1 - g_win.frames),
			static_cast<unsigned long long>(g_frame), g_win.frames);
		const double f = g_win.frames ? g_win.frames : 1;
		logf("family        draws/frame  prims/frame  matched-last-frame  new-key  lookalike-share\n");
		for (int i = 0; i < F_Count; ++i)
		{
			if (!g_win.draws[i]) continue;
			logf("%-12s %11.1f %12.0f %18.1f%% %7.1f%% %15.1f%%\n", kFamily[i], g_win.draws[i] / f, g_win.prims[i] / f,
				100.0 * g_win.matched[i] / g_win.draws[i], 100.0 * g_win.fresh[i] / g_win.draws[i],
				100.0 * g_win.lookalike[i] / g_win.draws[i]);
		}
		logf("UP draws/frame %.1f, stream-frequency draws/frame %.1f (SetStreamSourceFreq calls %llu), StretchRect/frame %.1f\n",
			g_win.up_draws / f, g_win.freq_draws / f, static_cast<unsigned long long>(g_win.freq_calls), g_win.stretch / f);
		logf("state block Apply/frame %.1f (state read back from the device %.1f times/frame)\n", g_win.sb_apply / f,
			g_win.sb_reread / f);
		const char* cls[2] = { "static", "dynamic" };
		for (int c = 0; c < 2; ++c)
			logf("VB %-7s locks/frame %.1f (discard %.1f, nooverwrite %.1f, readonly %.1f) KiB/frame %.1f | IB locks/frame %.1f KiB/frame %.1f\n",
				cls[c], g_win.vb_lock[c][0] / f, g_win.vb_lock[c][1] / f, g_win.vb_lock[c][2] / f, g_win.vb_lock[c][3] / f,
				g_win.vb_lock_bytes[c] / f / 1024.0, g_win.ib_lock[c][0] / f, g_win.ib_lock_bytes[c] / f / 1024.0);

		logf("constants that change frame to frame for the same draw (family: name changed%% of seen):\n");
		std::vector<std::pair<uint64_t, Pair>> v(g_param_change.begin(), g_param_change.end());
		std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
			return (a.first >> 32) != (b.first >> 32) ? (a.first >> 32) < (b.first >> 32) : a.second.seen > b.second.seen; });
		for (const auto& [k, p] : v)
			if (p.seen >= 50)
				logf("  %-11s %-34s %6.1f%% of %llu\n", kFamily[k >> 32], name_str(static_cast<uint32_t>(k)).c_str(),
					100.0 * p.changed / p.seen, static_cast<unsigned long long>(p.seen));

		log_passes();
		logf("vertex shaders created %u: in database %u, not in database %u (sm1 %u)\n", g_vs_counts.created,
			g_vs_counts.in_db, g_vs_counts.missing, g_vs_counts.sm1);
		fnv::report(g_log, g_win.frames);
		fflush(g_log);
		g_win = Window{};
		g_param_change.clear();
	}

	// <trace name>_skip.txt next to the exe lists vertex shader hashes (as the frame dump prints them, one per line).
	// Their draws are left out while the file exists, to see in one run what they add to the picture.
	void read_skip_list()
	{
		std::vector<uint64_t> list;
		if (FILE* f = _wfopen(g_skip_path.c_str(), L"r"))
		{
			char line[64];
			while (fgets(line, sizeof line, f))
				if (const uint64_t h = std::strtoull(line, nullptr, 16)) list.push_back(h);
			fclose(f);
		}
		if (list == g_skip_vs) return;
		g_skip_vs = list;
		logf("frame %llu: draws left out for %zu vertex shaders", static_cast<unsigned long long>(g_frame), list.size());
		for (const uint64_t h : list) logf(" %016llx", static_cast<unsigned long long>(h));
		logf("\n");
		fflush(g_log);
	}

	bool left_out()
	{
		std::lock_guard lock(g_mtx);
		return g_cur_vs && std::find(g_skip_vs.begin(), g_skip_vs.end(), g_cur_vs->hash) != g_skip_vs.end();
	}

	// ---------------------------------------------------------------- device hooks
	// What the engine side does once per frame, whether draw calls are watched or not.
	void follow_game(IDirect3DDevice9* device)
	{
		fnv::forget_drawn_shape();
		fnv::run_frame_commands();
		fnv::ask_for_world_behind_pipboy(device);
		// The bridge has its connection up by then.
		if (g_frame == 120)
		{
			fnv::follow_sky(g_log, g_real);
			fnv::offer_player_settings(g_log, g_real);
		}
		fnv::send_sky();
		fnv::end_still_frame();
		fnv::follow_grading_choice();
		fnv::update_report();
		fnv::follow_player_settings();
	}

	void end_frame(IDirect3DDevice9* device)
	{
		std::lock_guard lock(g_mtx);
		g_frame++;
		if (g_frame == 1) fnv::give_back_hdr_setting();
		if (!g_watch)
		{
			follow_game(device);
			if (std::exchange(g_dump_frames, 0u))
			{
				logf("No dump: draw calls are watched only with FNV_PROXY_TRACE=1\n");
				fflush(g_log);
			}
			return;
		}
		g_win.frames++;
		g_win.max_segments = (std::max)(g_win.max_segments, static_cast<uint32_t>(g_segs.size()));
		if (g_dumping)
		{
			g_dumping = false;
			log_passes();
			logf("==== end of dumped frame %llu ====\n", static_cast<unsigned long long>(g_frame));
			fflush(g_log);
		}
		if (g_win.frames >= 600) report_window();
		const bool down = g_keys && (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
		if (down && !g_key_down) g_dump_frames = 1;
		g_key_down = down;
		// A file named <trace name>_dump.trigger next to the exe asks for a dump too (checked every 30 frames).
		if (g_frame % 30 == 0 && DeleteFileW(g_trigger_path.c_str())) g_dump_frames = 1;
		if (g_frame % 30 == 0) read_skip_list();
		follow_game(device);
		if (!g_dump_frames) g_dump_lines = 0;
		else
		{
			g_dump_frames--;
			g_dumping = true;
			logf("\n==== dump of frame %llu (F10) ====\n", static_cast<unsigned long long>(g_frame + 1));
		}
		g_prev.swap(g_cur);
		g_cur.clear();
		g_occ.clear();
		g_segs.clear();
		g_target_dirty = true;
	}

	HRESULT STDMETHODCALLTYPE hk_Present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND c, const RGNDATA* e)
	{
		g_frame_times.before_present();
		end_frame(d);
		fnv::send_lights(d);
		const HRESULT hr = ORIG(d, Present)(d, a, b, c, e);
		g_frame_times.after_present();
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_PresentEx(IDirect3DDevice9Ex* d, const RECT* a, const RECT* b, HWND c, const RGNDATA* e, DWORD flags)
	{
		g_frame_times.before_present();
		end_frame(reinterpret_cast<IDirect3DDevice9*>(d));
		fnv::send_lights(reinterpret_cast<IDirect3DDevice9*>(d));
		const HRESULT hr = ORIG(d, PresentEx)(d, a, b, c, e, flags);
		g_frame_times.after_present();
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_SetTransform(IDirect3DDevice9* d, D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m)
	{
		const void* caller = _ReturnAddress();
		D3DMATRIX corrected;
		{
			std::lock_guard lock(g_mtx);
			m = fnv::on_set_transform(state, m, caller, &corrected);
		}
		return ORIG(d, SetTransform)(d, state, m);
	}

	// A picture of a size of its own (FNV_PROXY_SIZE) goes to a window: the screen has no mode for it.
	// The window gets the size too, also where it is larger than the screen.
	void keep_in_window(D3DPRESENT_PARAMETERS* pp, HWND wnd)
	{
		int w = 0, h = 0;
		if (!pp || !fnv::known_exe() || !fnv::picture_size(w, h)) return;
		pp->Windowed = TRUE;
		pp->FullScreen_RefreshRateInHz = 0;
		if (pp->hDeviceWindow) wnd = pp->hDeviceWindow;
		if (!wnd) return;
		SetWindowLongW(wnd, GWL_STYLE, static_cast<LONG>(WS_POPUP | WS_VISIBLE));
		SetWindowPos(wnd, HWND_TOP, 0, 0, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE);
	}

	void note_reset(const D3DPRESENT_PARAMETERS* pp)
	{
		std::lock_guard lock(g_mtx);
		if (pp) { g_bb_w = pp->BackBufferWidth; g_bb_h = pp->BackBufferHeight; }
		logf("Reset %ux%u\n", g_bb_w, g_bb_h);
	}

	HRESULT STDMETHODCALLTYPE hk_Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp)
	{
		note_reset(pp);
		keep_in_window(pp, nullptr);
		const HRESULT hr = ORIG(d, Reset)(d, pp);
		fnv::forget_sent_glow();
		if (SUCCEEDED(hr)) fnv::take_lights(g_log, d);
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_ResetEx(IDirect3DDevice9Ex* d, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode)
	{
		note_reset(pp);
		const HRESULT hr = ORIG(d, ResetEx)(d, pp, mode);
		fnv::forget_sent_glow();
		if (SUCCEEDED(hr)) fnv::take_lights(g_log, reinterpret_cast<IDirect3DDevice9*>(d));
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_SetRenderTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* s)
	{
		if (i == 0) { std::lock_guard lock(g_mtx); g_target_dirty = true; }
		return ORIG(d, SetRenderTarget)(d, i, s);
	}

	HRESULT STDMETHODCALLTYPE hk_SetDepthStencilSurface(IDirect3DDevice9* d, IDirect3DSurface9* s)
	{
		{ std::lock_guard lock(g_mtx); g_target_dirty = true; }
		return ORIG(d, SetDepthStencilSurface)(d, s);
	}

	HRESULT STDMETHODCALLTYPE hk_Clear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD f, D3DCOLOR c, float z, DWORD s)
	{
		{ std::lock_guard lock(g_mtx); current_segment(d).clears++; }
		return ORIG(d, Clear)(d, n, r, f, c, z, s);
	}

	HRESULT STDMETHODCALLTYPE hk_StretchRect(IDirect3DDevice9* d, IDirect3DSurface9* a, const RECT* b, IDirect3DSurface9* c,
		const RECT* e, D3DTEXTUREFILTERTYPE f)
	{
		{ std::lock_guard lock(g_mtx); current_segment(d).stretch++; g_win.stretch++; }
		return ORIG(d, StretchRect)(d, a, b, c, e, f);
	}

	HRESULT STDMETHODCALLTYPE hk_CreateVertexShader(IDirect3DDevice9* d, const DWORD* fn, IDirect3DVertexShader9** out)
	{
		const HRESULT hr = ORIG(d, CreateVertexShader)(d, fn, out);
		if (SUCCEEDED(hr) && fn && out && *out)
		{
			std::lock_guard lock(g_mtx);
			size_t bytes = 0;
			const uint64_t h = precomp::bytecode_hash(reinterpret_cast<const uint32_t*>(fn), &bytes);
			VsInfo info{ g_db.lookup(h), F_Unknown, fn[0], h };
			info.family = classify(info.layout);
			g_vs_counts.created++;
			if (((fn[0] >> 8) & 0xff) < 2) g_vs_counts.sm1++;
			if (info.layout) g_vs_counts.in_db++;
			else
			{
				g_vs_counts.missing++;
				if (g_db.loaded && g_missing_logged++ < 64)
					logf("vertex shader not in the database: version %08lx, %zu bytes, hash %016llx\n", fn[0], bytes,
						static_cast<unsigned long long>(h));
			}
			g_vs[*out] = info;
		}
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_SetVertexShader(IDirect3DDevice9* d, IDirect3DVertexShader9* s)
	{
		{
			std::lock_guard lock(g_mtx);
			const auto it = g_vs.find(s);
			g_cur_vs = it != g_vs.end() ? &it->second : nullptr;
		}
		return ORIG(d, SetVertexShader)(d, s);
	}

	HRESULT STDMETHODCALLTYPE hk_SetVertexShaderConstantF(IDirect3DDevice9* d, UINT reg, const float* v, UINT n)
	{
		if (v && reg < 256)
		{
			std::lock_guard lock(g_mtx);
			std::memcpy(g_c[reg], v, (std::min)(n, 256u - reg) * 16u);
		}
		return ORIG(d, SetVertexShaderConstantF)(d, reg, v, n);
	}

	HRESULT STDMETHODCALLTYPE hk_SetVertexShaderConstantB(IDirect3DDevice9* d, UINT reg, const BOOL* v, UINT n)
	{
		if (v && reg < 16)
		{
			std::lock_guard lock(g_mtx);
			std::memcpy(&g_b[reg], v, (std::min)(n, 16u - reg) * sizeof(BOOL));
		}
		return ORIG(d, SetVertexShaderConstantB)(d, reg, v, n);
	}

	HRESULT STDMETHODCALLTYPE hk_SetStreamSource(IDirect3DDevice9* d, UINT i, IDirect3DVertexBuffer9* vb, UINT off, UINT stride)
	{
		if (i == 0) { std::lock_guard lock(g_mtx); g_vb0 = vb; g_vb0_off = off; g_vb0_stride = stride; }
		return ORIG(d, SetStreamSource)(d, i, vb, off, stride);
	}

	HRESULT STDMETHODCALLTYPE hk_SetStreamSourceFreq(IDirect3DDevice9* d, UINT i, UINT div)
	{
		{
			std::lock_guard lock(g_mtx);
			g_win.freq_calls++;
			if (i == 0) g_freq_instancing = (div & (D3DSTREAMSOURCE_INDEXEDDATA | D3DSTREAMSOURCE_INSTANCEDATA)) != 0 && (div & 0x3fffffff) > 1;
		}
		return ORIG(d, SetStreamSourceFreq)(d, i, div);
	}

	HRESULT STDMETHODCALLTYPE hk_SetIndices(IDirect3DDevice9* d, IDirect3DIndexBuffer9* ib)
	{
		{ std::lock_guard lock(g_mtx); g_ib = ib; }
		return ORIG(d, SetIndices)(d, ib);
	}

	HRESULT STDMETHODCALLTYPE hk_DrawPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT start, UINT n)
	{
		on_draw(d, n, mix(mix(1, t), start), false);
		if (left_out()) return D3D_OK;
		fnv::send_glow(d, g_cur_vs);
		return ORIG(d, DrawPrimitive)(d, t, start, n);
	}

	HRESULT STDMETHODCALLTYPE hk_DrawIndexedPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minv, UINT nv,
		UINT start, UINT n)
	{
		on_draw(d, n, mix(mix(mix(mix(2, t), static_cast<uint32_t>(base)), start), n), false);
		if (left_out()) return D3D_OK;
		fnv::send_glow(d, g_cur_vs);
		return ORIG(d, DrawIndexedPrimitive)(d, t, base, minv, nv, start, n);
	}

	HRESULT STDMETHODCALLTYPE hk_DrawPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT n, const void* v, UINT stride)
	{
		on_draw(d, n, mix(mix(3, t), n), true);
		if (left_out()) return D3D_OK;
		return ORIG(d, DrawPrimitiveUP)(d, t, n, v, stride);
	}

	HRESULT STDMETHODCALLTYPE hk_DrawIndexedPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT minv, UINT nv, UINT n,
		const void* idx, D3DFORMAT ifmt, const void* v, UINT stride)
	{
		on_draw(d, n, mix(mix(4, t), n), true);
		if (left_out()) return D3D_OK;
		return ORIG(d, DrawIndexedPrimitiveUP)(d, t, minv, nv, n, idx, ifmt, v, stride);
	}

	// Without the trace, the draws are watched for the glow of lamps alone (fnv_glow.cpp).
	const void* g_drawn_vs = nullptr;

	HRESULT STDMETHODCALLTYPE glow_SetVertexShader(IDirect3DDevice9* d, IDirect3DVertexShader9* s)
	{
		g_drawn_vs = s;
		return ORIG(d, SetVertexShader)(d, s);
	}

	HRESULT STDMETHODCALLTYPE glow_DrawPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT start, UINT n)
	{
		fnv::send_glow(d, g_drawn_vs);
		return ORIG(d, DrawPrimitive)(d, t, start, n);
	}

	HRESULT STDMETHODCALLTYPE glow_DrawIndexedPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minv, UINT nv,
		UINT start, UINT n)
	{
		fnv::send_glow(d, g_drawn_vs);
		return ORIG(d, DrawIndexedPrimitive)(d, t, base, minv, nv, start, n);
	}

	int lock_class(DWORD usage) { return (usage & D3DUSAGE_DYNAMIC) ? 1 : 0; }

	void count_lock(uint64_t (&locks)[2][4], uint64_t (&bytes)[2], int cls, UINT size, UINT total, DWORD flags)
	{
		locks[cls][0]++;
		if (flags & D3DLOCK_DISCARD) locks[cls][1]++;
		if (flags & D3DLOCK_NOOVERWRITE) locks[cls][2]++;
		if (flags & D3DLOCK_READONLY) locks[cls][3]++;
		bytes[cls] += size ? size : total;
	}

	HRESULT STDMETHODCALLTYPE hk_VbLock(IDirect3DVertexBuffer9* b, UINT off, UINT size, void** p, DWORD flags)
	{
		D3DVERTEXBUFFER_DESC d{};
		IDirect3DVertexBuffer9_GetDesc(b, &d);
		{ std::lock_guard lock(g_mtx); count_lock(g_win.vb_lock, g_win.vb_lock_bytes, lock_class(d.Usage), size, d.Size, flags); }
		return ORIG(b, Lock)(b, off, size, p, flags);
	}

	HRESULT STDMETHODCALLTYPE hk_IbLock(IDirect3DIndexBuffer9* b, UINT off, UINT size, void** p, DWORD flags)
	{
		D3DINDEXBUFFER_DESC d{};
		IDirect3DIndexBuffer9_GetDesc(b, &d);
		{ std::lock_guard lock(g_mtx); count_lock(g_win.ib_lock, g_win.ib_lock_bytes, lock_class(d.Usage), size, d.Size, flags); }
		return ORIG(b, Lock)(b, off, size, p, flags);
	}

	HRESULT STDMETHODCALLTYPE hk_CreateVertexBuffer(IDirect3DDevice9* d, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool,
		IDirect3DVertexBuffer9** out, HANDLE* sh)
	{
		const HRESULT hr = ORIG(d, CreateVertexBuffer)(d, len, usage, fvf, pool, out, sh);
		if (SUCCEEDED(hr) && out && *out) PATCH(*out, Lock, hk_VbLock);
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_CreateIndexBuffer(IDirect3DDevice9* d, UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
		IDirect3DIndexBuffer9** out, HANDLE* sh)
	{
		const HRESULT hr = ORIG(d, CreateIndexBuffer)(d, len, usage, fmt, pool, out, sh);
		if (SUCCEEDED(hr) && out && *out) PATCH(*out, Lock, hk_IbLock);
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_SbApply(IDirect3DStateBlock9* sb)
	{
		{ std::lock_guard lock(g_mtx); g_state_dirty = true; g_win.sb_apply++; }
		return ORIG(sb, Apply)(sb);
	}

	HRESULT STDMETHODCALLTYPE hk_CreateStateBlock(IDirect3DDevice9* d, D3DSTATEBLOCKTYPE t, IDirect3DStateBlock9** out)
	{
		const HRESULT hr = ORIG(d, CreateStateBlock)(d, t, out);
		if (SUCCEEDED(hr) && out && *out) { std::lock_guard lock(g_mtx); PATCH(*out, Apply, hk_SbApply); }
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_EndStateBlock(IDirect3DDevice9* d, IDirect3DStateBlock9** out)
	{
		const HRESULT hr = ORIG(d, EndStateBlock)(d, out);
		std::lock_guard lock(g_mtx);
		// Setters between BeginStateBlock and here were recorded, not applied: our copy of the state took them anyway.
		g_state_dirty = true;
		if (SUCCEEDED(hr) && out && *out) PATCH(*out, Apply, hk_SbApply);
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_CreatePixelShader(IDirect3DDevice9* d, const DWORD* fn, IDirect3DPixelShader9** out)
	{
		const std::vector<DWORD> own = fnv::colour_pass_with_whites(fn);
		if (!own.empty() && SUCCEEDED(ORIG(d, CreatePixelShader)(d, own.data(), out))) return D3D_OK;
		return ORIG(d, CreatePixelShader)(d, fn, out);
	}

	void hook_device(IDirect3DDevice9* dev)
	{
#define HOOK(name) PATCH(dev, name, hk_##name)
		HOOK(Present); HOOK(Reset); HOOK(SetTransform);
		if (fnv::keeps_whites()) HOOK(CreatePixelShader);
		if (!g_watch)
		{
			if (!fnv::hands_over_glow()) return;
			PATCH(dev, SetVertexShader, glow_SetVertexShader);
			PATCH(dev, DrawPrimitive, glow_DrawPrimitive);
			PATCH(dev, DrawIndexedPrimitive, glow_DrawIndexedPrimitive);
			return;
		}
		HOOK(SetRenderTarget); HOOK(SetDepthStencilSurface); HOOK(Clear); HOOK(StretchRect);
		HOOK(CreateVertexShader); HOOK(SetVertexShader); HOOK(SetVertexShaderConstantF); HOOK(SetVertexShaderConstantB);
		HOOK(SetStreamSource); HOOK(SetStreamSourceFreq); HOOK(SetIndices); HOOK(DrawPrimitive);
		HOOK(DrawIndexedPrimitive); HOOK(DrawPrimitiveUP); HOOK(DrawIndexedPrimitiveUP); HOOK(CreateVertexBuffer);
		HOOK(CreateIndexBuffer); HOOK(CreateStateBlock); HOOK(EndStateBlock);
#undef HOOK
	}

	DWORD device_flags(DWORD flags)
	{
		// On the system d3d9.dll a pure device does not report its state, which the frame recorder reads. The bridge ignores the flag.
		return g_real == g_system ? flags & ~D3DCREATE_PUREDEVICE : flags;
	}

	// Hooks a device that was just made. pEx is the same device when it is a Direct3D 9Ex one.
	void device_made(const char* call, HRESULT hr, UINT adapter, D3DDEVTYPE type, DWORD flags, const D3DPRESENT_PARAMETERS* pp,
		IDirect3DDevice9* dev, IDirect3DDevice9Ex* ex)
	{
		std::lock_guard lock(g_mtx);
		if (pp) { g_bb_w = pp->BackBufferWidth; g_bb_h = pp->BackBufferHeight; }
		logf("%s hr %08lx adapter %u type %d flags %08lx (%s vertex processing%s) back buffer %ux%u fmt %d windowed %d\n",
			call, hr, adapter, static_cast<int>(type), flags,
			(flags & D3DCREATE_HARDWARE_VERTEXPROCESSING) ? "hardware" : (flags & D3DCREATE_MIXED_VERTEXPROCESSING) ? "mixed" : "software",
			(flags & D3DCREATE_MULTITHREADED) ? ", multithreaded" : "", g_bb_w, g_bb_h, pp ? static_cast<int>(pp->BackBufferFormat) : -1,
			pp ? pp->Windowed : -1);
		fflush(g_log);
		if (FAILED(hr) || !dev) return;
		// The recorder goes first, below the hooks here: it records what the bridge receives.
		if (g_watch) framecap::install(dev, ex, flags, exe_dir() + trace_name(), g_real == g_system ? "system d3d9.dll" : "Remix bridge", g_log, g_keys);
		hook_device(dev);
		fnv::take_lights(g_log, dev);
		if (ex) { PATCH(ex, PresentEx, hk_PresentEx); PATCH(ex, ResetEx, hk_ResetEx); }
	}

	// The game refuses a picture whose size is not among the screen's modes (TESRenderer::ValidateSettings, 0x004DC710).
	// The size of FNV_PROXY_SIZE goes into the list as one more mode, at the end. Modes of the same width get its height as well: the game prefers a
	// taller one when that has the shape of the screen, and the picture would then not fit its window.
	UINT STDMETHODCALLTYPE hk_GetAdapterModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format)
	{
		const UINT n = ORIG(d3d, GetAdapterModeCount)(d3d, adapter, format);
		int w = 0, h = 0;
		return n && fnv::known_exe() && fnv::picture_size(w, h) ? n + 1 : n;
	}

	HRESULT STDMETHODCALLTYPE hk_EnumAdapterModes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format, UINT mode, D3DDISPLAYMODE* out)
	{
		const UINT n = ORIG(d3d, GetAdapterModeCount)(d3d, adapter, format);
		int w = 0, h = 0;
		if (!n || !out || !fnv::known_exe() || !fnv::picture_size(w, h)) return ORIG(d3d, EnumAdapterModes)(d3d, adapter, format, mode, out);
		const HRESULT hr = ORIG(d3d, EnumAdapterModes)(d3d, adapter, format, mode == n ? n - 1 : mode, out);
		if (SUCCEEDED(hr) && (mode == n || out->Width == static_cast<UINT>(w))) { out->Width = static_cast<UINT>(w); out->Height = static_cast<UINT>(h); }
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
		D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out)
	{
		flags = device_flags(flags);
		keep_in_window(pp, wnd);
		const HRESULT hr = ORIG(d3d, CreateDevice)(d3d, adapter, type, wnd, flags, pp, out);
		device_made("CreateDevice", hr, adapter, type, flags, pp, out ? *out : nullptr, nullptr);
		return hr;
	}

	// CreateDevice of a Direct3D 9Ex object makes a 9Ex device too.
	HRESULT STDMETHODCALLTYPE hk_CreateDeviceOfEx(IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
		D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out)
	{
		flags = device_flags(flags);
		const HRESULT hr = ORIG(d3d, CreateDevice)(d3d, adapter, type, wnd, flags, pp, out);
		IDirect3DDevice9* const dev = out ? *out : nullptr;
		device_made("CreateDevice (9Ex)", hr, adapter, type, flags, pp, dev, reinterpret_cast<IDirect3DDevice9Ex*>(dev));
		return hr;
	}

	HRESULT STDMETHODCALLTYPE hk_CreateDeviceEx(IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
		D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** out)
	{
		flags = device_flags(flags);
		const HRESULT hr = ORIG(d3d, CreateDeviceEx)(d3d, adapter, type, wnd, flags, pp, mode, out);
		IDirect3DDevice9Ex* const dev = out ? *out : nullptr;
		device_made("CreateDeviceEx", hr, adapter, type, flags, pp, reinterpret_cast<IDirect3DDevice9*>(dev), dev);
		return hr;
	}

	// ---------------------------------------------------------------- start
	std::once_flag g_init;

	std::wstring own_dir()
	{
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&own_dir), &self);
		wchar_t p[MAX_PATH];
		GetModuleFileNameW(self, p, MAX_PATH);
		std::wstring s = p;
		return s.substr(0, s.find_last_of(L"\\/") + 1);
	}

	// The report's name: <exe name>_trace.
	std::wstring trace_name()
	{
		wchar_t p[MAX_PATH];
		GetModuleFileNameW(nullptr, p, MAX_PATH);
		std::wstring exe = p;
		exe = exe.substr(exe.find_last_of(L"\\/") + 1);
		const size_t dot = exe.find_last_of(L'.');
		if (dot != std::wstring::npos) exe.resize(dot);
		return exe + L"_trace";
	}

	HMODULE system_d3d9()
	{
		if (!g_system)
		{
			wchar_t sys[MAX_PATH];
			GetSystemDirectoryW(sys, MAX_PATH);
			g_system = LoadLibraryW((std::wstring(sys) + L"\\d3d9.dll").c_str());
		}
		return g_system;
	}

	void init()
	{
		const std::wstring dir = exe_dir();
		const std::wstring name = trace_name();
		g_log = _wfopen((dir + name + L".log").c_str(), L"w");
		g_trigger_path = dir + name + L"_dump.trigger";
		g_skip_path = dir + name + L"_skip.txt";
		g_keys = GetFileAttributesW((dir + name + L"_keys.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
		for (const char* n : kNames) g_name_of[precomp::name_hash(n)] = n;
		crashlog::install(g_log);
		fnv::init(g_log);
		g_frame_times.open(g_log);
		const char* trace = std::getenv("FNV_PROXY_TRACE");
		g_watch = !fnv::known_exe() || g_keys || (trace && trace[0] == '1');
		if (!g_watch) logf("Draw calls are not watched. FNV_PROXY_TRACE=1 turns the report, the dumps and the frame recorder on\n");

		// The bridge client is loaded by its full path. It finds its .trex folder from its own path and loads the
		// system d3d9.dll by its full path, so this DLL, also named d3d9.dll, does not get in its way.
		const std::wstring remix = own_dir() + L"d3d9_remix.dll";
		if (GetFileAttributesW(remix.c_str()) != INVALID_FILE_ATTRIBUTES)
		{
			g_real = LoadLibraryW(remix.c_str());
			if (g_real) logf("Render trace. Loaded the Remix bridge client %ls\n", remix.c_str());
			else logf("Render trace. Loading the Remix bridge client %ls FAILED (error %lu), using the system d3d9.dll\n",
				remix.c_str(), GetLastError());
		}
		if (!g_real)
		{
			g_real = system_d3d9();
			logf("Render trace. System d3d9.dll %s\n", g_real ? "loaded" : "NOT loaded");
		}

		const std::wstring db = dir + L"Shaders_Win32.precomp";
		const DWORD t0 = GetTickCount();
		if (GetFileAttributesW(db.c_str()) == INVALID_FILE_ATTRIBUTES)
			logf("No shader database (Shaders_Win32.precomp): every vertex shader shows as not-in-db\n");
		else if (g_db.load(db))
			logf("Shader database: %u shaders, %u vertex shaders, %u passes, %u vertex shaders with a layout (%lu ms)\n",
				g_db.shaders, g_db.vertex_shaders, g_db.passes, g_db.linked_vs, GetTickCount() - t0);
		else
			logf("Shader database not read: %s\n", g_db.error.c_str());
		fflush(g_log);
	}

	FARPROC real_proc(const char* name)
	{
		std::call_once(g_init, init);
		FARPROC p = g_real ? GetProcAddress(g_real, name) : nullptr;
		if (!p)
		{
			const HMODULE sys = system_d3d9();
			if (sys && sys != g_real) p = GetProcAddress(sys, name);
		}
		return p;
	}
}

void dump_frames(unsigned frames)
{
	std::lock_guard lock(g_mtx);
	g_dump_frames = frames;
}

// The game's own settings and machine code, before it makes its device.
static void prepare_game()
{
	fnv::apply_game_settings(g_log);
	fnv::leave_out_ground_fade(g_log);
	fnv::draw_far_water_as_near(g_log);
	fnv::refract_all_water(g_log);
	fnv::ripple_far_water(g_log);
	fnv::leave_out_sun_check(g_log);
	fnv::use_fine_clock(g_log);
	fnv::draw_whole_rooms(g_log);
	fnv::leave_out_cards(g_log);
	fnv::find_shut_in_lamps(g_log);
	fnv::draw_still_shapes_in_turns(g_log);
	fnv::tell_held_objects_apart(g_log);
	fnv::leave_screenshots_to_remix(g_log);
	fnv::hand_over_glow(g_log);
	fnv::keep_whites(g_log);
	fnv::grade_by_menu(g_log);
	fnv::keep_world_behind_pipboy(g_log);
	fnv::run_command_file(g_log, (exe_dir() + trace_name() + L"_commands.txt").c_str());
	fnv::start_report(g_log, own_dir(), exe_dir());
}

extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT sdk)
{
	using Fn = IDirect3D9*(WINAPI*)(UINT);
	auto fn = reinterpret_cast<Fn>(real_proc("Direct3DCreate9"));
	prepare_game();
	IDirect3D9* d3d = fn ? fn(sdk) : nullptr;
	if (d3d) PATCH(d3d, CreateDevice, hk_CreateDevice);
	if (int w, h; d3d && fnv::picture_size(w, h)) { PATCH(d3d, GetAdapterModeCount, hk_GetAdapterModeCount); PATCH(d3d, EnumAdapterModes, hk_EnumAdapterModes); }
	return d3d;
}

extern "C" HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex** out)
{
	using Fn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
	auto fn = reinterpret_cast<Fn>(real_proc("Direct3DCreate9Ex"));
	prepare_game();
	const HRESULT hr = fn ? fn(sdk, out) : E_FAIL;
	if (SUCCEEDED(hr) && out && *out) { PATCH(*out, CreateDevice, hk_CreateDeviceOfEx); PATCH(*out, CreateDeviceEx, hk_CreateDeviceEx); }
	return hr;
}

// The other exports of d3d9.dll, passed through to the same module (d3dx9 imports some of them). Those the
// bridge client lacks come from the system d3d9.dll.
extern "C" void* __cdecl s3_resolve(int i)
{
	static const char* names[] = { "D3DPERF_BeginEvent", "D3DPERF_EndEvent", "D3DPERF_GetStatus",
		"D3DPERF_QueryRepeatFrame", "D3DPERF_SetMarker", "D3DPERF_SetOptions", "D3DPERF_SetRegion",
		"Direct3DShaderValidatorCreate9", "DebugSetMute", "DebugSetLevel", "PSGPError", "PSGPSampleTexture" };
	static void* cache[12] = {};
	if (!cache[i]) cache[i] = reinterpret_cast<void*>(real_proc(names[i]));
	return cache[i];
}

#define S3_THUNK(idx, name) \
	extern "C" __declspec(naked) void s3_##name() { __asm { push idx } __asm { call s3_resolve } __asm { add esp, 4 } __asm { jmp eax } }
S3_THUNK(0, D3DPERF_BeginEvent)
S3_THUNK(1, D3DPERF_EndEvent)
S3_THUNK(2, D3DPERF_GetStatus)
S3_THUNK(3, D3DPERF_QueryRepeatFrame)
S3_THUNK(4, D3DPERF_SetMarker)
S3_THUNK(5, D3DPERF_SetOptions)
S3_THUNK(6, D3DPERF_SetRegion)
S3_THUNK(7, Direct3DShaderValidatorCreate9)
S3_THUNK(8, DebugSetMute)
S3_THUNK(9, DebugSetLevel)
S3_THUNK(10, PSGPError)
S3_THUNK(11, PSGPSampleTexture)
S3_THUNK(12, Direct3D9EnableMaximizedWindowedModeShim)

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_DETACH) report::on_exit();
	if (reason == DLL_PROCESS_DETACH && g_log) fflush(g_log);
	return TRUE;
}
