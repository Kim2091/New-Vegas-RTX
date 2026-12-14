#include "std_include.hpp"
#include "vats_highlight.hpp"
#include "game.hpp"
#include "scene_graph.hpp"
#include "shared/fnv_exe.hpp"
#include "shared/common/ffp_state.hpp"

// See vats_highlight.hpp.

namespace comp::game::vats_highlight
{
	namespace
	{
		namespace sg = scene_graph;

		constexpr UINT kLogWindow = 600;
		constexpr UINT kNoFrame = 0xFFFFFFFFu;

		bool g_mask_bound = false;

		// The wrapper's own target for the overlay passes (D3DPOOL_DEFAULT,
		// the size of the target the game draws them to) and the black scene
		// they are given.
		IDirect3DTexture9* g_overlay = nullptr;
		UINT g_overlay_w = 0, g_overlay_h = 0;
		IDirect3DTexture9* g_black = nullptr;
		bool g_create_failed = false;

		UINT g_overlay_frame = kNoFrame;     // the frame an overlay pass was last drawn in
		UINT g_composited_frame = kNoFrame;  // the frame the overlay was last added in
		UINT g_mask_frame = kNoFrame;        // the frame a draw last went into the mask

		// The game's state while an overlay pass is redirected.
		constexpr D3DRENDERSTATETYPE kOverlayStates[] = {
			D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_SEPARATEALPHABLENDENABLE,
			D3DRS_COLORWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
			D3DRS_SCISSORTESTENABLE, D3DRS_SRGBWRITEENABLE };
		struct Redirect
		{
			bool active = false;
			bool query = false;
			IDirect3DSurface9* rt = nullptr;
			IDirect3DSurface9* ds = nullptr;
			IDirect3DBaseTexture9* scene = nullptr;
			DWORD slot = 0;
			D3DVIEWPORT9 viewport = {};
			DWORD states[std::size(kOverlayStates)] = {};
		} g_redirect;

		bool g_logged_mask = false, g_logged_overlay = false, g_logged_composite = false, g_logged_no_mask = false;
		UINT g_window = 0;
		uint32_t g_mask_draws = 0, g_overlay_draws = 0, g_composites = 0, g_unavailable = 0;

		UINT frame()
		{
			return shared::common::ffp_state::get().frame_count();
		}

		// The D3D texture of the frame's mask, or null: *vats_mask_rt is a
		// BSRenderedTexture while the frame has one, and the NiRenderedTexture
		// among its first members holds the texture. That member is found by
		// its class, not by a fixed offset (as menu_bg finds the menu
		// background capture).
		IDirect3DTexture9* mask_texture()
		{
			const uintptr_t at = fnv_exe::addr().vats_mask_rt;
			uint32_t rendered = 0;
			if (!at || !sg::read_u32(at, rendered) || !rendered) return nullptr;
			for (uint32_t off = 4; off <= 0x40; off += 4)
			{
				uint32_t member = 0;
				if (!sg::read_u32(rendered + off, member) || !member) continue;
				const sg::ClassInfo* ci = sg::class_of(member);
				if (!ci || ci->name != "NiRenderedTexture") continue;
				bool has_data = false;
				IDirect3DBaseTexture9* base = sg::d3d_texture(member, has_data);
				if (!base || base->GetType() != D3DRTYPE_TEXTURE) return nullptr;
				return static_cast<IDirect3DTexture9*>(base);
			}
			return nullptr;
		}

		void release_targets()
		{
			if (g_overlay) g_overlay->Release();
			if (g_black) g_black->Release();
			g_overlay = nullptr;
			g_black = nullptr;
			g_overlay_w = g_overlay_h = 0;
		}

		bool ensure_targets(IDirect3DDevice9* dev, UINT w, UINT h)
		{
			if (g_create_failed) return false;
			if (g_overlay && (g_overlay_w != w || g_overlay_h != h))
			{
				g_overlay->Release();
				g_overlay = nullptr;
			}
			if (!g_overlay)
			{
				if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_overlay,
					nullptr)) || !g_overlay)
				{
					g_overlay = nullptr;
					g_create_failed = true;
					shared::common::log("VatsHighlight", std::format("no {}x{} render target for the VATS overlay: the "
						"target highlight is not shown", w, h), shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
					return false;
				}
				g_overlay_w = w;
				g_overlay_h = h;
			}
			if (!g_black)
			{
				D3DLOCKED_RECT lr;
				if (FAILED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &g_black, nullptr)) || !g_black ||
					FAILED(g_black->LockRect(0, &lr, nullptr, 0)))
				{
					if (g_black) g_black->Release();
					g_black = nullptr;
					g_create_failed = true;
					shared::common::log("VatsHighlight", "no black texture for the VATS overlay: the target highlight "
						"is not shown", shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
					return false;
				}
				*static_cast<uint32_t*>(lr.pBits) = 0xFF000000u;
				g_black->UnlockRect(0);
			}
			return true;
		}
	}

	void on_set_render_target(DWORD idx, IDirect3DSurface9* surface)
	{
		if (idx != 0) return;
		g_mask_bound = false;
		if (!surface) return;
		IDirect3DTexture9* mask = mask_texture();
		if (!mask) return;
		// By the top level's identity, or by the surface's container.
		IDirect3DSurface9* level = nullptr;
		if (SUCCEEDED(mask->GetSurfaceLevel(0, &level)) && level)
		{
			g_mask_bound = level == surface;
			level->Release();
		}
		IDirect3DTexture9* container = nullptr;
		if (!g_mask_bound && SUCCEEDED(surface->GetContainer(IID_IDirect3DTexture9, reinterpret_cast<void**>(&container))) &&
			container)
		{
			g_mask_bound = container == mask;
			container->Release();
		}
		if (g_mask_bound && !g_logged_mask)
		{
			g_logged_mask = true;
			D3DSURFACE_DESC d = {};
			surface->GetDesc(&d);
			shared::common::log("VatsHighlight", std::format("VATS target mask: a {}x{} render target (format {}). Draws "
				"into it go to the device with the game's shaders, inside the raster-only query", d.Width, d.Height,
				static_cast<int>(d.Format)), shared::common::LOG_TYPE::LOG_TYPE_STATUS);
		}
	}

	bool mask_bound()
	{
		return g_mask_bound;
	}

	void note_mask_draw()
	{
		++g_mask_draws;
		g_mask_frame = frame();
	}

	bool begin_overlay(IDirect3DDevice9* dev, uint8_t scene_slot, uint32_t ps_hash)
	{
		Redirect& r = g_redirect;
		if (!dev || r.active || scene_slot >= 8) return false;

		IDirect3DSurface9* rt = nullptr;
		if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
		D3DSURFACE_DESC d = {};
		IDirect3DSurface9* target = nullptr;
		if (FAILED(rt->GetDesc(&d)) || !d.Width || !d.Height || !ensure_targets(dev, d.Width, d.Height) ||
			FAILED(g_overlay->GetSurfaceLevel(0, &target)) || !target)
		{
			rt->Release();
			++g_unavailable;
			return false;
		}

		const UINT now = frame();
		// A second pass of the frame (highlight and scan) adds to the first.
		const bool first = g_overlay_frame != now;
		const DWORD values[std::size(kOverlayStates)] = {
			first ? DWORD{ FALSE } : DWORD{ TRUE }, D3DBLEND_ONE, D3DBLEND_ONE, D3DBLENDOP_ADD, FALSE,
			0xFu, FALSE, FALSE, FALSE, FALSE,
			FALSE, FALSE };

		r.rt = rt;
		r.ds = nullptr;
		dev->GetDepthStencilSurface(&r.ds);
		dev->GetViewport(&r.viewport);
		r.slot = scene_slot;
		r.scene = nullptr;
		dev->GetTexture(r.slot, &r.scene);
		for (size_t i = 0; i < std::size(kOverlayStates); ++i)
		{
			dev->GetRenderState(kOverlayStates[i], &r.states[i]);
			dev->SetRenderState(kOverlayStates[i], values[i]);
		}

		// SetRenderTarget sets the viewport to the whole target.
		dev->SetRenderTarget(0, target);
		dev->SetDepthStencilSurface(nullptr);
		if (first) dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
		dev->SetTexture(r.slot, g_black);
		target->Release();

		r.query = game::force_raster_only(dev);
		r.active = true;
		g_overlay_frame = now;
		++g_overlay_draws;

		if (!g_logged_overlay)
		{
			g_logged_overlay = true;
			shared::common::log("VatsHighlight", std::format("first VATS overlay pass (PS 0x{:08X}, scene at s{}): drawn "
				"into a {}x{} target of the wrapper's with a black scene, and added over the path-traced image after "
				"the frame's RTX injection", ps_hash, scene_slot, d.Width, d.Height),
				shared::common::LOG_TYPE::LOG_TYPE_STATUS);
		}
		if (g_mask_frame != now && !g_logged_no_mask)
		{
			g_logged_no_mask = true;
			shared::common::log("VatsHighlight", std::format("a VATS overlay pass (PS 0x{:08X}) was drawn in a frame "
				"with no draw into the target mask: the mask was not recognised or the engine did not draw the target, "
				"and the highlight has nothing to show", ps_hash), shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
		}
		return true;
	}

	void end_overlay(IDirect3DDevice9* dev)
	{
		Redirect& r = g_redirect;
		if (!r.active) return;
		r.active = false;
		if (r.query) game::end_raster_only(dev);

		dev->SetTexture(r.slot, r.scene);
		for (size_t i = 0; i < std::size(kOverlayStates); ++i)
			dev->SetRenderState(kOverlayStates[i], r.states[i]);
		dev->SetRenderTarget(0, r.rt);
		dev->SetDepthStencilSurface(r.ds);
		dev->SetViewport(&r.viewport);

		if (r.scene) r.scene->Release();
		if (r.ds) r.ds->Release();
		if (r.rt) r.rt->Release();
		r.scene = nullptr;
		r.ds = nullptr;
		r.rt = nullptr;
	}

	void composite(IDirect3DDevice9* dev)
	{
		const UINT now = frame();
		if (!dev || !g_overlay || g_overlay_frame != now || g_composited_frame == now) return;

		IDirect3DSurface9* rt = nullptr;
		D3DSURFACE_DESC d = {};
		if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
		const bool sized = SUCCEEDED(rt->GetDesc(&d)) && d.Width && d.Height;
		rt->Release();
		if (!sized) return;
		g_composited_frame = now;

		// One fixed-function quad over the whole target: overlay + image.
		// Every state it sets is given back.
		constexpr D3DRENDERSTATETYPE kStates[] = {
			D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,
			D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_COLORWRITEENABLE, D3DRS_STENCILENABLE,
			D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_LIGHTING, D3DRS_SCISSORTESTENABLE, D3DRS_SRGBWRITEENABLE,
			D3DRS_CLIPPLANEENABLE, D3DRS_FILLMODE };
		constexpr DWORD kValues[] = {
			FALSE, FALSE, FALSE, TRUE, D3DBLEND_ONE,
			D3DBLEND_ONE, D3DBLENDOP_ADD, FALSE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE, FALSE,
			D3DCULL_NONE, FALSE, FALSE, FALSE, FALSE,
			0, D3DFILL_SOLID };
		struct Stage { DWORD stage; D3DTEXTURESTAGESTATETYPE type; DWORD value; };
		constexpr Stage kStages[] = {
			{ 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 }, { 0, D3DTSS_COLORARG1, D3DTA_TEXTURE },
			{ 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 }, { 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE },
			{ 0, D3DTSS_TEXCOORDINDEX, 0 }, { 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE },
			{ 1, D3DTSS_COLOROP, D3DTOP_DISABLE }, { 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE } };
		struct Sampler { D3DSAMPLERSTATETYPE type; DWORD value; };
		constexpr Sampler kSamplers[] = {
			{ D3DSAMP_MINFILTER, D3DTEXF_LINEAR }, { D3DSAMP_MAGFILTER, D3DTEXF_LINEAR }, { D3DSAMP_MIPFILTER, D3DTEXF_NONE },
			{ D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP }, { D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP }, { D3DSAMP_SRGBTEXTURE, FALSE } };
		DWORD saved_states[std::size(kStates)] = {};
		DWORD saved_stages[std::size(kStages)] = {};
		DWORD saved_samplers[std::size(kSamplers)] = {};

		IDirect3DVertexShader9* vs = nullptr;
		IDirect3DPixelShader9* ps = nullptr;
		IDirect3DVertexDeclaration9* decl = nullptr;
		IDirect3DVertexBuffer9* vb = nullptr;
		IDirect3DBaseTexture9* tex0 = nullptr;
		UINT vb_offset = 0, vb_stride = 0;
		DWORD fvf = 0;
		D3DVIEWPORT9 viewport = {};

		dev->GetVertexShader(&vs);
		dev->GetPixelShader(&ps);
		dev->GetVertexDeclaration(&decl);
		dev->GetFVF(&fvf);
		dev->GetStreamSource(0, &vb, &vb_offset, &vb_stride);
		dev->GetTexture(0, &tex0);
		dev->GetViewport(&viewport);
		for (size_t i = 0; i < std::size(kStates); ++i)
		{
			dev->GetRenderState(kStates[i], &saved_states[i]);
			dev->SetRenderState(kStates[i], kValues[i]);
		}
		for (size_t i = 0; i < std::size(kStages); ++i)
		{
			dev->GetTextureStageState(kStages[i].stage, kStages[i].type, &saved_stages[i]);
			dev->SetTextureStageState(kStages[i].stage, kStages[i].type, kStages[i].value);
		}
		for (size_t i = 0; i < std::size(kSamplers); ++i)
		{
			dev->GetSamplerState(0, kSamplers[i].type, &saved_samplers[i]);
			dev->SetSamplerState(0, kSamplers[i].type, kSamplers[i].value);
		}

		const D3DVIEWPORT9 full = { 0, 0, d.Width, d.Height, 0.0f, 1.0f };
		dev->SetViewport(&full);
		dev->SetVertexShader(nullptr);
		dev->SetPixelShader(nullptr);
		dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
		dev->SetTexture(0, g_overlay);

		// Direct3D 9 pixel centres: texel (0,0) lands on pixel (0,0).
		struct Vertex { float x, y, z, rhw, u, v; };
		const float w = static_cast<float>(d.Width) - 0.5f, h = static_cast<float>(d.Height) - 0.5f;
		const Vertex quad[4] = {
			{ -0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f }, { w, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f },
			{ -0.5f, h, 0.0f, 1.0f, 0.0f, 1.0f }, { w, h, 0.0f, 1.0f, 1.0f, 1.0f } };
		const HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));

		// Given back; DrawPrimitiveUP leaves stream 0 unset.
		dev->SetTexture(0, tex0);
		dev->SetViewport(&viewport);
		for (size_t i = 0; i < std::size(kSamplers); ++i)
			dev->SetSamplerState(0, kSamplers[i].type, saved_samplers[i]);
		for (size_t i = 0; i < std::size(kStages); ++i)
			dev->SetTextureStageState(kStages[i].stage, kStages[i].type, saved_stages[i]);
		for (size_t i = 0; i < std::size(kStates); ++i)
			dev->SetRenderState(kStates[i], saved_states[i]);
		if (decl) dev->SetVertexDeclaration(decl);
		else dev->SetFVF(fvf);
		dev->SetStreamSource(0, vb, vb_offset, vb_stride);
		dev->SetVertexShader(vs);
		dev->SetPixelShader(ps);
		if (tex0) tex0->Release();
		if (vs) vs->Release();
		if (ps) ps->Release();
		if (decl) decl->Release();
		if (vb) vb->Release();

		if (SUCCEEDED(hr)) ++g_composites;
		if (!g_logged_composite)
		{
			g_logged_composite = true;
			shared::common::log("VatsHighlight", std::format("first VATS overlay added over the path-traced image "
				"({}x{} overlay onto a {}x{} target{})", g_overlay_w, g_overlay_h, d.Width, d.Height,
				SUCCEEDED(hr) ? "" : "; the draw FAILED"),
				SUCCEEDED(hr) ? shared::common::LOG_TYPE::LOG_TYPE_STATUS : shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}
	}

	void on_present()
	{
		if (++g_window < kLogWindow) return;
		if (g_mask_draws || g_overlay_draws || g_composites || g_unavailable)
			shared::common::log("VatsHighlight", std::format("last {} frames: {} draws into the VATS target mask; {} "
				"overlay passes redirected ({} not: no target); overlay added over the image in {} frames", g_window,
				g_mask_draws, g_overlay_draws, g_unavailable, g_composites));
		g_window = 0;
		g_mask_draws = g_overlay_draws = g_composites = g_unavailable = 0;
	}

	void on_reset()
	{
		// The render target is D3DPOOL_DEFAULT: gone before the real Reset.
		release_targets();
		g_create_failed = false;
		g_mask_bound = false;
		g_overlay_frame = kNoFrame;
		g_redirect = {};
	}
}
