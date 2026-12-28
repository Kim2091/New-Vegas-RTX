#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "format.hpp"
#include "recorder.hpp"
#include "../hooks/slot_table.hpp"

namespace framecap
{
	namespace
	{
		FILE* g_log = nullptr;
		std::wstring g_base;
		std::string g_chain;
		DWORD g_create_flags = 0;
		bool g_keys = false;
		std::recursive_mutex g_mtx;
		std::atomic<bool> g_recording{ false };
		thread_local bool t_inside = false;   // our own locks and copies, which are no change of a resource

		struct Inside { bool old = t_inside; Inside() { t_inside = true; } ~Inside() { t_inside = old; } };

		void logf(const char* fmt, ...)
		{
			if (!g_log) return;
			va_list a;
			va_start(a, fmt);
			vfprintf(g_log, fmt, a);
			va_end(a);
			fflush(g_log);
		}

		// ---------------------------------------------------------------- hooks
		hooks::SlotTable g_slots;
#define ORIG(obj, name) g_slots.original(&(obj)->lpVtbl->name)
#define PATCH(obj, name, fn) g_slots.patch(&(obj)->lpVtbl->name, &fn)

		// ---------------------------------------------------------------- dynamic buffers
		// What the game wrote into each dynamic buffer, copied at Unlock. Reading such a buffer back is not reliable: the
		// bridge client with client.optimizedDynamicLock, for one, returns memory that never saw the data.
		struct Shadow { std::vector<uint8_t> data; uint8_t* locked = nullptr; UINT offset = 0, size = 0; bool write = false, filled = false; };
		std::unordered_map<void*, Shadow> g_shadows;

		// ---------------------------------------------------------------- textures the game wrote
		// The bridge client answers a read-only lock of a volume texture, and of a texture level nobody wrote yet, with
		// memory that holds anything. So volumes are copied as the game writes them, and for other textures it is
		// remembered which levels were written: as face * 256 + level.
		struct VolumeLevel { std::vector<uint8_t> data; uint8_t* locked = nullptr; INT row_pitch = 0, slice_pitch = 0; UINT x = 0, y = 0, z = 0, w = 0, h = 0, d = 0; bool write = false; };
		std::unordered_map<void*, std::vector<VolumeLevel>> g_volumes;
		std::unordered_map<void*, std::unordered_set<uint32_t>> g_written_levels;

		// ---------------------------------------------------------------- the recording
		struct Known { uint32_t id = 0; bool has_content = false, dirty = false, target = false; };
		struct Range { uint32_t blob, lo, hi; };

		struct Recording
		{
			FILE* file = nullptr;
			std::wstring part, path;
			uint32_t frames_wanted = 0, frame = 0, number = 0;
			uint32_t chunks = 0, blobs = 0, draws = 0, resources = 0, unread_streams = 0, late_ranges = 0;
			uint64_t bytes = 0;
			std::unordered_map<uint64_t, uint32_t> by_hash;
			std::unordered_map<void*, Known> known;
			std::unordered_map<uint64_t, Range> ranges;           // buffer, version and range -> blob
			std::unordered_map<void*, uint32_t> versions;         // buffer -> how often it was written during the recording
			std::unordered_map<void*, uint32_t> shaders, decls;
			std::vector<IUnknown*> held;                          // keeps pointers unique while we use them as names
			std::unordered_set<void*> held_set;
			std::unordered_map<std::string, uint32_t> notes;
			DWORD started = 0;
			const char* failed = nullptr;                         // why the recording cannot be finished
		} g_rec;

		uint64_t hash64(const void* p, size_t n, uint64_t seed)
		{
			constexpr uint64_t a = 0x9e3779b185ebca87ull, b = 0xc2b2ae3d27d4eb4full;
			uint64_t h = seed * b + n;
			const auto* c = static_cast<const uint8_t*>(p);
			for (; n >= 8; n -= 8, c += 8)
			{
				uint64_t v;
				std::memcpy(&v, c, 8);
				h ^= v * b;
				h = ((h << 31) | (h >> 33)) * a;
			}
			uint64_t v = 0;
			std::memcpy(&v, c, n);
			h ^= v * b;
			h = ((h << 27) | (h >> 37)) * a;
			h ^= h >> 33; h *= b; h ^= h >> 29; h *= a; h ^= h >> 32;
			return h;
		}

		void write(const void* p, size_t n)
		{
			if (n && fwrite(p, 1, n, g_rec.file) != n) g_rec.failed = "the file could not be written, is the disk full?";
			g_rec.bytes += n;
		}
		void chunk(uint32_t tag, const void* p, uint32_t n)
		{
			const uint32_t head[2] = { tag, n };
			write(head, 8);
			write(p, n);
			g_rec.chunks++;
		}
		template <typename T> void record(uint32_t tag, const T& r) { chunk(tag, &r, sizeof(T)); }
		void note(const std::string& s) { if (g_rec.notes[s]++ == 0) chunk(TagNote, s.data(), static_cast<uint32_t>(s.size())); }

		uint32_t blob(uint32_t kind, const void* p, size_t n)
		{
			const uint64_t h = hash64(p, n, kind);
			const auto it = g_rec.by_hash.find(h);
			if (it != g_rec.by_hash.end()) return it->second;
			const uint32_t id = ++g_rec.blobs;
			const uint32_t head[4] = { TagBlob, static_cast<uint32_t>(n + 8), id, kind };
			write(head, 16);
			write(p, n);
			g_rec.chunks++;
			g_rec.by_hash[h] = id;
			return id;
		}

		template <typename T> void hold(T* o)
		{
			if (!g_rec.held_set.insert(o).second) return;
			auto* u = reinterpret_cast<IUnknown*>(o);
			IUnknown_AddRef(u);
			g_rec.held.push_back(u);
		}

		// ---------------------------------------------------------------- resources
		// Copies a locked image without the row padding.
		void append_rows(std::vector<uint8_t>& out, const void* bits, INT pitch, uint32_t row, uint32_t rows)
		{
			const auto* s = static_cast<const uint8_t*>(bits);
			const size_t at = out.size();
			out.resize(at + size_t(row) * rows);
			for (uint32_t y = 0; y < rows; ++y) std::memcpy(&out[at + size_t(y) * row], s + ptrdiff_t(y) * pitch, row);
		}

		uint32_t read_target(IDirect3DDevice9* dev, IDirect3DSurface9* s, std::vector<uint8_t>& out)
		{
			D3DSURFACE_DESC d{};
			uint32_t row, rows;
			if (FAILED(IDirect3DSurface9_GetDesc(s, &d))) return ContentFailed;
			if (d.Usage & D3DUSAGE_DEPTHSTENCIL) return ContentDepth;
			if (!surface_layout(d.Format, d.Width, d.Height, row, rows)) return ContentFormat;
			IDirect3DSurface9* resolved = nullptr;
			if (d.MultiSampleType != D3DMULTISAMPLE_NONE)
			{
				if (FAILED(IDirect3DDevice9_CreateRenderTarget(dev, d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr)))
					return ContentFailed;
				if (FAILED(ORIG(dev, StretchRect)(dev, s, nullptr, resolved, nullptr, D3DTEXF_NONE)))
				{
					IDirect3DSurface9_Release(resolved);
					return ContentFailed;
				}
			}
			uint32_t status = ContentFailed;
			IDirect3DSurface9* mem = nullptr;
			if (SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &mem, nullptr)))
			{
				D3DLOCKED_RECT r{};
				if (SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, resolved ? resolved : s, mem)) &&
					SUCCEEDED(IDirect3DSurface9_LockRect(mem, &r, nullptr, D3DLOCK_READONLY)))
				{
					append_rows(out, r.pBits, r.Pitch, row, rows);
					IDirect3DSurface9_UnlockRect(mem);
					status = ContentOk;
				}
				IDirect3DSurface9_Release(mem);
			}
			if (resolved) IDirect3DSurface9_Release(resolved);
			return status;
		}

		uint32_t level_size(uint32_t v, uint32_t level) { return (std::max)(1u, v >> level); }

		// Which face and level of a texture a surface is, as face * 256 + level, or -1.
		int32_t face_level_of(IDirect3DBaseTexture9* t, IDirect3DSurface9* s)
		{
			const bool cube = IDirect3DBaseTexture9_GetType(t) == D3DRTYPE_CUBETEXTURE;
			const uint32_t levels = IDirect3DBaseTexture9_GetLevelCount(t);
			for (uint32_t face = 0; face < (cube ? 6u : 1u); ++face)
				for (uint32_t level = 0; level < levels; ++level)
				{
					IDirect3DSurface9* l = nullptr;
					if (cube) IDirect3DCubeTexture9_GetCubeMapSurface(reinterpret_cast<IDirect3DCubeTexture9*>(t), static_cast<D3DCUBEMAP_FACES>(face), level, &l);
					else IDirect3DTexture9_GetSurfaceLevel(reinterpret_cast<IDirect3DTexture9*>(t), level, &l);
					if (l) IDirect3DSurface9_Release(l);
					if (l == s) return static_cast<int32_t>(face * 256 + level);
				}
			return -1;
		}

		uint32_t read_texture(IDirect3DDevice9* dev, IDirect3DBaseTexture9* t, const Resource& r, std::vector<uint8_t>& out)
		{
			if (r.usage[0] & D3DUSAGE_DEPTHSTENCIL) return ContentDepth;
			if (r.usage[0] & D3DUSAGE_RENDERTARGET)
			{
				if (r.kind[0] == ResVolume) return ContentFailed;
				for (uint32_t face = 0; face < (r.kind[0] == ResCube ? 6u : 1u); ++face)
				{
					IDirect3DSurface9* s = nullptr;
					const HRESULT hr = r.kind[0] == ResCube
						? IDirect3DCubeTexture9_GetCubeMapSurface(reinterpret_cast<IDirect3DCubeTexture9*>(t), static_cast<D3DCUBEMAP_FACES>(face), 0, &s)
						: IDirect3DTexture9_GetSurfaceLevel(reinterpret_cast<IDirect3DTexture9*>(t), 0, &s);
					if (FAILED(hr) || !s) return ContentFailed;
					const uint32_t st = read_target(dev, s, out);
					IDirect3DSurface9_Release(s);
					if (st != ContentOk) return st;
				}
				return ContentOk;
			}
			// The bridge client answers a lock of such a texture with success and memory nobody wrote.
			if (r.pool[0] == D3DPOOL_DEFAULT && !(r.usage[0] & D3DUSAGE_DYNAMIC)) return ContentDefaultPool;
			uint32_t row, rows;
			if (!surface_layout(r.format[0], 4, 4, row, rows)) return ContentFormat;
			for (uint32_t face = 0; face < (r.kind[0] == ResCube ? 6u : 1u); ++face)
				for (uint32_t level = 0; level < r.levels[0]; ++level)
				{
					surface_layout(r.format[0], level_size(r.width[0], level), level_size(r.height[0], level), row, rows);
					const size_t size = size_t(row) * rows * (r.kind[0] == ResVolume ? level_size(r.depth[0], level) : 1);
					if (r.kind[0] == ResVolume)
					{
						const auto v = g_volumes.find(t);
						const bool have = v != g_volumes.end() && level < v->second.size() && v->second[level].data.size() == size;
						if (!have) note("A level of a volume texture was never written by the game; it is recorded as zeros");
						if (have) out.insert(out.end(), v->second[level].data.begin(), v->second[level].data.end());
						else out.resize(out.size() + size);
						continue;
					}
					if (const auto w = g_written_levels.find(t); w == g_written_levels.end() || !w->second.count(face * 256 + level))
					{
						note("A level of a texture was never written by the game; it is recorded as zeros");
						out.resize(out.size() + size);
						continue;
					}
					D3DLOCKED_RECT l{};
					auto* t2 = reinterpret_cast<IDirect3DTexture9*>(t);
					auto* tc = reinterpret_cast<IDirect3DCubeTexture9*>(t);
					const auto f = static_cast<D3DCUBEMAP_FACES>(face);
					if (FAILED(r.kind[0] == ResCube ? IDirect3DCubeTexture9_LockRect(tc, f, level, &l, nullptr, D3DLOCK_READONLY)
							: IDirect3DTexture9_LockRect(t2, level, &l, nullptr, D3DLOCK_READONLY)))
						return ContentFailed;
					append_rows(out, l.pBits, l.Pitch, row, rows);
					if (r.kind[0] == ResCube) IDirect3DCubeTexture9_UnlockRect(tc, f, level);
					else IDirect3DTexture9_UnlockRect(t2, level);
				}
			return ContentOk;
		}

		Resource describe(IDirect3DBaseTexture9* t, IDirect3DSurface9* s)
		{
			Resource r{};
			r.pointer[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(t ? static_cast<void*>(t) : s));
			r.levels[0] = 1;
			r.depth[0] = 1;
			D3DSURFACE_DESC d{};
			if (t)
			{
				r.levels[0] = IDirect3DBaseTexture9_GetLevelCount(t);
				switch (IDirect3DBaseTexture9_GetType(t))
				{
				case D3DRTYPE_CUBETEXTURE:
					r.kind[0] = ResCube;
					IDirect3DCubeTexture9_GetLevelDesc(reinterpret_cast<IDirect3DCubeTexture9*>(t), 0, &d);
					break;
				case D3DRTYPE_VOLUMETEXTURE:
				{
					r.kind[0] = ResVolume;
					D3DVOLUME_DESC v{};
					IDirect3DVolumeTexture9_GetLevelDesc(reinterpret_cast<IDirect3DVolumeTexture9*>(t), 0, &v);
					d.Format = v.Format; d.Usage = v.Usage; d.Pool = v.Pool; d.Width = v.Width; d.Height = v.Height;
					r.depth[0] = v.Depth;
					break;
				}
				default:
					r.kind[0] = ResTexture;
					IDirect3DTexture9_GetLevelDesc(reinterpret_cast<IDirect3DTexture9*>(t), 0, &d);
				}
			}
			else
			{
				r.kind[0] = ResSurface;
				IDirect3DSurface9_GetDesc(s, &d);
			}
			r.width[0] = d.Width; r.height[0] = d.Height; r.format[0] = d.Format; r.usage[0] = d.Usage; r.pool[0] = d.Pool;
			r.ms_type[0] = d.MultiSampleType; r.ms_quality[0] = d.MultiSampleQuality;
			return r;
		}

		// The render target a new or reset device starts with, which is the back buffer. The bridge client hands out two
		// different objects for it, one from GetRenderTarget and one from GetBackBuffer, so they are matched here.
		IDirect3DSurface9* g_first_target = nullptr;     // compared only, never used
		void remember_first_target(IDirect3DDevice9* dev)
		{
			IDirect3DSurface9* s = nullptr;
			if (SUCCEEDED(IDirect3DDevice9_GetRenderTarget(dev, 0, &s)) && s) IDirect3DSurface9_Release(s);
			g_first_target = s;
		}
		bool is_back_buffer(IDirect3DDevice9* dev, IDirect3DSurface9* s)
		{
			if (s == g_first_target) return true;
			IDirect3DSurface9* bb = nullptr;
			if (FAILED(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return false;
			IDirect3DSurface9_Release(bb);
			return bb == s;
		}

		// The resource's id, writing its description and its contents if the file does not have them yet.
		uint32_t resource(IDirect3DDevice9* dev, IDirect3DBaseTexture9* t, IDirect3DSurface9* s, bool with_contents = true)
		{
			if (!t && !s) return 0;
			static int back_buffer_key;
			const auto direct = g_rec.known.find(s);
			const bool back_buffer = !t && (direct == g_rec.known.end() || !direct->second.id) && is_back_buffer(dev, s);
			void* key = t ? static_cast<void*>(t) : back_buffer ? static_cast<void*>(&back_buffer_key) : s;
			Known& k = g_rec.known[key];
			if (k.id && k.has_content && !k.dirty) return k.id;
			Resource r = describe(t, s);
			if (!k.id)
			{
				if (t) hold(t); else hold(s);
				k.id = ++g_rec.resources;
				k.target = (r.usage[0] & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) != 0;
				if (back_buffer) r.flags[0] |= ResBackBuffer;
				r.id[0] = k.id;
				record(TagResource, r);
			}
			if (!with_contents) return k.id;
			k.has_content = true;
			k.dirty = false;
			std::vector<uint8_t> data;
			Content c{};
			c.resource[0] = k.id;
			c.status[0] = t ? read_texture(dev, t, r, data) : read_target(dev, s, data);
			if (c.status[0] == ContentOk) c.blob[0] = blob(BlobTexture, data.data(), data.size());
			record(TagContent, c);
			return k.id;
		}

		// A surface as the texture it belongs to, with its face and level, or as itself.
		uint32_t surface(IDirect3DDevice9* dev, IDirect3DSurface9* s, uint32_t& sub)
		{
			sub = 0;
			if (!s) return 0;
			IDirect3DBaseTexture9* t = nullptr;
			if (FAILED(IDirect3DSurface9_GetContainer(s, IID_IDirect3DBaseTexture9, reinterpret_cast<void**>(&t))) || !t)
				return resource(dev, nullptr, s);
			const int32_t at = face_level_of(t, s);
			if (at < 0) note("A surface was not found among its texture's levels; level 0 is assumed");
			else sub = static_cast<uint32_t>(at);
			const uint32_t id = resource(dev, t, nullptr);
			IDirect3DBaseTexture9_Release(t);
			return id;
		}

		// ---------------------------------------------------------------- draw state
		uint32_t vertices_of(uint32_t type, uint32_t prims)
		{
			switch (type)
			{
			case D3DPT_POINTLIST: return prims;
			case D3DPT_LINELIST: return prims * 2;
			case D3DPT_LINESTRIP: return prims + 1;
			case D3DPT_TRIANGLELIST: return prims * 3;
			default: return prims + 2;
			}
		}

		uint32_t render_states(IDirect3DDevice9* dev)
		{
			DWORD v[kRenderStates];
			for (uint32_t i = 0; i < kRenderStates; ++i)
				if (i < D3DRS_ZENABLE || FAILED(IDirect3DDevice9_GetRenderState(dev, static_cast<D3DRENDERSTATETYPE>(i), &v[i]))) v[i] = kUnread;
			// The bridge client's value for a state nobody set. Colours can hold it for real.
			for (uint32_t i = 0; i < kRenderStates; ++i)
				if (v[i] == 0xfefefefe && i != D3DRS_FOGCOLOR && i != D3DRS_TEXTUREFACTOR && i != D3DRS_AMBIENT && i != D3DRS_BLENDFACTOR) v[i] = kUnread;
			return blob(BlobRenderStates, v, sizeof v);
		}
		DWORD sampler_index(uint32_t slot) { return slot < 16 ? slot : D3DDMAPSAMPLER + (slot - 16); }
		uint32_t sampler_states(IDirect3DDevice9* dev)
		{
			DWORD v[kSamplers][kSamplerStates];
			for (uint32_t s = 0; s < kSamplers; ++s)
				for (uint32_t i = 0; i < kSamplerStates; ++i)
					if (i == 0 || FAILED(IDirect3DDevice9_GetSamplerState(dev, sampler_index(s), static_cast<D3DSAMPLERSTATETYPE>(i), &v[s][i])))
						v[s][i] = kUnread;
			return blob(BlobSamplers, v, sizeof v);
		}
		uint32_t stage_states(IDirect3DDevice9* dev)
		{
			DWORD v[kStages][kStageStates];
			for (uint32_t s = 0; s < kStages; ++s)
				for (uint32_t i = 0; i < kStageStates; ++i)
					if (i == 0 || FAILED(IDirect3DDevice9_GetTextureStageState(dev, s, static_cast<D3DTEXTURESTAGESTATETYPE>(i), &v[s][i])))
						v[s][i] = kUnread;
			return blob(BlobStages, v, sizeof v);
		}
		uint32_t transforms(IDirect3DDevice9* dev)
		{
			D3DMATRIX m[kTransforms] = {};
			static const DWORD which[kTransforms] = { 2, 3, 16, 17, 18, 19, 20, 21, 22, 23, 256, 257, 258, 259 };
			for (uint32_t i = 0; i < kTransforms; ++i) IDirect3DDevice9_GetTransform(dev, static_cast<D3DTRANSFORMSTATETYPE>(which[i]), &m[i]);
			return blob(BlobTransforms, m, sizeof m);
		}
		uint32_t fixed_state(IDirect3DDevice9* dev, bool lights)
		{
			Fixed f{};
			static_assert(sizeof f.material == sizeof(D3DMATERIAL9) && sizeof f.lights[0].light == sizeof(D3DLIGHT9));
			IDirect3DDevice9_GetMaterial(dev, reinterpret_cast<D3DMATERIAL9*>(f.material));
			for (DWORD i = 0; i < 6; ++i) IDirect3DDevice9_GetClipPlane(dev, i, f.clip_planes[i]);
			for (DWORD i = 0; lights && i < 64 && f.light_count < 8; ++i)
			{
				BOOL on = FALSE;
				if (FAILED(IDirect3DDevice9_GetLightEnable(dev, i, &on)) || !on) continue;
				FixedLight& l = f.lights[f.light_count++];
				l.index = i;
				IDirect3DDevice9_GetLight(dev, i, reinterpret_cast<D3DLIGHT9*>(l.light));
			}
			return blob(BlobFixed, &f, sizeof f);
		}

		template <typename Shader> uint32_t shader_blob(Shader* s, uint32_t kind, HRESULT(*get)(Shader*, void*, UINT*))
		{
			if (!s) return 0;
			const auto it = g_rec.shaders.find(s);
			if (it != g_rec.shaders.end()) return it->second;
			hold(s);
			UINT n = 0;
			uint32_t id = 0;
			if (SUCCEEDED(get(s, nullptr, &n)) && n)
			{
				std::vector<uint8_t> code(n);
				if (SUCCEEDED(get(s, code.data(), &n))) id = blob(kind, code.data(), n);
			}
			if (!id) note("A shader's bytecode could not be read");
			g_rec.shaders[s] = id;
			return id;
		}

		void targets(IDirect3DDevice9* dev, uint32_t (&rt)[4], uint32_t (&rt_sub)[4], uint32_t (&ds)[1], uint32_t (&ds_sub)[1])
		{
			for (DWORD i = 0; i < 4; ++i)
			{
				IDirect3DSurface9* s = nullptr;
				if (FAILED(IDirect3DDevice9_GetRenderTarget(dev, i, &s)) || !s) continue;
				rt[i] = surface(dev, s, rt_sub[i]);
				IDirect3DSurface9_Release(s);
			}
			IDirect3DSurface9* z = nullptr;
			if (SUCCEEDED(IDirect3DDevice9_GetDepthStencilSurface(dev, &z)) && z)
			{
				ds[0] = surface(dev, z, ds_sub[0]);
				IDirect3DSurface9_Release(z);
			}
		}
		// SetRenderTarget(0) sets viewport and scissor to the whole target. The bridge client does that on its server
		// but goes on reporting the old values, so the right ones are kept here until the game sets its own.
		struct Stale { D3DVIEWPORT9 reported_v{}, right_v{}; RECT reported_r{}, right_r{}; bool v = false, r = false; } g_stale;
		void after_target(IDirect3DDevice9* dev, IDirect3DSurface9* s)
		{
			D3DSURFACE_DESC d{};
			if (!s || FAILED(IDirect3DSurface9_GetDesc(s, &d))) return;
			g_stale = {};
			g_stale.right_v = { 0, 0, d.Width, d.Height, 0.0f, 1.0f };
			g_stale.right_r = { 0, 0, static_cast<LONG>(d.Width), static_cast<LONG>(d.Height) };
			if (SUCCEEDED(IDirect3DDevice9_GetViewport(dev, &g_stale.reported_v))) g_stale.v = std::memcmp(&g_stale.reported_v, &g_stale.right_v, sizeof(D3DVIEWPORT9)) != 0;
			if (SUCCEEDED(IDirect3DDevice9_GetScissorRect(dev, &g_stale.reported_r))) g_stale.r = std::memcmp(&g_stale.reported_r, &g_stale.right_r, sizeof(RECT)) != 0;
		}

		void viewport(IDirect3DDevice9* dev, uint32_t (&vp)[4], float (&range)[2], int32_t (&scissor)[4])
		{
			D3DVIEWPORT9 v{};
			IDirect3DDevice9_GetViewport(dev, &v);
			if (g_stale.v && std::memcmp(&v, &g_stale.reported_v, sizeof v) == 0) v = g_stale.right_v;
			vp[0] = v.X; vp[1] = v.Y; vp[2] = v.Width; vp[3] = v.Height;
			range[0] = v.MinZ; range[1] = v.MaxZ;
			RECT r{};
			IDirect3DDevice9_GetScissorRect(dev, &r);
			if (g_stale.r && std::memcmp(&r, &g_stale.reported_r, sizeof r) == 0) r = g_stale.right_r;
			scissor[0] = r.left; scissor[1] = r.top; scissor[2] = r.right; scissor[3] = r.bottom;
		}

		// ---------------------------------------------------------------- vertices and indices
		// Reads bytes of a vertex or index buffer, from our copy when it is a dynamic one. Returns fewer bytes when the buffer ends.
		template <typename Buffer, typename Desc>
		bool read_buffer(Buffer* b, HRESULT(*get_desc)(Buffer*, Desc*), HRESULT(*lock)(Buffer*, UINT, UINT, void**), HRESULT(*unlock)(Buffer*),
			uint64_t offset, uint64_t size, std::vector<uint8_t>& out)
		{
			Desc d{};
			if (FAILED(get_desc(b, &d)) || offset >= d.Size) return false;
			const UINT n = static_cast<UINT>((std::min)(size, d.Size - offset));
			const auto sh = g_shadows.find(b);
			if (sh != g_shadows.end() && sh->second.filled)
			{
				out.assign(sh->second.data.begin() + static_cast<size_t>(offset), sh->second.data.begin() + static_cast<size_t>(offset) + n);
				return true;
			}
			void* p = nullptr;
			if (FAILED(lock(b, static_cast<UINT>(offset), n, &p)) || !p) return false;
			out.assign(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + n);
			unlock(b);
			return true;
		}
		HRESULT vb_desc(IDirect3DVertexBuffer9* b, D3DVERTEXBUFFER_DESC* d) { return IDirect3DVertexBuffer9_GetDesc(b, d); }
		HRESULT vb_lock(IDirect3DVertexBuffer9* b, UINT o, UINT n, void** p) { return IDirect3DVertexBuffer9_Lock(b, o, n, p, D3DLOCK_READONLY); }
		HRESULT vb_unlock(IDirect3DVertexBuffer9* b) { return IDirect3DVertexBuffer9_Unlock(b); }
		HRESULT ib_desc(IDirect3DIndexBuffer9* b, D3DINDEXBUFFER_DESC* d) { return IDirect3DIndexBuffer9_GetDesc(b, d); }
		HRESULT ib_lock(IDirect3DIndexBuffer9* b, UINT o, UINT n, void** p) { return IDirect3DIndexBuffer9_Lock(b, o, n, p, D3DLOCK_READONLY); }
		HRESULT ib_unlock(IDirect3DIndexBuffer9* b) { return IDirect3DIndexBuffer9_Unlock(b); }

		uint64_t range_key(void* buffer, uint64_t offset, uint64_t size)
		{
			const uint64_t k[4] = { reinterpret_cast<uintptr_t>(buffer), g_rec.versions[buffer], offset, size };
			return hash64(k, sizeof k, 7);
		}

		Range index_range(const uint8_t* p, uint32_t count, bool wide)
		{
			Range r{ 0, 0xffffffffu, 0 };
			for (uint32_t i = 0; i < count; ++i)
			{
				uint32_t v = 0;
				std::memcpy(&v, p + size_t(i) * (wide ? 4 : 2), wide ? 4 : 2);
				r.lo = (std::min)(r.lo, v);
				r.hi = (std::max)(r.hi, v);
			}
			if (!count) r.lo = 0;
			r.blob = blob(BlobIndices, p, size_t(count) * (wide ? 4 : 2));
			return r;
		}

		struct UserData { const void* vertices = nullptr; UINT stride = 0; const void* indices = nullptr; D3DFORMAT index_format = D3DFMT_UNKNOWN; };

		void record_draw(IDirect3DDevice9* dev, uint32_t call, D3DPRIMITIVETYPE type, uint32_t prims, int32_t base, uint32_t min_index,
			uint32_t num_vertices, uint32_t start, const UserData& up)
		{
			Inside inside;
			Draw d{};
			d.frame[0] = g_rec.frame;
			d.number[0] = g_rec.number++;
			d.call[0] = call;
			d.prim_type[0] = type;
			d.prim_count[0] = prims;
			d.base_vertex[0] = base;
			d.min_index[0] = min_index;
			d.num_vertices[0] = num_vertices;
			d.start[0] = start;

			IDirect3DVertexShader9* vs = nullptr;
			IDirect3DPixelShader9* ps = nullptr;
			IDirect3DDevice9_GetVertexShader(dev, &vs);
			IDirect3DDevice9_GetPixelShader(dev, &ps);
			d.vs_pointer[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(vs));
			d.ps_pointer[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ps));
			d.vs[0] = shader_blob<IDirect3DVertexShader9>(vs, BlobVs, [](IDirect3DVertexShader9* s, void* p, UINT* n) { return IDirect3DVertexShader9_GetFunction(s, p, n); });
			d.ps[0] = shader_blob<IDirect3DPixelShader9>(ps, BlobPs, [](IDirect3DPixelShader9* s, void* p, UINT* n) { return IDirect3DPixelShader9_GetFunction(s, p, n); });

			float vf[256][4] = {}, pf[224][4] = {};
			int vi[16][4] = {}, pi[16][4] = {};
			BOOL vb[16] = {}, pb[16] = {};
			if (vs)
			{
				if (FAILED(IDirect3DDevice9_GetVertexShaderConstantF(dev, 0, &vf[0][0], 256))) note("Vertex shader constants could not be read");
				IDirect3DDevice9_GetVertexShaderConstantI(dev, 0, &vi[0][0], 16);
				IDirect3DDevice9_GetVertexShaderConstantB(dev, 0, vb, 16);
				d.vs_f[0] = blob(BlobConstants, vf, sizeof vf);
				d.vs_i[0] = blob(BlobConstants, vi, sizeof vi);
				d.vs_b[0] = blob(BlobConstants, vb, sizeof vb);
			}
			if (ps)
			{
				if (FAILED(IDirect3DDevice9_GetPixelShaderConstantF(dev, 0, &pf[0][0], 224))) note("Pixel shader constants could not be read");
				IDirect3DDevice9_GetPixelShaderConstantI(dev, 0, &pi[0][0], 16);
				IDirect3DDevice9_GetPixelShaderConstantB(dev, 0, pb, 16);
				d.ps_f[0] = blob(BlobConstants, pf, sizeof pf);
				d.ps_i[0] = blob(BlobConstants, pi, sizeof pi);
				d.ps_b[0] = blob(BlobConstants, pb, sizeof pb);
			}

			bool uses[kStreams] = {};
			IDirect3DVertexDeclaration9* decl = nullptr;
			IDirect3DDevice9_GetVertexDeclaration(dev, &decl);
			DWORD fvf = 0;
			IDirect3DDevice9_GetFVF(dev, &fvf);
			d.fvf[0] = fvf;
			if (decl)
			{
				D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1];
				UINT n = 0;
				if (SUCCEEDED(IDirect3DVertexDeclaration9_GetDeclaration(decl, nullptr, &n)) && n <= MAXD3DDECLLENGTH + 1 &&
					SUCCEEDED(IDirect3DVertexDeclaration9_GetDeclaration(decl, e, &n)))
				{
					d.decl[0] = blob(BlobDecl, e, n * sizeof e[0]);
					for (UINT i = 0; i < n; ++i) if (e[i].Stream < kStreams) uses[e[i].Stream] = true;
				}
				IDirect3DVertexDeclaration9_Release(decl);
			}
			else uses[0] = true;

			// Indices, and with them the vertices really used: many games pass a wrong or a whole-buffer range.
			const bool indexed = call == 2 || call == 4;
			uint32_t first = start, count = vertices_of(type, prims);
			std::vector<uint8_t> data;
			if (indexed)
			{
				Range r{};
				if (call == 4)
				{
					const bool wide = up.index_format == D3DFMT_INDEX32;
					r = index_range(static_cast<const uint8_t*>(up.indices), count, wide);
					d.index_format[0] = up.index_format;
				}
				else
				{
					IDirect3DIndexBuffer9* ib = nullptr;
					IDirect3DDevice9_GetIndices(dev, &ib);
					D3DINDEXBUFFER_DESC desc{};
					if (ib) IDirect3DIndexBuffer9_GetDesc(ib, &desc);
					const uint32_t size = desc.Format == D3DFMT_INDEX32 ? 4 : 2;
					d.index_format[0] = desc.Format;
					d.index_pointer[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ib));
					if (ib)
					{
						hold(ib);
						const uint64_t key = range_key(ib, uint64_t(start) * size, uint64_t(count) * size);
						const auto it = g_rec.ranges.find(key);
						if (it != g_rec.ranges.end()) r = it->second;
						else if (read_buffer<IDirect3DIndexBuffer9, D3DINDEXBUFFER_DESC>(ib, ib_desc, ib_lock, ib_unlock, uint64_t(start) * size, uint64_t(count) * size, data))
							g_rec.ranges[key] = r = index_range(data.data(), static_cast<uint32_t>(data.size() / size), size == 4);
						else note("An index buffer could not be read");
						IDirect3DIndexBuffer9_Release(ib);
					}
				}
				d.index_blob[0] = r.blob;
				d.index_min[0] = r.lo;
				d.index_max[0] = r.hi;
				first = call == 4 ? r.lo : static_cast<uint32_t>(base + static_cast<int32_t>(r.lo));
				count = r.hi - r.lo + 1;
				if (call == 2 && (r.lo < min_index || r.hi >= min_index + num_vertices)) g_rec.late_ranges++;
			}

			UINT freq[kStreams];
			for (UINT s = 0; s < kStreams; ++s) { freq[s] = 1; IDirect3DDevice9_GetStreamSourceFreq(dev, s, &freq[s]); d.stream_freq[s] = freq[s]; }
			const uint32_t instances = (freq[0] & D3DSTREAMSOURCE_INDEXEDDATA) ? freq[0] & 0x3fffffff : 1;
			if (up.vertices)
			{
				d.stream_stride[0] = up.stride;
				d.stream_first[0] = first;
				d.stream_blob[0] = blob(BlobVertices, static_cast<const uint8_t*>(up.vertices) + size_t(first) * up.stride, size_t(count) * up.stride);
			}
			else
				for (UINT s = 0; s < kStreams; ++s)
				{
					if (!uses[s]) continue;
					IDirect3DVertexBuffer9* b = nullptr;
					UINT offset = 0, stride = 0;
					IDirect3DDevice9_GetStreamSource(dev, s, &b, &offset, &stride);
					d.stream_offset[s] = offset;
					d.stream_stride[s] = stride;
					d.stream_pointer[s] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b));
					if (!b) continue;
					hold(b);
					uint32_t f = first, n = count;
					if (freq[s] & D3DSTREAMSOURCE_INSTANCEDATA)
					{
						const uint32_t div = (std::max)(1u, static_cast<uint32_t>(freq[s] & 0x3fffffff));
						f = 0;
						n = (instances + div - 1) / div;
					}
					if (stride == 0) { f = 0; n = 1; }
					d.stream_first[s] = f;
					const uint64_t from = offset + uint64_t(f) * stride, size = stride ? uint64_t(n) * stride : 64;
					const uint64_t key = range_key(b, from, size);
					const auto it = g_rec.ranges.find(key);
					if (it != g_rec.ranges.end()) d.stream_blob[s] = it->second.blob;
					else if (read_buffer<IDirect3DVertexBuffer9, D3DVERTEXBUFFER_DESC>(b, vb_desc, vb_lock, vb_unlock, from, size, data))
					{
						d.stream_blob[s] = blob(BlobVertices, data.data(), data.size());
						g_rec.ranges[key] = { d.stream_blob[s], 0, 0 };
					}
					else { g_rec.unread_streams++; note("A vertex buffer could not be read, or the draw reads past its end"); }
					IDirect3DVertexBuffer9_Release(b);
				}

			d.render_states[0] = render_states(dev);
			d.samplers[0] = sampler_states(dev);
			d.stages[0] = stage_states(dev);
			d.transforms[0] = transforms(dev);
			d.fixed[0] = fixed_state(dev, vs == nullptr);
			viewport(dev, d.viewport, d.depth_range, d.scissor);
			targets(dev, d.rt, d.rt_sub, d.ds, d.ds_sub);
			for (uint32_t s = 0; s < kSamplers; ++s)
			{
				IDirect3DBaseTexture9* t = nullptr;
				if (FAILED(IDirect3DDevice9_GetTexture(dev, sampler_index(s), &t)) || !t) continue;
				d.texture[s] = resource(dev, t, nullptr);
				IDirect3DBaseTexture9_Release(t);
			}
			if (vs) IDirect3DVertexShader9_Release(vs);
			if (ps) IDirect3DPixelShader9_Release(ps);
			record(TagDraw, d);
			g_rec.draws++;
		}

		// ---------------------------------------------------------------- start and end
		void finish(bool complete)
		{
			g_recording = false;
			if (!g_rec.file) return;
			End e{};
			e.chunks[0] = g_rec.chunks;
			e.blobs[0] = g_rec.blobs;
			e.draws[0] = g_rec.draws;
			e.frames[0] = g_rec.frame;
			if (complete) record(TagEnd, e);
			if (fclose(g_rec.file) != 0) g_rec.failed = "the file could not be written, is the disk full?";
			g_rec.file = nullptr;
			for (IUnknown* u : g_rec.held) IUnknown_Release(u);
			for (const auto& [text, n] : g_rec.notes) logf("  note (%u times): %s\n", n, text.c_str());
			if (complete && !g_rec.failed && MoveFileExW(g_rec.part.c_str(), g_rec.path.c_str(), MOVEFILE_REPLACE_EXISTING))
				logf("Frame recording finished: %ls, %u frames, %u draws, %u resources, %.1f MB, %lu ms\n", g_rec.path.c_str(), g_rec.frame, g_rec.draws,
					g_rec.resources, g_rec.bytes / 1048576.0, GetTickCount() - g_rec.started);
			else logf("Frame recording FAILED (%s); %ls is incomplete\n", g_rec.failed ? g_rec.failed : "the device was reset",
					g_rec.part.c_str());
			g_rec = Recording{};
		}

		void begin(IDirect3DDevice9* dev, uint32_t frames)
		{
			g_rec = Recording{};
			SYSTEMTIME t;
			GetLocalTime(&t);
			wchar_t stamp[32];
			swprintf(stamp, 32, L"_%02u%02u%02u_%02u%02u%02u", t.wYear % 100, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
			g_rec.path = g_base + stamp + L".framecap";
			g_rec.part = g_rec.path + L".part";
			g_rec.file = _wfopen(g_rec.part.c_str(), L"wb");
			if (!g_rec.file) { logf("Frame recording: cannot write %ls\n", g_rec.part.c_str()); return; }
			setvbuf(g_rec.file, nullptr, _IOFBF, 1 << 20);
			g_rec.frames_wanted = frames;
			g_rec.started = GetTickCount();
			const std::string s = schema();
			const uint32_t head[2] = { kVersion, static_cast<uint32_t>(s.size()) };
			write(kMagic, 8);
			write(head, 8);
			write(s.data(), s.size());

			IDirect3D9* d3d = nullptr;
			D3DADAPTER_IDENTIFIER9 id{};
			if (SUCCEEDED(IDirect3DDevice9_GetDirect3D(dev, &d3d)) && d3d)
			{
				IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id);
				IDirect3D9_Release(d3d);
			}
			IDirect3DSurface9* bb = nullptr;
			D3DSURFACE_DESC d{};
			if (SUCCEEDED(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
			{
				IDirect3DSurface9_GetDesc(bb, &d);
				IDirect3DSurface9_Release(bb);
			}
			wchar_t exe[MAX_PATH];
			GetModuleFileNameW(nullptr, exe, MAX_PATH);
			const wchar_t* name = wcsrchr(exe, L'\\');
			std::string adapter = id.Description;
			for (char& c : adapter) if (c == '"' || c == '\\') c = ' ';
			char info[1024];
			const int n = snprintf(info, sizeof info,
				"{\"exe\": \"%ls\", \"chain\": \"%s\", \"adapter\": \"%s\", \"create_flags\": %lu, \"width\": %u, \"height\": %u, \"format\": %u, \"ms_type\": %u}",
				name ? name + 1 : exe, g_chain.c_str(), adapter.c_str(), g_create_flags, d.Width, d.Height, d.Format, d.MultiSampleType);
			chunk(TagInfo, info, static_cast<uint32_t>(n));
			logf("Frame recording started: %u frame(s)\n", frames);
			g_recording = true;
		}

		// Runs f while recording. A 32-bit game can be out of memory: the recording then ends, the game goes on.
		template <typename F> void guarded(F f)
		{
			if (!g_recording) return;
			std::lock_guard lock(g_mtx);
			if (!g_recording) return;
			Inside inside;
			try { f(); }
			catch (const std::exception&) { g_rec.failed = "the game ran out of memory"; }
			if (g_rec.failed) finish(false);
		}

		// ---------------------------------------------------------------- device hooks
		void end_frame(IDirect3DDevice9* d)
		{
			std::lock_guard lock(g_mtx);
			if (g_recording) guarded([&] {
				Present p{};
				p.frame[0] = g_rec.frame;
				IDirect3DSurface9* bb = nullptr;
				p.status[0] = ContentFailed;
				if (SUCCEEDED(IDirect3DDevice9_GetBackBuffer(d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
				{
					std::vector<uint8_t> data;
					// Without contents: they would be the finished picture, which a replay must draw and not be given.
					p.resource[0] = resource(d, nullptr, bb, false);
					p.status[0] = read_target(d, bb, data);
					if (p.status[0] == ContentOk) p.blob[0] = blob(BlobTexture, data.data(), data.size());
					IDirect3DSurface9_Release(bb);
				}
				record(TagPresent, p);
				g_rec.number = 0;
				if (++g_rec.frame >= g_rec.frames_wanted) finish(true);
			});
			else
			{
				static bool down_before = false;
				static uint32_t tick = 0;
				const bool down = g_keys && (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
				uint32_t frames = down && !down_before ? 1 : 0;
				down_before = down;
				if (++tick % 10 == 0)
				{
					const std::wstring trigger = g_base + L"_record.trigger";
					if (FILE* f = _wfopen(trigger.c_str(), L"r"))
					{
						unsigned n = 0;
						if (fscanf(f, "%u", &n) != 1 || n == 0) n = 1;
						fclose(f);
						if (DeleteFileW(trigger.c_str())) frames = (std::min)(n, 100u);
					}
				}
				if (frames) begin(d, frames);
			}
		}

		HRESULT STDMETHODCALLTYPE hk_Present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND c, const RGNDATA* e)
		{
			end_frame(d);
			return ORIG(d, Present)(d, a, b, c, e);
		}

		HRESULT STDMETHODCALLTYPE hk_PresentEx(IDirect3DDevice9Ex* d, const RECT* a, const RECT* b, HWND c, const RGNDATA* e, DWORD flags)
		{
			end_frame(reinterpret_cast<IDirect3DDevice9*>(d));
			return ORIG(d, PresentEx)(d, a, b, c, e, flags);
		}

		HRESULT STDMETHODCALLTYPE hk_Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp)
		{
			{ std::lock_guard lock(g_mtx); if (g_recording) finish(false); }
			const HRESULT hr = ORIG(d, Reset)(d, pp);
			if (SUCCEEDED(hr)) { std::lock_guard lock(g_mtx); remember_first_target(d); }
			return hr;
		}

		HRESULT STDMETHODCALLTYPE hk_ResetEx(IDirect3DDevice9Ex* d, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode)
		{
			{ std::lock_guard lock(g_mtx); if (g_recording) finish(false); }
			const HRESULT hr = ORIG(d, ResetEx)(d, pp, mode);
			if (SUCCEEDED(hr)) { std::lock_guard lock(g_mtx); remember_first_target(reinterpret_cast<IDirect3DDevice9*>(d)); }
			return hr;
		}

		HRESULT STDMETHODCALLTYPE hk_DrawPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT start, UINT n)
		{
			guarded([&] { record_draw(d, 1, t, n, 0, 0, 0, start, {}); });
			return ORIG(d, DrawPrimitive)(d, t, start, n);
		}
		HRESULT STDMETHODCALLTYPE hk_DrawIndexedPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minv, UINT nv, UINT start, UINT n)
		{
			guarded([&] { record_draw(d, 2, t, n, base, minv, nv, start, {}); });
			return ORIG(d, DrawIndexedPrimitive)(d, t, base, minv, nv, start, n);
		}
		HRESULT STDMETHODCALLTYPE hk_DrawPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT n, const void* v, UINT stride)
		{
			if (v) guarded([&] { record_draw(d, 3, t, n, 0, 0, 0, 0, { v, stride }); });
			return ORIG(d, DrawPrimitiveUP)(d, t, n, v, stride);
		}
		HRESULT STDMETHODCALLTYPE hk_DrawIndexedPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT minv, UINT nv, UINT n, const void* idx,
			D3DFORMAT ifmt, const void* v, UINT stride)
		{
			if (v && idx) guarded([&] { record_draw(d, 4, t, n, 0, minv, nv, 0, { v, stride, idx, ifmt }); });
			return ORIG(d, DrawIndexedPrimitiveUP)(d, t, minv, nv, n, idx, ifmt, v, stride);
		}

		HRESULT STDMETHODCALLTYPE hk_Clear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD f, D3DCOLOR c, float z, DWORD s)
		{
			guarded([&] {
				Clear k{};
				k.frame[0] = g_rec.frame;
				k.number[0] = g_rec.number++;
				k.flags[0] = f; k.color[0] = c; k.z[0] = z; k.stencil[0] = s;
				if (n && r) { k.rect_count[0] = n; k.rects[0] = blob(BlobRects, r, n * sizeof(D3DRECT)); }
				viewport(d, k.viewport, k.depth_range, k.scissor);
				DWORD on = 0;
				IDirect3DDevice9_GetRenderState(d, D3DRS_SCISSORTESTENABLE, &on);
				k.scissor_enable[0] = on;
				targets(d, k.rt, k.rt_sub, k.ds, k.ds_sub);
				record(TagClear, k);
			});
			return ORIG(d, Clear)(d, n, r, f, c, z, s);
		}

		HRESULT STDMETHODCALLTYPE hk_SetRenderTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* s)
		{
			const HRESULT hr = ORIG(d, SetRenderTarget)(d, i, s);
			if (i == 0 && SUCCEEDED(hr)) { std::lock_guard lock(g_mtx); after_target(d, s); }
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_SetViewport(IDirect3DDevice9* d, const D3DVIEWPORT9* v)
		{
			{ std::lock_guard lock(g_mtx); g_stale.v = false; }
			return ORIG(d, SetViewport)(d, v);
		}
		HRESULT STDMETHODCALLTYPE hk_SetScissorRect(IDirect3DDevice9* d, const RECT* r)
		{
			{ std::lock_guard lock(g_mtx); g_stale.r = false; }
			return ORIG(d, SetScissorRect)(d, r);
		}

		void rect_of(const RECT* r, uint32_t (&has)[1], int32_t (&out)[4])
		{
			if (!r) return;
			has[0] = 1;
			out[0] = r->left; out[1] = r->top; out[2] = r->right; out[3] = r->bottom;
		}

		HRESULT STDMETHODCALLTYPE hk_StretchRect(IDirect3DDevice9* d, IDirect3DSurface9* a, const RECT* ar, IDirect3DSurface9* b, const RECT* br,
			D3DTEXTUREFILTERTYPE f)
		{
			if (!t_inside && a && b) guarded([&] {
				Stretch s{};
				s.frame[0] = g_rec.frame;
				s.number[0] = g_rec.number++;
				s.src[0] = surface(d, a, s.src_sub[0]);
				s.dst[0] = surface(d, b, s.dst_sub[0]);
				rect_of(ar, s.has_src_rect, s.src_rect);
				rect_of(br, s.has_dst_rect, s.dst_rect);
				s.filter[0] = f;
				record(TagStretch, s);
			});
			return ORIG(d, StretchRect)(d, a, ar, b, br, f);
		}
		HRESULT STDMETHODCALLTYPE hk_ColorFill(IDirect3DDevice9* d, IDirect3DSurface9* s, const RECT* r, D3DCOLOR c)
		{
			if (!t_inside && s) guarded([&] {
				ColorFill k{};
				k.frame[0] = g_rec.frame;
				k.number[0] = g_rec.number++;
				k.resource[0] = surface(d, s, k.sub[0]);
				rect_of(r, k.has_rect, k.rect);
				k.color[0] = c;
				record(TagColorFill, k);
			});
			return ORIG(d, ColorFill)(d, s, r, c);
		}

		// ---------------------------------------------------------------- resources that change while we record
		void changed(void* texture)
		{
			std::lock_guard lock(g_mtx);
			const auto it = g_rec.known.find(texture);
			if (it != g_rec.known.end()) it->second.dirty = true;
		}
		void changed_surface(IDirect3DSurface9* s)
		{
			IDirect3DBaseTexture9* t = nullptr;
			if (SUCCEEDED(IDirect3DSurface9_GetContainer(s, IID_IDirect3DBaseTexture9, reinterpret_cast<void**>(&t))) && t)
			{
				changed(t);
				IDirect3DBaseTexture9_Release(t);
			}
			else changed(s);
		}
		HRESULT STDMETHODCALLTYPE hk_UpdateSurface(IDirect3DDevice9* d, IDirect3DSurface9* a, const RECT* r, IDirect3DSurface9* b, const POINT* p)
		{
			const HRESULT hr = ORIG(d, UpdateSurface)(d, a, r, b, p);
			if (g_recording && b) changed_surface(b);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_UpdateTexture(IDirect3DDevice9* d, IDirect3DBaseTexture9* a, IDirect3DBaseTexture9* b)
		{
			const HRESULT hr = ORIG(d, UpdateTexture)(d, a, b);
			if (g_recording && b) changed(b);
			return hr;
		}
		void wrote(void* texture, uint32_t face_level) { std::lock_guard lock(g_mtx); g_written_levels[texture].insert(face_level); }
		// A new texture can get the address of one that is gone.
		void forget_texture(void* texture) { std::lock_guard lock(g_mtx); g_written_levels.erase(texture); g_volumes.erase(texture); }
		HRESULT STDMETHODCALLTYPE hk_TexUnlock(IDirect3DTexture9* t, UINT level)
		{
			if (!t_inside) { wrote(t, level); if (g_recording) changed(t); }
			return ORIG(t, UnlockRect)(t, level);
		}
		HRESULT STDMETHODCALLTYPE hk_CubeUnlock(IDirect3DCubeTexture9* t, D3DCUBEMAP_FACES f, UINT level)
		{
			if (!t_inside) { wrote(t, f * 256 + level); if (g_recording) changed(t); }
			return ORIG(t, UnlockRect)(t, f, level);
		}
		HRESULT STDMETHODCALLTYPE hk_VolUnlock(IDirect3DVolumeTexture9* t, UINT level)
		{
			if (!t_inside)
			{
				std::lock_guard lock(g_mtx);
				const auto it = g_volumes.find(t);
				VolumeLevel* v = it != g_volumes.end() && level < it->second.size() ? &it->second[level] : nullptr;
				D3DVOLUME_DESC d{};
				uint32_t row, rows, box_row, box_rows, skip_row, skip_rows;
				if (v && v->locked && v->write && SUCCEEDED(IDirect3DVolumeTexture9_GetLevelDesc(t, level, &d)) && surface_layout(d.Format, d.Width, d.Height, row, rows) &&
					surface_layout(d.Format, v->w, v->h, box_row, box_rows) && surface_layout(d.Format, v->x, v->y, skip_row, skip_rows))
				{
					v->data.resize(size_t(row) * rows * d.Depth);
					for (UINT z = 0; z < v->d; ++z)
						for (uint32_t y = 0; y < box_rows; ++y)
							std::memcpy(&v->data[(size_t(v->z + z) * rows + skip_rows + y) * row + skip_row], v->locked + ptrdiff_t(z) * v->slice_pitch + ptrdiff_t(y) * v->row_pitch, box_row);
				}
				if (v) v->locked = nullptr;
				if (g_recording) changed(t);
			}
			return ORIG(t, UnlockBox)(t, level);
		}
		HRESULT STDMETHODCALLTYPE hk_VolLock(IDirect3DVolumeTexture9* t, UINT level, D3DLOCKED_BOX* b, const D3DBOX* box, DWORD flags)
		{
			const HRESULT hr = ORIG(t, LockBox)(t, level, b, box, flags);
			D3DVOLUME_DESC d{};
			if (!t_inside && SUCCEEDED(hr) && b && SUCCEEDED(IDirect3DVolumeTexture9_GetLevelDesc(t, level, &d)))
			{
				std::lock_guard lock(g_mtx);
				auto& levels = g_volumes[t];
				if (levels.size() <= level) levels.resize(level + 1);
				VolumeLevel& v = levels[level];
				v.locked = static_cast<uint8_t*>(b->pBits);
				v.row_pitch = b->RowPitch;
				v.slice_pitch = b->SlicePitch;
				v.x = box ? box->Left : 0; v.y = box ? box->Top : 0; v.z = box ? box->Front : 0;
				v.w = box ? box->Right - box->Left : d.Width; v.h = box ? box->Bottom - box->Top : d.Height; v.d = box ? box->Back - box->Front : d.Depth;
				v.write = !(flags & D3DLOCK_READONLY);
			}
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_SurfUnlock(IDirect3DSurface9* s)
		{
			if (!t_inside)
			{
				Inside inside;
				IDirect3DBaseTexture9* t = nullptr;
				if (SUCCEEDED(IDirect3DSurface9_GetContainer(s, IID_IDirect3DBaseTexture9, reinterpret_cast<void**>(&t))) && t)
				{
					const int32_t at = face_level_of(t, s);
					if (at >= 0) wrote(t, static_cast<uint32_t>(at));
					IDirect3DBaseTexture9_Release(t);
				}
				if (g_recording) changed_surface(s);
			}
			return ORIG(s, UnlockRect)(s);
		}

		HRESULT STDMETHODCALLTYPE hk_CreateTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DTexture9** o, HANDLE* s)
		{
			const HRESULT hr = ORIG(d, CreateTexture)(d, w, h, l, u, f, p, o, s);
			if (SUCCEEDED(hr) && o && *o)
			{
				static std::unordered_set<void*> seen;
				std::lock_guard lock(g_mtx);
				forget_texture(*o);
				if (seen.insert((*o)->lpVtbl).second)
				{
					PATCH(*o, UnlockRect, hk_TexUnlock);
					IDirect3DSurface9* level = nullptr;
					if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(*o, 0, &level)) && level)
					{
						PATCH(level, UnlockRect, hk_SurfUnlock);
						IDirect3DSurface9_Release(level);
					}
				}
			}
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_CreateCubeTexture(IDirect3DDevice9* d, UINT e, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DCubeTexture9** o, HANDLE* s)
		{
			const HRESULT hr = ORIG(d, CreateCubeTexture)(d, e, l, u, f, p, o, s);
			if (SUCCEEDED(hr) && o && *o) { PATCH(*o, UnlockRect, hk_CubeUnlock); forget_texture(*o); }
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_CreateVolumeTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT dp, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p,
			IDirect3DVolumeTexture9** o, HANDLE* s)
		{
			const HRESULT hr = ORIG(d, CreateVolumeTexture)(d, w, h, dp, l, u, f, p, o, s);
			if (SUCCEEDED(hr) && o && *o) { PATCH(*o, LockBox, hk_VolLock); PATCH(*o, UnlockBox, hk_VolUnlock); forget_texture(*o); }
			return hr;
		}

		void locked(void* buffer, UINT offset, UINT size, void** p, DWORD flags, HRESULT hr)
		{
			if (t_inside || FAILED(hr) || !p) return;
			std::lock_guard lock(g_mtx);
			if (g_recording && !(flags & D3DLOCK_READONLY)) g_rec.versions[buffer]++;
			const auto it = g_shadows.find(buffer);
			if (it == g_shadows.end()) return;
			Shadow& s = it->second;
			const UINT total = static_cast<UINT>(s.data.size());
			s.locked = static_cast<uint8_t*>(*p);
			s.offset = (std::min)(offset, total);
			s.size = size ? (std::min)(size, total - s.offset) : total - s.offset;
			s.write = !(flags & D3DLOCK_READONLY);
		}
		void unlocking(void* buffer)
		{
			if (t_inside) return;
			std::lock_guard lock(g_mtx);
			const auto it = g_shadows.find(buffer);
			if (it == g_shadows.end() || !it->second.locked) return;
			Shadow& s = it->second;
			if (s.write && s.size) { std::memcpy(&s.data[s.offset], s.locked, s.size); s.filled = true; }
			s.locked = nullptr;
		}
		void created(void* buffer, UINT size, DWORD usage)
		{
			std::lock_guard lock(g_mtx);
			g_shadows.erase(buffer);   // the address may have belonged to a buffer that is gone
			if (usage & D3DUSAGE_DYNAMIC) g_shadows[buffer].data.resize(size);
		}
		HRESULT STDMETHODCALLTYPE hk_VbLock(IDirect3DVertexBuffer9* b, UINT o, UINT n, void** p, DWORD f)
		{
			const HRESULT hr = ORIG(b, Lock)(b, o, n, p, f);
			locked(b, o, n, p, f, hr);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_VbUnlock(IDirect3DVertexBuffer9* b) { unlocking(b); return ORIG(b, Unlock)(b); }
		HRESULT STDMETHODCALLTYPE hk_IbLock(IDirect3DIndexBuffer9* b, UINT o, UINT n, void** p, DWORD f)
		{
			const HRESULT hr = ORIG(b, Lock)(b, o, n, p, f);
			locked(b, o, n, p, f, hr);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_IbUnlock(IDirect3DIndexBuffer9* b) { unlocking(b); return ORIG(b, Unlock)(b); }

		HRESULT STDMETHODCALLTYPE hk_CreateVertexBuffer(IDirect3DDevice9* d, UINT len, DWORD u, DWORD fvf, D3DPOOL p, IDirect3DVertexBuffer9** o, HANDLE* s)
		{
			const HRESULT hr = ORIG(d, CreateVertexBuffer)(d, len, u, fvf, p, o, s);
			if (SUCCEEDED(hr) && o && *o) { PATCH(*o, Lock, hk_VbLock); PATCH(*o, Unlock, hk_VbUnlock); created(*o, len, u); }
			return hr;
		}
		HRESULT STDMETHODCALLTYPE hk_CreateIndexBuffer(IDirect3DDevice9* d, UINT len, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DIndexBuffer9** o, HANDLE* s)
		{
			const HRESULT hr = ORIG(d, CreateIndexBuffer)(d, len, u, f, p, o, s);
			if (SUCCEEDED(hr) && o && *o) { PATCH(*o, Lock, hk_IbLock); PATCH(*o, Unlock, hk_IbUnlock); created(*o, len, u); }
			return hr;
		}
	}

	void install(IDirect3DDevice9* dev, IDirect3DDevice9Ex* ex, unsigned long create_flags, const std::wstring& path_base,
		const char* chain, FILE* log, bool keys)
	{
		std::lock_guard lock(g_mtx);
		g_log = log;
		g_base = path_base;
		g_chain = chain;
		g_create_flags = create_flags;
		g_keys = keys;
#define HOOK(name) PATCH(dev, name, hk_##name)
		HOOK(Present); HOOK(Reset); HOOK(DrawPrimitive); HOOK(DrawIndexedPrimitive); HOOK(DrawPrimitiveUP); HOOK(DrawIndexedPrimitiveUP);
		HOOK(SetRenderTarget); HOOK(SetViewport); HOOK(SetScissorRect); HOOK(Clear); HOOK(StretchRect); HOOK(ColorFill); HOOK(UpdateSurface); HOOK(UpdateTexture); HOOK(CreateTexture);
		HOOK(CreateCubeTexture); HOOK(CreateVolumeTexture); HOOK(CreateVertexBuffer); HOOK(CreateIndexBuffer);
#undef HOOK
		if (ex) { PATCH(ex, PresentEx, hk_PresentEx); PATCH(ex, ResetEx, hk_ResetEx); }
		remember_first_target(dev);
		// A pure device refuses to report its state on the real D3D9 runtime. The recorder needs it.
		DWORD v = 0;
		if (FAILED(IDirect3DDevice9_GetRenderState(dev, D3DRS_ZENABLE, &v)))
			logf("Frame recorder: this device does not report its state (created pure?), so recordings will miss it\n");
		logf("Frame recorder ready: %sa file named %ls_record.trigger with the number of frames in it\n", keys ? "F11, or " : "", path_base.substr(path_base.find_last_of(L"\\/") + 1).c_str());
	}
}
