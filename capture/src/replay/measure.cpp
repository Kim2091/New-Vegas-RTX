#include "measure.hpp"
#include "shader_scan.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

using namespace framecap;

namespace
{
	const std::vector<float>& half_table()
	{
		static std::vector<float> t;
		if (t.empty())
		{
			t.resize(65536);
			for (uint32_t h = 0; h < 65536; ++h)
			{
				const uint32_t e = (h >> 10) & 31, m = h & 1023;
				float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 65504.0f : std::ldexp(float(m | 1024), int(e) - 25);
				t[h] = (h & 0x8000) ? -v : v;
			}
		}
		return t;
	}
	std::vector<uint32_t> tokens(const std::vector<uint8_t>& b)
	{
		std::vector<uint32_t> t(b.size() / 4);
		std::memcpy(t.data(), b.data(), t.size() * 4);
		return t;
	}
	uint32_t bucket(uint32_t v) { uint32_t b = 16; while (b < v) b *= 2; return b; }
	float light(const float* p) { return std::log2(0.2126f * (std::max)(p[0], 0.0f) + 0.7152f * (std::max)(p[1], 0.0f) + 0.0722f * (std::max)(p[2], 0.0f) + 0.02f); }
}

// Copies a rectangle of the probe target to memory.
bool Measure::read(const RECT& r, Image& out)
{
	const UINT w = r.right - r.left, h = r.bottom - r.top, bw = bucket(w), bh = bucket(h);
	auto& rd = readers_[(uint64_t(bw) << 32) | bh];
	if (!rd.first)
	{
		p_.check(p_.dev->CreateRenderTarget(bw, bh, D3DFMT_A16B16G16R16F, D3DMULTISAMPLE_NONE, 0, FALSE, &rd.first, nullptr), "measure: CreateRenderTarget");
		p_.check(p_.dev->CreateOffscreenPlainSurface(bw, bh, D3DFMT_A16B16G16R16F, D3DPOOL_SYSTEMMEM, &rd.second, nullptr), "measure: CreateOffscreenPlainSurface");
	}
	if (!rd.first || !rd.second) return false;
	IDirect3DSurface9* from = now_.probe;
	if (now_.flat) { if (FAILED(p_.dev->StretchRect(from, nullptr, now_.flat, nullptr, D3DTEXF_NONE))) return false; from = now_.flat; }
	const RECT to{ 0, 0, static_cast<LONG>(w), static_cast<LONG>(h) };
	D3DLOCKED_RECT l;
	if (FAILED(p_.dev->StretchRect(from, &r, rd.first, &to, D3DTEXF_NONE)) || FAILED(p_.dev->GetRenderTargetData(rd.first, rd.second)) ||
		FAILED(rd.second->LockRect(&l, nullptr, D3DLOCK_READONLY))) return false;
	const auto& t = half_table();
	out.px.resize(size_t(w) * h * 4);
	for (UINT y = 0; y < h; ++y)
	{
		const auto* s = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(l.pBits) + ptrdiff_t(y) * l.Pitch);
		for (UINT x = 0; x < w * 4; ++x) out.px[(size_t(y) * w) * 4 + x] = t[s[x]];
	}
	rd.second->UnlockRect();
	return true;
}

bool Measure::render(const Draw& d, D3DCOLOR background, Image& out)
{
	const D3DRECT r{ rect_.left, rect_.top, rect_.right, rect_.bottom };
	// Clear is limited by the viewport and the scissor, which also limit the draw: nothing else is looked at.
	p_.dev->Clear(1, &r, D3DCLEAR_TARGET, background, 1.0f, 0);
	p_.draw(d);
	return read(rect_, out);
}

IDirect3DPixelShader9* Measure::lookup(uint32_t major, uint32_t texcoord, bool zw, uint32_t sampler)
{
	IDirect3DPixelShader9*& s = lookups_[major * 65536 + texcoord * 256 + (zw ? 128 : 0) + sampler];
	if (s) return s;
	const uint32_t swizzle = zw ? 0x00ee0000u : 0x00e40000u;
	const bool three = major >= 3;
	const uint32_t in = three ? 0x90000000u : 0xb0000000u | texcoord;
	const uint32_t code[] = { three ? 0xffff0300u : 0xffff0200u,
		0x0200001fu, three ? 0x80000005u | (texcoord << 16) : 0x80000000u, in | 0x000f0000u,
		0x0200001fu, 0x90000000u, 0xa00f0800u | sampler,
		0x03000042u, 0x800f0000u, in | swizzle, 0xa0e40800u | sampler,
		0x02000001u, 0x800f0800u, 0x80e40000u, 0x0000ffffu };
	p_.check(p_.dev->CreatePixelShader(reinterpret_cast<const DWORD*>(code), &s), "measure: CreatePixelShader");
	return s;
}

IDirect3DBaseTexture9* Measure::plain(uint32_t kind, bool white)
{
	IDirect3DBaseTexture9*& t = plain_[white][kind];
	if (t) return t;
	const uint32_t one = white ? 0xffffffffu : 0xff000000u;
	if (kind == ResCube)
	{
		IDirect3DCubeTexture9* c = nullptr;
		p_.dev->CreateCubeTexture(1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &c, nullptr);
		D3DLOCKED_RECT l;
		for (int f = 0; c && f < 6; ++f) if (SUCCEEDED(c->LockRect(static_cast<D3DCUBEMAP_FACES>(f), 0, &l, nullptr, 0))) { std::memcpy(l.pBits, &one, 4); c->UnlockRect(static_cast<D3DCUBEMAP_FACES>(f), 0); }
		t = c;
	}
	else if (kind == ResVolume)
	{
		IDirect3DVolumeTexture9* v = nullptr;
		p_.dev->CreateVolumeTexture(1, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &v, nullptr);
		D3DLOCKED_BOX l;
		if (v && SUCCEEDED(v->LockBox(0, &l, nullptr, 0))) { std::memcpy(l.pBits, &one, 4); v->UnlockBox(0); }
		t = v;
	}
	else
	{
		IDirect3DTexture9* x = nullptr;
		p_.dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &x, nullptr);
		D3DLOCKED_RECT l;
		if (x && SUCCEEDED(x->LockRect(0, &l, nullptr, 0))) { std::memcpy(l.pBits, &one, 4); x->UnlockRect(0); }
		t = x;
	}
	return t;
}

// Mean absolute difference of colour and of alpha over the covered pixels. Values are clamped to 0..1, as the usual targets do.
std::string Measure::difference(const Image& a, const Image& b)
{
	double c = 0, al = 0;
	for (size_t i = 0; i < mask_.size(); ++i)
	{
		if (!mask_[i]) continue;
		const auto s = [](float v) { return (std::min)((std::max)(v, 0.0f), 1.0f); };
		for (int k = 0; k < 3; ++k) c += std::fabs(s(a.px[i * 4 + k]) - s(b.px[i * 4 + k])) / 3.0;
		al += std::fabs(s(a.px[i * 4 + 3]) - s(b.px[i * 4 + 3]));
	}
	char t[64];
	snprintf(t, sizeof t, "[%.5f, %.5f]", c / covered_count, al / covered_count);
	return t;
}

// How much of the light of a is gone in b, 0 to 1. With a texture made black this is the share of the picture it carries:
// layers that are mixed share the light between them, factors that are multiplied each carry all of it.
double Measure::lost_light(const Image& a, const Image& b)
{
	double before = 0, after = 0;
	const auto s = [](float v) { return (std::max)(v, 0.0f); };
	for (size_t i = 0; i < mask_.size(); ++i)
		if (mask_[i]) for (int k = 0; k < 3; ++k) { before += s(a.px[i * 4 + k]); after += s(b.px[i * 4 + k]); }
	return before > 1e-6 ? 1.0 - after / before : 0.0;
}

// How well the fine detail of b follows that of a: the correlation of their log brightness within blocks of 8 x 8 pixels,
// after taking out each block's average and slope, so that light, fog and tint, which change slowly, do not count.
// 1 = the same detail, 0 = unrelated.
double Measure::detail_match(const Image& a, const Image& b, double* detail_a)
{
	const uint32_t w = rect_.right - rect_.left, h = rect_.bottom - rect_.top;
	double cov = 0, va = 0, vb = 0, n_all = 0;
	for (uint32_t by = 0; by < h; by += 8)
		for (uint32_t bx = 0; bx < w; bx += 8)
		{
			double p[64], q[64], X[64], Y[64], sx = 0, sy = 0, sp = 0, sq = 0;
			int n = 0;
			for (uint32_t y = by; y < (std::min)(by + 8, h); ++y)
				for (uint32_t x = bx; x < (std::min)(bx + 8, w); ++x)
				{
					const size_t i = size_t(y) * w + x;
					if (!mask_[i]) continue;
					p[n] = light(&a.px[i * 4]); q[n] = light(&b.px[i * 4]); X[n] = x - bx; Y[n] = y - by;
					sx += X[n]; sy += Y[n]; sp += p[n]; sq += q[n];
					++n;
				}
			if (n < 16) continue;
			double xx = 0, yy = 0, xy = 0, xp = 0, yp = 0, xq = 0, yq = 0;
			for (int i = 0; i < n; ++i)
			{
				X[i] -= sx / n; Y[i] -= sy / n; p[i] -= sp / n; q[i] -= sq / n;
				xx += X[i] * X[i]; yy += Y[i] * Y[i]; xy += X[i] * Y[i];
				xp += X[i] * p[i]; yp += Y[i] * p[i]; xq += X[i] * q[i]; yq += Y[i] * q[i];
			}
			const double det = xx * yy - xy * xy;
			if (det < 1.0) continue;     // all pixels on one line
			const double ap = (xp * yy - yp * xy) / det, bp = (yp * xx - xp * xy) / det, aq = (xq * yy - yq * xy) / det, bq = (yq * xx - xq * xy) / det;
			for (int i = 0; i < n; ++i)
			{
				const double u = p[i] - ap * X[i] - bp * Y[i], v = q[i] - aq * X[i] - bq * Y[i];
				cov += u * v; va += u * u; vb += v * v;
			}
			n_all += n;
		}
	if (detail_a) *detail_a = n_all > 0 ? std::sqrt(va / n_all) : 0.0;
	return va > 1e-9 && vb > 1e-9 ? cov / std::sqrt(va * vb) : 0.0;
}

std::string Measure::run(const Draw& d)
{
	covered_count = 0;
	IDirect3DDevice9* dev = p_.dev;
	if (!d.rt[0]) return {};
	const Resource& t = p_.resource(d.rt[0]);
	width = (std::max)(1u, t.width[0] >> (d.rt_sub[0] & 255));
	height = (std::max)(1u, t.height[0] >> (d.rt_sub[0] & 255));
	covered.assign(size_t(width) * height, 0);

	Targets& tg = targets_[(uint64_t(t.ms_type[0]) << 48) | (uint64_t(t.ms_quality[0]) << 40) | (uint64_t(width) << 20) | height];
	if (!tg.probe)
	{
		p_.check(dev->CreateRenderTarget(width, height, D3DFMT_A16B16G16R16F, static_cast<D3DMULTISAMPLE_TYPE>(t.ms_type[0]), t.ms_quality[0], FALSE, &tg.probe, nullptr), "measure: CreateRenderTarget");
		if (t.ms_type[0]) p_.check(dev->CreateRenderTarget(width, height, D3DFMT_A16B16G16R16F, D3DMULTISAMPLE_NONE, 0, FALSE, &tg.flat, nullptr), "measure: CreateRenderTarget");
	}
	if (!tg.probe) return {};
	now_ = tg;

	// The probe takes the pixel shader's plain output; depth and stencil are tested but stay untouched.
	const DWORD changed[][2] = { { D3DRS_ZWRITEENABLE, 0 }, { D3DRS_STENCILWRITEMASK, 0 }, { D3DRS_ALPHABLENDENABLE, 0 }, { D3DRS_SEPARATEALPHABLENDENABLE, 0 },
		{ D3DRS_COLORWRITEENABLE, 15 }, { D3DRS_SRGBWRITEENABLE, 0 } };
	const std::vector<uint8_t> rs_blob = p_.file.blob(d.render_states[0]);
	const auto* rs = reinterpret_cast<const DWORD*>(rs_blob.data());
	dev->SetRenderTarget(0, tg.probe);
	for (DWORD i = 1; i < 4; ++i) dev->SetRenderTarget(i, nullptr);
	// SetRenderTarget resets viewport and scissor.
	const D3DVIEWPORT9 vp{ d.viewport[0], d.viewport[1], d.viewport[2], d.viewport[3], d.depth_range[0], d.depth_range[1] };
	const RECT sc{ d.scissor[0], d.scissor[1], d.scissor[2], d.scissor[3] };
	dev->SetViewport(&vp);
	dev->SetScissorRect(&sc);
	for (const auto& c : changed) p_.set_render_state(c[0], c[1]);

	std::string out;
	const auto restore = [&] {
		for (const auto& c : changed) p_.set_render_state(c[0], rs[c[0]] == kUnread ? c[1] : rs[c[0]]);
		p_.forget_state();
		p_.set_state(d);
		return out;
	};

	// Coverage: drawn on black and on white, a pixel the draw does not touch differs and every other one does not.
	rect_ = { static_cast<LONG>(vp.X), static_cast<LONG>(vp.Y), static_cast<LONG>((std::min)(vp.X + vp.Width, DWORD(width))), static_cast<LONG>((std::min)(vp.Y + vp.Height, DWORD(height))) };
	if (rect_.right <= rect_.left || rect_.bottom <= rect_.top) return restore();
	// The parts of the viewport outside the scissor keep old pixels: start from a known picture.
	dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
	dev->SetRenderState(D3DRS_SCISSORTESTENABLE, rs[D3DRS_SCISSORTESTENABLE] == TRUE);
	if (rs[D3DRS_SCISSORTESTENABLE] == TRUE)
	{
		rect_.left = (std::max)(rect_.left, sc.left); rect_.top = (std::max)(rect_.top, sc.top);
		rect_.right = (std::min)(rect_.right, sc.right); rect_.bottom = (std::min)(rect_.bottom, sc.bottom);
		if (rect_.right <= rect_.left || rect_.bottom <= rect_.top) return restore();
	}
	Image black, on_white;
	if (!render(d, 0x00000000, black) || !render(d, 0xffffffff, on_white)) { p_.problem("a draw could not be measured"); return restore(); }
	const uint32_t w = rect_.right - rect_.left, h = rect_.bottom - rect_.top;
	RECT box{ LONG_MAX, LONG_MAX, 0, 0 };
	for (uint32_t y = 0; y < h; ++y)
		for (uint32_t x = 0; x < w; ++x)
		{
			const float *a = &black.px[(size_t(y) * w + x) * 4], *b = &on_white.px[(size_t(y) * w + x) * 4];
			if (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0 && b[0] == 1 && b[1] == 1 && b[2] == 1 && b[3] == 1) continue;
			covered[(size_t(rect_.top) + y) * width + rect_.left + x] = 1;
			++covered_count;
			box.left = (std::min)(box.left, LONG(x)); box.top = (std::min)(box.top, LONG(y));
			box.right = (std::max)(box.right, LONG(x) + 1); box.bottom = (std::max)(box.bottom, LONG(y) + 1);
		}
	char text[512];
	if (!covered_count) { out = "\"covered\": 0"; return restore(); }
	rect_ = { rect_.left + box.left, rect_.top + box.top, rect_.left + box.right, rect_.top + box.bottom };
	const uint32_t bw = rect_.right - rect_.left, bh = rect_.bottom - rect_.top;
	mask_.resize(size_t(bw) * bh);
	for (uint32_t y = 0; y < bh; ++y) std::memcpy(&mask_[size_t(y) * bw], &covered[(size_t(rect_.top) + y) * width + rect_.left], bw);

	Image base;
	render(d, 0, base);
	double mean[4] = {}, detail = 0;
	for (size_t i = 0; i < mask_.size(); ++i) if (mask_[i]) for (int k = 0; k < 4; ++k) mean[k] += base.px[i * 4 + k] / covered_count;
	detail_match(base, base, &detail);
	// The average of a picture's channel over the covered pixels, limited to 0..1 as a blend does.
	const auto average = [&](const Image& a, int k) { double x = 0; for (size_t i = 0; i < mask_.size(); ++i) if (mask_[i]) x += (std::min)((std::max)(a.px[i * 4 + k], 0.0f), 1.0f); return x / covered_count; };
	snprintf(text, sizeof text, "\"covered\": %u, \"box\": [%ld, %ld, %ld, %ld], \"mean\": [%.4f, %.4f, %.4f, %.4f], \"detail\": %.4f", covered_count,
		rect_.left, rect_.top, rect_.right, rect_.bottom, mean[0], mean[1], mean[2], mean[3], detail);
	out = text;

	Image v;
	// Coverage without the alpha test: how much of the draw it cuts away.
	if (rs[D3DRS_ALPHATESTENABLE] == TRUE)
	{
		const RECT keep = rect_;
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		Image a, b;
		uint32_t n = 0;
		if (render(d, 0, a) && render(d, 0xffffffff, b))
			for (size_t i = 0; i < mask_.size(); ++i)
				if (!(a.px[i * 4] == 0 && a.px[i * 4 + 3] == 0 && a.px[i * 4 + 1] == 0 && a.px[i * 4 + 2] == 0 && b.px[i * 4] == 1 && b.px[i * 4 + 1] == 1 && b.px[i * 4 + 2] == 1 && b.px[i * 4 + 3] == 1)) ++n;
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
		rect_ = keep;
		snprintf(text, sizeof text, ", \"covered_untested\": %u", n);
		out += text;
	}

	const ShaderScan ps(d.ps[0] ? tokens(p_.file.blob(d.ps[0])) : std::vector<uint32_t>{});
	const std::vector<uint32_t> vs_code = d.vs[0] ? tokens(p_.file.blob(d.vs[0])) : std::vector<uint32_t>{};
	const ShaderScan vs(vs_code);

	// Each texture: replaced by its own average (its smallest mip level), by white, and by black.
	std::vector<uint32_t> carriers;
	out += ", \"samplers\": {";
	bool first = true;
	for (uint32_t s = 0; s < 16; ++s)
	{
		if (!d.texture[s] || (d.ps[0] && !(ps.samplers & (1u << s))) || (!d.ps[0] && s >= 8)) continue;
		const Resource& r = p_.resource(d.texture[s]);
		std::string average = "null";
		double carried = 0;
		if (r.levels[0] > 1)
		{
			DWORD top = 0;
			dev->GetSamplerState(s, D3DSAMP_MAXMIPLEVEL, &top);
			DWORD mip = 0;
			dev->GetSamplerState(s, D3DSAMP_MIPFILTER, &mip);
			dev->SetSamplerState(s, D3DSAMP_MAXMIPLEVEL, r.levels[0] - 1);
			if (mip == D3DTEXF_NONE) dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
			if (render(d, 0, v)) { average = difference(base, v); carried = atof(average.c_str() + 1); }
			dev->SetSamplerState(s, D3DSAMP_MAXMIPLEVEL, top);
			dev->SetSamplerState(s, D3DSAMP_MIPFILTER, mip);
		}
		dev->SetTexture(s, plain(r.kind[0], true));
		std::string blank = "null";
		if (render(d, 0, v)) { blank = difference(base, v); carried = (std::max)(carried, atof(blank.c_str() + 1)); }
		dev->SetTexture(s, plain(r.kind[0], false));
		double lost = 0;
		if (render(d, 0, v)) lost = lost_light(base, v);
		dev->SetTexture(s, p_.texture(d.texture[s]));
		snprintf(text, sizeof text, "%s\"%u\": {\"average\": %s, \"white\": %s, \"carries\": %.4f}", first ? "" : ", ", s, average.c_str(), blank.c_str(), lost);
		out += text;
		first = false;
		if (r.kind[0] == ResTexture && carried > 0.002) carriers.push_back(s);
	}
	out += "}";

	// All of them black at once. Textures that multiply each other lose no more than the strongest one alone does; textures
	// that are mixed, like the layers of a ground, each add their part.
	if (carriers.size() > 1)
	{
		for (const uint32_t s : carriers) dev->SetTexture(s, plain(ResTexture, false));
		if (render(d, 0, v)) { snprintf(text, sizeof text, ", \"together\": %.4f", lost_light(base, v)); out += text; }
		for (const uint32_t s : carriers) dev->SetTexture(s, p_.texture(d.texture[s]));
	}

	// The vertex colour's rgb and its alpha, each replaced by one.
	if (d.vs[0] && d.decl[0] && d.call[0] <= 2)
	{
		const std::vector<uint8_t> decl = p_.file.blob(d.decl[0]);
		std::vector<D3DVERTEXELEMENT9> e(decl.size() / sizeof(D3DVERTEXELEMENT9));
		std::memcpy(e.data(), decl.data(), e.size() * sizeof e[0]);
		for (const auto& el : e)
		{
			if (el.Stream >= kStreams || el.Usage != D3DDECLUSAGE_COLOR || el.UsageIndex != 0 || !d.stream_blob[el.Stream]) continue;
			const bool bytes = el.Type == D3DDECLTYPE_D3DCOLOR || el.Type == D3DDECLTYPE_UBYTE4N, floats = el.Type == D3DDECLTYPE_FLOAT4;
			if (!bytes && !floats) break;
			for (int part = 0; part < 2; ++part)
			{
				std::vector<uint8_t> data = p_.file.blob(d.stream_blob[el.Stream]);
				const uint32_t stride = d.stream_stride[el.Stream], size = bytes ? 4 : 16;
				for (size_t at = el.Offset; stride && at + size <= data.size(); at += stride)
				{
					if (bytes) std::memset(&data[at + (part ? 3 : 0)], 255, part ? 1 : 3);
					else for (int k = part ? 3 : 0; k < (part ? 4 : 3); ++k) { const float one = 1.0f; std::memcpy(&data[at + size_t(k) * 4], &one, 4); }
				}
				IDirect3DVertexBuffer9* b = nullptr;
				void* q;
				const uint32_t want = d.call[0] == 2 ? (d.index_max[0] - d.index_min[0] + 1) * stride : 0;
				if (data.size() < want) data.resize(want);
				if (FAILED(dev->CreateVertexBuffer(static_cast<UINT>(data.size()), D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &b, nullptr))) break;
				if (SUCCEEDED(b->Lock(0, 0, &q, 0))) { std::memcpy(q, data.data(), data.size()); b->Unlock(); }
				dev->SetStreamSource(el.Stream, b, 0, stride);
				if (render(d, 0, v))
				{
					out += std::string(part ? ", \"vertex_alpha\": " : ", \"vertex_color\": ") + difference(base, v);
					if (part) { snprintf(text, sizeof text, ", \"alpha_without_vertex\": %.4f", average(v, 3)); out += text; }
				}
				dev->SetStreamSource(el.Stream, p_.vertex_buffer(d.stream_blob[el.Stream], want), 0, stride);
				b->Release();
			}
			break;
		}
	}

	// Which texture, read with which coordinate, shows the detail the draw shows. This does not ask what the shader does
	// with it: it draws the plain texture on the same pixels and compares the fine detail. The last number is the opacity the
	// plain texture has there. With a "detail" near zero there is nothing to compare, and the correlation means nothing.
	if (!carriers.empty() && (!d.ps[0] || ps.ok))
	{
		out += ", \"looks\": [";
		first = true;
		IDirect3DVertexShader9* own = nullptr;
		dev->GetVertexShader(&own);
		IDirect3DPixelShader9* shader = nullptr;
		dev->GetPixelShader(&shader);
		const uint32_t major = d.vs[0] ? vs.major : 2;
		uint32_t sets = d.vs[0] ? vs.texcoord_out : 1u;
		auto pass = std::pair<IDirect3DVertexShader9*, int>{ nullptr, -1 };
		if (d.vs[0] && vs.ok && vs.uv_input >= 0)
		{
			const auto it = passers_.find(d.vs[0]);
			if (it != passers_.end()) pass = it->second;
			else
			{
				int free = -1, reg = -1;
				for (int k = 0; k < 8; ++k) if (!(vs.texcoord_out & (1u << k))) { free = k; break; }
				for (int k = 0; k < 12; ++k) if (!(vs.output_registers & (1u << k))) { reg = k; break; }
				if (free >= 0 && (major < 3 || reg >= 0))
				{
					std::vector<uint32_t> c = vs_code;
					std::vector<uint32_t> add;
					if (major >= 3) add = { 0x0200001fu, 0x80000005u | (uint32_t(free) << 16), 0xe00f0000u | uint32_t(reg) };
					add.insert(add.end(), { major >= 2 ? 0x02000001u : 0x00000001u, 0xe00f0000u | uint32_t(major >= 3 ? reg : free), 0x90e40000u | uint32_t(vs.uv_input) });
					c.insert(c.begin() + static_cast<ptrdiff_t>(vs.body), add.begin(), add.end());
					p_.check(dev->CreateVertexShader(reinterpret_cast<const DWORD*>(c.data()), &pass.first), "measure: CreateVertexShader with the raw coordinate");
					if (pass.first) pass.second = free;
				}
				passers_[d.vs[0]] = pass;
			}
		}
		const DWORD alpha_test = rs[D3DRS_ALPHATESTENABLE];
		// With its alpha test, when the plain texture is cut the same way: where leaves overlap, another one would show without
		// it. A texture whose alpha means something else would lose pixels to the test, and is drawn without it.
		const auto look = [&](uint32_t s, uint32_t set, bool zw, const char* name) {
			dev->SetPixelShader(lookup(major, set, zw, s));
			if (alpha_test == TRUE)
			{
				if (!render(d, 0, v)) return;
				uint32_t kept = 0;
				for (size_t i = 0; i < mask_.size(); ++i) kept += mask_[i] && v.px[i * 4 + 3] != 0;
				if (kept < covered_count - covered_count / 20)
				{
					dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
					const bool ok = render(d, 0, v);
					dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
					if (!ok) return;
				}
			}
			else if (!render(d, 0, v)) return;
			snprintf(text, sizeof text, "%s[%u, \"%s\", %.3f, %.4f]", first ? "" : ", ", s, name, detail_match(base, v), average(v, 3));
			out += text;
			first = false;
		};
		for (const uint32_t s : carriers)
		{
			for (uint32_t k = 0; k < 8; ++k)
			{
				if (!(sets & (1u << k))) continue;
				look(s, k, false, ("TEXCOORD" + std::to_string(k)).c_str());
				look(s, k, true, ("TEXCOORD" + std::to_string(k) + ".zw").c_str());
			}
			if (pass.first)
			{
				dev->SetVertexShader(pass.first);
				look(s, static_cast<uint32_t>(pass.second), false, "input");
				dev->SetVertexShader(own);
			}
		}
		dev->SetPixelShader(shader);
		if (own) own->Release();
		if (shader) shader->Release();
		out += "]";
	}
	return restore();
}
