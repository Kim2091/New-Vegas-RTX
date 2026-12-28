#include "player.hpp"
#include <algorithm>
#include <cstring>

using namespace framecap;

namespace
{
	uint32_t level_size(uint32_t v, uint32_t level) { return (std::max)(1u, v >> level); }

	void copy_rows(void* to, INT pitch, const uint8_t* from, uint32_t row, uint32_t rows)
	{
		for (uint32_t y = 0; y < rows; ++y) std::memcpy(static_cast<uint8_t*>(to) + ptrdiff_t(y) * pitch, from + size_t(y) * row, row);
	}
}

const std::vector<uint8_t>& Player::state(uint32_t blob)
{
	const auto it = small_.find(blob);
	return it != small_.end() ? it->second : small_[blob] = file.blob(blob);
}

std::vector<uint8_t> Player::shader(uint32_t blob)
{
	if (!shader_dir.empty())
	{
		const std::string path = shader_dir + "/" + std::to_string(blob) + ".shader";
		if (FILE* f = fopen(path.c_str(), "rb"))
		{
			std::vector<uint8_t> d;
			uint8_t b[4096];
			for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) d.insert(d.end(), b, b + n);
			fclose(f);
			problem("(as asked) shader replaced from the shader folder");
			return d;
		}
	}
	return file.blob(blob);
}

Player::Object& Player::object(uint32_t id)
{
	Object& o = objects_[id];
	if (o.texture || o.surface) return o;
	const Resource& r = file.resources.at(id);
	const auto fmt = static_cast<D3DFORMAT>(r.format[0]);
	const auto ms = static_cast<D3DMULTISAMPLE_TYPE>(r.ms_type[0]);
	o.target = (r.usage[0] & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) != 0;
	// A texture in system memory cannot be bound; the bridge and DXVK accept one, so it is recreated as a managed one.
	const D3DPOOL pool = r.pool[0] == D3DPOOL_DEFAULT ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
	// A default-pool texture the CPU cannot write is filled through a copy, see upload().
	switch (r.kind[0])
	{
	case ResTexture:
		check(dev->CreateTexture(r.width[0], r.height[0], r.levels[0], r.usage[0], fmt, pool, reinterpret_cast<IDirect3DTexture9**>(&o.texture), nullptr), "CreateTexture");
		break;
	case ResCube:
		check(dev->CreateCubeTexture(r.width[0], r.levels[0], r.usage[0], fmt, pool, reinterpret_cast<IDirect3DCubeTexture9**>(&o.texture), nullptr), "CreateCubeTexture");
		break;
	case ResVolume:
		check(dev->CreateVolumeTexture(r.width[0], r.height[0], r.depth[0], r.levels[0], r.usage[0], fmt, pool,
			reinterpret_cast<IDirect3DVolumeTexture9**>(&o.texture), nullptr), "CreateVolumeTexture");
		break;
	default:
		if (r.flags[0] & ResBackBuffer) check(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &o.surface), "GetBackBuffer");
		else if (r.usage[0] & D3DUSAGE_DEPTHSTENCIL)
			check(dev->CreateDepthStencilSurface(r.width[0], r.height[0], fmt, ms, r.ms_quality[0], FALSE, &o.surface, nullptr), "CreateDepthStencilSurface");
		else if (r.usage[0] & D3DUSAGE_RENDERTARGET)
			check(dev->CreateRenderTarget(r.width[0], r.height[0], fmt, ms, r.ms_quality[0], FALSE, &o.surface, nullptr), "CreateRenderTarget");
		else check(dev->CreateOffscreenPlainSurface(r.width[0], r.height[0], fmt, D3DPOOL_DEFAULT, &o.surface, nullptr), "CreateOffscreenPlainSurface");
	}
	return o;
}

IDirect3DBaseTexture9* Player::texture(uint32_t id) { return id ? object(id).texture : nullptr; }

IDirect3DSurface9* Player::surface(uint32_t id, uint32_t sub)
{
	if (!id) return nullptr;
	Object& o = object(id);
	IDirect3DSurface9* s = nullptr;
	if (o.surface) { s = o.surface; s->AddRef(); }
	else if (o.texture && o.texture->GetType() == D3DRTYPE_CUBETEXTURE)
		static_cast<IDirect3DCubeTexture9*>(o.texture)->GetCubeMapSurface(static_cast<D3DCUBEMAP_FACES>(sub >> 8), sub & 255, &s);
	else if (o.texture) static_cast<IDirect3DTexture9*>(o.texture)->GetSurfaceLevel(sub & 255, &s);
	return s;
}

void Player::upload(uint32_t id, const std::vector<uint8_t>* data)
{
	const Resource& r = file.resources.at(id);
	Object& o = object(id);
	const auto fmt = static_cast<D3DFORMAT>(r.format[0]);
	uint32_t row = 0, rows = 0;
	if (!surface_layout(r.format[0], 4, 4, row, rows)) return;

	// Contents nobody could read: a grey that is easy to recognise in the numbers (0x5a), never a silent guess.
	std::vector<uint8_t> filler;
	size_t at = 0;
	const auto take = [&](size_t n) -> const uint8_t* {
		if (data)
		{
			if (at + n > data->size()) throw std::runtime_error("a texture blob is shorter than its texture");
			at += n;
			return data->data() + at - n;
		}
		filler.assign(n, 0x5a);
		return filler.data();
	};

	if (o.target || r.kind[0] == ResSurface)
	{
		for (uint32_t face = 0; face < (r.kind[0] == ResCube ? 6u : 1u); ++face)
		{
			surface_layout(r.format[0], r.width[0], r.height[0], row, rows);
			const uint8_t* bits = take(size_t(row) * rows);
			IDirect3DSurface9 *mem = nullptr, *mid = nullptr, *to = surface(id, face * 256);
			D3DLOCKED_RECT l;
			if (to && SUCCEEDED(dev->CreateOffscreenPlainSurface(r.width[0], r.height[0], fmt, D3DPOOL_SYSTEMMEM, &mem, nullptr)) &&
				SUCCEEDED(mem->LockRect(&l, nullptr, 0)))
			{
				copy_rows(l.pBits, l.Pitch, bits, row, rows);
				mem->UnlockRect();
				if (r.ms_type[0] != D3DMULTISAMPLE_NONE)
				{
					check(dev->CreateRenderTarget(r.width[0], r.height[0], fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &mid, nullptr), "CreateRenderTarget");
					if (mid) { check(dev->UpdateSurface(mem, nullptr, mid, nullptr), "UpdateSurface"); check(dev->StretchRect(mid, nullptr, to, nullptr, D3DTEXF_NONE), "StretchRect"); }
				}
				else check(dev->UpdateSurface(mem, nullptr, to, nullptr), "UpdateSurface");
			}
			else problem("a render target's first contents could not be put back");
			if (mem) mem->Release();
			if (mid) mid->Release();
			if (to) to->Release();
		}
		return;
	}

	// Default-pool textures that are not dynamic take their data through a system memory twin and UpdateTexture.
	const bool twin = r.pool[0] == D3DPOOL_DEFAULT && !(r.usage[0] & D3DUSAGE_DYNAMIC);
	IDirect3DBaseTexture9* to = o.texture;
	if (!to) return;
	if (twin)
	{
		to = nullptr;
		if (r.kind[0] == ResTexture) dev->CreateTexture(r.width[0], r.height[0], r.levels[0], 0, fmt, D3DPOOL_SYSTEMMEM, reinterpret_cast<IDirect3DTexture9**>(&to), nullptr);
		else if (r.kind[0] == ResCube) dev->CreateCubeTexture(r.width[0], r.levels[0], 0, fmt, D3DPOOL_SYSTEMMEM, reinterpret_cast<IDirect3DCubeTexture9**>(&to), nullptr);
		else dev->CreateVolumeTexture(r.width[0], r.height[0], r.depth[0], r.levels[0], 0, fmt, D3DPOOL_SYSTEMMEM, reinterpret_cast<IDirect3DVolumeTexture9**>(&to), nullptr);
		if (!to) { problem("a texture's contents could not be put back"); return; }
	}
	const DWORD whole = (r.usage[0] & D3DUSAGE_DYNAMIC) ? D3DLOCK_DISCARD : 0;
	for (uint32_t face = 0; face < (r.kind[0] == ResCube ? 6u : 1u); ++face)
		for (uint32_t level = 0; level < r.levels[0]; ++level)
		{
			surface_layout(r.format[0], level_size(r.width[0], level), level_size(r.height[0], level), row, rows);
			if (r.kind[0] == ResVolume)
			{
				D3DLOCKED_BOX b;
				auto* v = static_cast<IDirect3DVolumeTexture9*>(to);
				const uint32_t slices = level_size(r.depth[0], level);
				const uint8_t* bits = take(size_t(row) * rows * slices);
				if (FAILED(v->LockBox(level, &b, nullptr, whole))) { problem("a texture's contents could not be put back"); continue; }
				for (uint32_t z = 0; z < slices; ++z)
					copy_rows(static_cast<uint8_t*>(b.pBits) + size_t(z) * b.SlicePitch, b.RowPitch, bits + size_t(row) * rows * z, row, rows);
				v->UnlockBox(level);
				continue;
			}
			const uint8_t* bits = take(size_t(row) * rows);
			D3DLOCKED_RECT l;
			const auto f = static_cast<D3DCUBEMAP_FACES>(face);
			auto* t2 = static_cast<IDirect3DTexture9*>(to);
			auto* tc = static_cast<IDirect3DCubeTexture9*>(to);
			if (FAILED(r.kind[0] == ResCube ? tc->LockRect(f, level, &l, nullptr, whole) : t2->LockRect(level, &l, nullptr, whole)))
			{
				problem("a texture's contents could not be put back");
				continue;
			}
			copy_rows(l.pBits, l.Pitch, bits, row, rows);
			if (r.kind[0] == ResCube) tc->UnlockRect(f, level); else t2->UnlockRect(level);
		}
	if (twin)
	{
		check(dev->UpdateTexture(to, o.texture), "UpdateTexture");
		to->Release();
	}
}

void Player::content(const Content& c)
{
	const uint32_t id = c.resource[0];
	Object& o = object(id);
	if (c.status[0] == ContentDepth) return;     // a depth buffer starts as the frame's own Clear makes it
	if (c.status[0] != ContentOk)
	{
		if (unreadable_.insert(id).second) { problem("a resource whose contents the recorder could not read"); upload(id, nullptr); }
		return;
	}
	if (!o.target && o.blob == c.blob[0]) return;
	const std::vector<uint8_t> data = file.blob(c.blob[0]);
	upload(id, &data);
	o.blob = c.blob[0];
}

void Player::forget_state()
{
	have_last_ = false;
	rs_.assign(kRenderStates, kUnread);
	ss_.assign(kSamplers * kSamplerStates, kUnread);
	ts_.assign(kStages * kStageStates, kUnread);
}

void Player::begin_pass() { forget_state(); }

void Player::set_render_state(DWORD state, DWORD value)
{
	if (rs_[state] == value) return;
	rs_[state] = value;
	dev->SetRenderState(static_cast<D3DRENDERSTATETYPE>(state), value);
}

void Player::bind_targets(const uint32_t (&rt)[4], const uint32_t (&rt_sub)[4], uint32_t ds, uint32_t ds_sub)
{
	for (DWORD i = 0; i < 4; ++i)
	{
		IDirect3DSurface9* s = surface(rt[i], rt_sub[i]);
		if (s || i) check(dev->SetRenderTarget(i, s), "SetRenderTarget");
		if (s) s->Release();
	}
	IDirect3DSurface9* z = surface(ds, ds_sub);
	check(dev->SetDepthStencilSurface(z), "SetDepthStencilSurface");
	if (z) z->Release();
}

void Player::bind_view(const uint32_t (&vp)[4], const float (&range)[2], const int32_t (&scissor)[4])
{
	const D3DVIEWPORT9 v{ vp[0], vp[1], vp[2], vp[3], range[0], range[1] };
	check(dev->SetViewport(&v), "SetViewport");
	const RECT r{ scissor[0], scissor[1], scissor[2], scissor[3] };
	dev->SetScissorRect(&r);
}

void Player::clear(const Clear& c)
{
	bind_targets(c.rt, c.rt_sub, c.ds[0], c.ds_sub[0]);
	bind_view(c.viewport, c.depth_range, c.scissor);
	have_last_ = false;
	set_render_state(D3DRS_SCISSORTESTENABLE, c.scissor_enable[0]);
	std::vector<uint8_t> rects;
	if (c.rect_count[0]) rects = file.blob(c.rects[0]);
	check(dev->Clear(c.rect_count[0], rects.empty() ? nullptr : reinterpret_cast<const D3DRECT*>(rects.data()), c.flags[0], c.color[0], c.z[0], c.stencil[0]), "Clear");
}

void Player::stretch(const Stretch& s)
{
	IDirect3DSurface9 *a = surface(s.src[0], s.src_sub[0]), *b = surface(s.dst[0], s.dst_sub[0]);
	const RECT ra{ s.src_rect[0], s.src_rect[1], s.src_rect[2], s.src_rect[3] }, rb{ s.dst_rect[0], s.dst_rect[1], s.dst_rect[2], s.dst_rect[3] };
	if (a && b)
		check(dev->StretchRect(a, s.has_src_rect[0] ? &ra : nullptr, b, s.has_dst_rect[0] ? &rb : nullptr, static_cast<D3DTEXTUREFILTERTYPE>(s.filter[0])), "StretchRect");
	if (a) a->Release();
	if (b) b->Release();
}

void Player::fill(const ColorFill& f)
{
	IDirect3DSurface9* s = surface(f.resource[0], f.sub[0]);
	const RECT r{ f.rect[0], f.rect[1], f.rect[2], f.rect[3] };
	if (s) { check(dev->ColorFill(s, f.has_rect[0] ? &r : nullptr, f.color[0]), "ColorFill"); s->Release(); }
}

IDirect3DVertexBuffer9* Player::vertex_buffer(uint32_t id, uint32_t want)
{
	IDirect3DVertexBuffer9*& b = vbs_[id];
	if (b) return b;
	std::vector<uint8_t> d = file.blob(id);
	// The game's buffer may end inside the last vertex: the rest reads as zero, as on the device.
	if (d.size() < want) d.resize(want);
	void* p;
	check(dev->CreateVertexBuffer(static_cast<UINT>(d.size()), D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &b, nullptr), "CreateVertexBuffer");
	if (b && SUCCEEDED(b->Lock(0, 0, &p, 0))) { std::memcpy(p, d.data(), d.size()); b->Unlock(); }
	return b;
}

std::vector<uint8_t> Player::indices(const Draw& d)
{
	std::vector<uint8_t> i = file.blob(d.index_blob[0]);
	const uint32_t lo = d.index_min[0];
	if (d.index_format[0] == D3DFMT_INDEX32) for (size_t k = 0; k + 4 <= i.size(); k += 4) { uint32_t v; std::memcpy(&v, &i[k], 4); v -= lo; std::memcpy(&i[k], &v, 4); }
	else for (size_t k = 0; k + 2 <= i.size(); k += 2) { uint16_t v; std::memcpy(&v, &i[k], 2); v = static_cast<uint16_t>(v - lo); std::memcpy(&i[k], &v, 2); }
	return i;
}

void Player::set_state(const Draw& d)
{
	const bool all = !have_last_;
#define CHANGED(field) (all || std::memcmp(d.field, last_.field, sizeof d.field) != 0)
	if (CHANGED(rt) || CHANGED(rt_sub) || CHANGED(ds) || CHANGED(ds_sub)) { bind_targets(d.rt, d.rt_sub, d.ds[0], d.ds_sub[0]); bind_view(d.viewport, d.depth_range, d.scissor); }
	else if (CHANGED(viewport) || CHANGED(depth_range) || CHANGED(scissor)) bind_view(d.viewport, d.depth_range, d.scissor);

	if (CHANGED(render_states))
	{
		const auto* v = reinterpret_cast<const DWORD*>(state(d.render_states[0]).data());
		for (DWORD i = D3DRS_ZENABLE; i < kRenderStates; ++i) if (v[i] != kUnread) set_render_state(i, v[i]);
	}
	// The runtime (D3D9DeviceEx, "Override filtering to be anisotropic for RTX Remix") does this to every filtered sampler,
	// also while it only rasterizes, but not for a draw into a small texture of the game's own.
	const auto screen_sized = [&] {
		const Resource* t = d.rt[0] ? &file.resources.at(d.rt[0]) : nullptr;
		return t && t->width[0] >= back_width && t->height[0] >= back_height;
	};
	const bool forced = remix_filters && screen_sized();
	if (CHANGED(samplers) || forced != last_forced_)
	{
		std::vector<DWORD> v(kSamplers * kSamplerStates);
		std::memcpy(v.data(), state(d.samplers[0]).data(), v.size() * sizeof v[0]);
		for (uint32_t s = 0; forced && s < 16; ++s)
		{
			DWORD* k = &v[s * kSamplerStates];
			if (k[D3DSAMP_MAGFILTER] == D3DTEXF_POINT && k[D3DSAMP_MINFILTER] == D3DTEXF_POINT) continue;
			k[D3DSAMP_MAGFILTER] = k[D3DSAMP_MINFILTER] = D3DTEXF_ANISOTROPIC;
			k[D3DSAMP_MIPFILTER] = D3DTEXF_LINEAR;
			k[D3DSAMP_MAXANISOTROPY] = 8;
		}
		last_forced_ = forced;
		for (uint32_t s = 0; s < kSamplers; ++s)
			for (uint32_t i = 1; i < kSamplerStates; ++i)
			{
				const uint32_t k = s * kSamplerStates + i;
				if (v[k] == kUnread || ss_[k] == v[k]) continue;
				ss_[k] = v[k];
				dev->SetSamplerState(s < 16 ? s : D3DDMAPSAMPLER + (s - 16), static_cast<D3DSAMPLERSTATETYPE>(i), v[k]);
			}
	}
	if (CHANGED(stages))
	{
		const auto* v = reinterpret_cast<const DWORD*>(state(d.stages[0]).data());
		for (uint32_t s = 0; s < kStages; ++s)
			for (uint32_t i = 1; i < kStageStates; ++i)
			{
				const uint32_t k = s * kStageStates + i;
				if (v[k] == kUnread || ts_[k] == v[k]) continue;
				ts_[k] = v[k];
				dev->SetTextureStageState(s, static_cast<D3DTEXTURESTAGESTATETYPE>(i), v[k]);
			}
	}
	if (CHANGED(transforms))
	{
		const auto* m = reinterpret_cast<const D3DMATRIX*>(state(d.transforms[0]).data());
		static const DWORD which[kTransforms] = { 2, 3, 16, 17, 18, 19, 20, 21, 22, 23, 256, 257, 258, 259 };
		for (uint32_t i = 0; i < kTransforms; ++i) dev->SetTransform(static_cast<D3DTRANSFORMSTATETYPE>(which[i]), &m[i]);
	}
	if (CHANGED(fixed))
	{
		const auto* f = reinterpret_cast<const Fixed*>(state(d.fixed[0]).data());
		dev->SetMaterial(reinterpret_cast<const D3DMATERIAL9*>(f->material));
		for (DWORD i = 0; i < 6; ++i) dev->SetClipPlane(i, f->clip_planes[i]);
		for (DWORD i = 0; i < 64; ++i) { BOOL on = FALSE; if (SUCCEEDED(dev->GetLightEnable(i, &on)) && on) dev->LightEnable(i, FALSE); }
		for (uint32_t i = 0; i < f->light_count; ++i)
		{
			dev->SetLight(f->lights[i].index, reinterpret_cast<const D3DLIGHT9*>(f->lights[i].light));
			dev->LightEnable(f->lights[i].index, TRUE);
		}
	}
	if (CHANGED(vs))
	{
		IDirect3DVertexShader9* s = nullptr;
		if (d.vs[0]) { auto& c = vs_[d.vs[0]]; if (!c) check(dev->CreateVertexShader(reinterpret_cast<const DWORD*>(shader(d.vs[0]).data()), &c), "CreateVertexShader"); s = c; }
		check(dev->SetVertexShader(s), "SetVertexShader");
	}
	if (CHANGED(ps))
	{
		IDirect3DPixelShader9* s = nullptr;
		if (d.ps[0]) { auto& c = ps_[d.ps[0]]; if (!c) check(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(shader(d.ps[0]).data()), &c), "CreatePixelShader"); s = c; }
		check(dev->SetPixelShader(s), "SetPixelShader");
	}
	if (d.vs_f[0] && CHANGED(vs_f)) dev->SetVertexShaderConstantF(0, reinterpret_cast<const float*>(state(d.vs_f[0]).data()), 256);
	if (d.vs_i[0] && CHANGED(vs_i)) dev->SetVertexShaderConstantI(0, reinterpret_cast<const int*>(state(d.vs_i[0]).data()), 16);
	if (d.vs_b[0] && CHANGED(vs_b)) dev->SetVertexShaderConstantB(0, reinterpret_cast<const BOOL*>(state(d.vs_b[0]).data()), 16);
	if (d.ps_f[0] && CHANGED(ps_f)) dev->SetPixelShaderConstantF(0, reinterpret_cast<const float*>(state(d.ps_f[0]).data()), 224);
	if (d.ps_i[0] && CHANGED(ps_i)) dev->SetPixelShaderConstantI(0, reinterpret_cast<const int*>(state(d.ps_i[0]).data()), 16);
	if (d.ps_b[0] && CHANGED(ps_b)) dev->SetPixelShaderConstantB(0, reinterpret_cast<const BOOL*>(state(d.ps_b[0]).data()), 16);
	if (CHANGED(decl) || CHANGED(fvf))
	{
		if (d.decl[0])
		{
			auto& c = decls_[d.decl[0]];
			if (!c) check(dev->CreateVertexDeclaration(reinterpret_cast<const D3DVERTEXELEMENT9*>(state(d.decl[0]).data()), &c), "CreateVertexDeclaration");
			check(dev->SetVertexDeclaration(c), "SetVertexDeclaration");
		}
		else check(dev->SetFVF(d.fvf[0]), "SetFVF");
	}
	for (uint32_t s = 0; s < kSamplers; ++s)
		if (all || d.texture[s] != last_.texture[s]) check(dev->SetTexture(s < 16 ? s : D3DDMAPSAMPLER + (s - 16), texture(d.texture[s])), "SetTexture");

	if (d.call[0] <= 2)
	{
		const uint32_t count = d.call[0] == 2 ? d.index_max[0] - d.index_min[0] + 1 : 0;
		for (UINT s = 0; s < kStreams; ++s)
		{
			if (!all && d.stream_blob[s] == last_.stream_blob[s] && d.stream_stride[s] == last_.stream_stride[s] && d.stream_freq[s] == last_.stream_freq[s] &&
				last_.call[0] <= 2) continue;
			check(dev->SetStreamSource(s, d.stream_blob[s] ? vertex_buffer(d.stream_blob[s], count * d.stream_stride[s]) : nullptr, 0, d.stream_stride[s]), "SetStreamSource");
			dev->SetStreamSourceFreq(s, d.stream_freq[s]);
		}
		if (d.call[0] == 2 && d.index_blob[0])
		{
			IDirect3DIndexBuffer9*& b = ibs_[d.index_blob[0]];
			if (!b)
			{
				const std::vector<uint8_t> i = indices(d);
				void* p;
				check(dev->CreateIndexBuffer(static_cast<UINT>(i.size()), D3DUSAGE_WRITEONLY, static_cast<D3DFORMAT>(d.index_format[0]), D3DPOOL_DEFAULT, &b, nullptr), "CreateIndexBuffer");
				if (b && SUCCEEDED(b->Lock(0, 0, &p, 0))) { std::memcpy(p, i.data(), i.size()); b->Unlock(); }
			}
			check(dev->SetIndices(b), "SetIndices");
		}
	}
	last_ = d;
	have_last_ = true;
}

void Player::draw(const Draw& d)
{
	const auto type = static_cast<D3DPRIMITIVETYPE>(d.prim_type[0]);
	const uint32_t vertices = d.index_max[0] - d.index_min[0] + 1;
	switch (d.call[0])
	{
	case 1: check(dev->DrawPrimitive(type, 0, d.prim_count[0]), "DrawPrimitive"); break;
	case 2:
		if (!d.index_blob[0]) { problem("a draw without its indices was left out"); return; }
		check(dev->DrawIndexedPrimitive(type, 0, 0, vertices, 0, d.prim_count[0]), "DrawIndexedPrimitive");
		break;
	case 3: check(dev->DrawPrimitiveUP(type, d.prim_count[0], file.blob(d.stream_blob[0]).data(), d.stream_stride[0]), "DrawPrimitiveUP"); break;
	case 4:
		check(dev->DrawIndexedPrimitiveUP(type, 0, vertices, d.prim_count[0], indices(d).data(), static_cast<D3DFORMAT>(d.index_format[0]),
			file.blob(d.stream_blob[0]).data(), d.stream_stride[0]), "DrawIndexedPrimitiveUP");
		break;
	}
}
