// framecap_testhost.exe --answers
// Asks a Direct3D 9 device the questions games and mods ask and prints one line per answer. tests.py compares the lines of
// the plain device with those behind the Remix bridge: whatever stands between a game and Direct3D must answer like it.
#include <windows.h>
#include <d3d9.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

HWND make_window();

namespace
{
	void say(const char* question, const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		printf("answer: %s: ", question);
		vprintf(format, args);
		printf("\n");
		va_end(args);
	}
	// A question whose answer is a result code. One that crashes the callee must not end the list.
	template<typename Ask> HRESULT guarded(const Ask& ask, bool& crashed)
	{
		__try { return ask(); }
		__except (EXCEPTION_EXECUTE_HANDLER) { crashed = true; return E_FAIL; }
	}
	template<typename Ask> void say_result(const char* question, const Ask& ask)
	{
		bool crashed = false;
		const HRESULT hr = guarded(ask, crashed);
		if (crashed) say(question, "crashes"); else say(question, "%08lx", hr);
	}
#define say_hr(question, x) say_result(question, [&]() -> HRESULT { return x; })

	void area(IDirect3DDevice9* dev, const char* when)
	{
		D3DVIEWPORT9 v{ 9, 9, 9, 9, 9, 9 };
		RECT r{ 9, 9, 9, 9 };
		const HRESULT a = dev->GetViewport(&v), b = dev->GetScissorRect(&r);
		char q[128];
		snprintf(q, sizeof q, "viewport and scissor %s", when);
		say(q, "%08lx %lu %lu %lu %lu %g %g, %08lx %ld %ld %ld %ld", a, v.X, v.Y, v.Width, v.Height, v.MinZ, v.MaxZ, b, r.left, r.top, r.right, r.bottom);
	}
	uint32_t sum(const void* p, size_t bytes)
	{
		uint32_t h = 2166136261u;
		for (size_t i = 0; i < bytes; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
		return h;
	}
	uint32_t sum(const D3DLOCKED_RECT& l, UINT row, UINT rows)
	{
		uint32_t h = 0;
		for (UINT y = 0; y < rows; ++y) h = h * 31 + sum(static_cast<const uint8_t*>(l.pBits) + y * l.Pitch, row);
		return h;
	}
	ULONG count(IUnknown* o) { if (!o) return 0; o->AddRef(); return o->Release(); }

	void targets(IDirect3DDevice9* dev)
	{
		area(dev, "at the start");
		IDirect3DTexture9 *t = nullptr, *mips = nullptr;
		dev->CreateTexture(256, 128, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, nullptr);
		dev->CreateTexture(512, 512, 3, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &mips, nullptr);
		IDirect3DSurface9 *s = nullptr, *small_level = nullptr, *bb = nullptr, *rt = nullptr;
		t->GetSurfaceLevel(0, &s);
		mips->GetSurfaceLevel(2, &small_level);
		say_hr("GetBackBuffer", dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb));
		IDirect3DSurface9* missing = nullptr;
		say_hr("GetBackBuffer 5", dev->GetBackBuffer(0, 5, D3DBACKBUFFER_TYPE_MONO, &missing));
		missing = nullptr;
		say_hr("GetBackBuffer of a second swap chain", dev->GetBackBuffer(1, 0, D3DBACKBUFFER_TYPE_MONO, &missing));
		say_hr("GetRenderTarget 0", dev->GetRenderTarget(0, &rt));
		say("the first target is the back buffer", "%d", bb == rt);
		D3DSURFACE_DESC d{};
		say_hr("back buffer's GetDesc", bb->GetDesc(&d));
		say("back buffer", "%u x %u format %d usage %lx pool %d type %d samples %d %lu", d.Width, d.Height, d.Format, d.Usage, d.Pool, d.Type, d.MultiSampleType, d.MultiSampleQuality);
		void* container = nullptr;
		say_hr("back buffer's swap chain", bb->GetContainer(__uuidof(IDirect3DSwapChain9), &container));
		if (container) static_cast<IUnknown*>(container)->Release();
		container = nullptr;
		say_hr("back buffer's texture", bb->GetContainer(__uuidof(IDirect3DTexture9), &container));
		container = nullptr;
		say_hr("target's texture", s->GetContainer(__uuidof(IDirect3DTexture9), &container));
		say("target's texture is the texture", "%d", container == t);
		if (container) static_cast<IUnknown*>(container)->Release();
		container = nullptr;
		say_hr("first target's swap chain", rt->GetContainer(__uuidof(IDirect3DSwapChain9), &container));
		if (container) static_cast<IUnknown*>(container)->Release();

		say_hr("SetRenderTarget 0", dev->SetRenderTarget(0, s));
		area(dev, "after a new target");
		D3DVIEWPORT9 v{ 10, 20, 30, 40, 0.25f, 0.5f };
		RECT r{ 1, 2, 3, 4 };
		dev->SetViewport(&v);
		dev->SetScissorRect(&r);
		area(dev, "after setting them");
		dev->SetRenderTarget(0, s);
		area(dev, "after the same target again");
		dev->SetViewport(&v);
		dev->SetRenderTarget(0, small_level);
		area(dev, "after a target that is a small level");
		dev->SetViewport(&v);
		say_hr("SetRenderTarget 1", dev->SetRenderTarget(1, s));
		area(dev, "after a second target");
		say_hr("SetRenderTarget 1 to none", dev->SetRenderTarget(1, nullptr));
		say_hr("SetRenderTarget 0 to none", dev->SetRenderTarget(0, nullptr));
		say_hr("SetRenderTarget 7", dev->SetRenderTarget(7, s));
		IDirect3DSurface9* none = bb;
		say_hr("GetRenderTarget 1 without one", dev->GetRenderTarget(1, &none));
		say("the missing target", "%d", none == nullptr);
		say_hr("GetRenderTarget 7", dev->GetRenderTarget(7, &none));
		dev->SetRenderTarget(0, bb);
		area(dev, "back on the back buffer");

		IDirect3DSurface9 *depth = nullptr, *no_depth = bb;
		say_hr("GetDepthStencilSurface", dev->GetDepthStencilSurface(&depth));
		say_hr("SetDepthStencilSurface to none", dev->SetDepthStencilSurface(nullptr));
		say_hr("GetDepthStencilSurface without one", dev->GetDepthStencilSurface(&no_depth));
		say("the missing depth", "%d", no_depth == nullptr);
		dev->SetDepthStencilSurface(depth);

		// A state block holds the viewport and scissor of the time it was captured.
		IDirect3DStateBlock9* block = nullptr;
		dev->SetViewport(&v);
		dev->SetScissorRect(&r);
		say_hr("CreateStateBlock", dev->CreateStateBlock(D3DSBT_ALL, &block));
		dev->SetRenderTarget(0, s);
		area(dev, "before a state block's Apply");
		if (block) { block->Apply(); area(dev, "after a state block's Apply"); block->Capture(); block->Release(); }
		block = nullptr;
		dev->BeginStateBlock();
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetViewport(&v);
		say_hr("EndStateBlock", dev->EndStateBlock(&block));
		dev->SetRenderTarget(0, bb);
		area(dev, "after recording a state block");
		if (block) { block->Apply(); area(dev, "after the recorded state block's Apply"); block->Release(); }
		dev->SetRenderState(D3DRS_LIGHTING, TRUE);

		for (IUnknown* o : { static_cast<IUnknown*>(s), static_cast<IUnknown*>(small_level), static_cast<IUnknown*>(t), static_cast<IUnknown*>(mips), static_cast<IUnknown*>(depth), static_cast<IUnknown*>(rt) }) if (o) o->Release();
		dev->SetRenderTarget(0, bb);
		area(dev, "at the end");
		bb->Release();
	}

	void locks(IDirect3DDevice9* dev)
	{
		D3DLOCKED_RECT l{};
		IDirect3DTexture9 *managed = nullptr, *fixed = nullptr, *dynamic = nullptr, *system = nullptr;
		dev->CreateTexture(64, 64, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &managed, nullptr);
		say_hr("lock of a new managed texture", managed->LockRect(0, &l, nullptr, 0));
		say("a new managed texture's row", "%d", l.Pitch);
		say("a new managed texture's contents", "%08x", sum(l, 256, 64));
		memset(l.pBits, 0x55, 64 * l.Pitch);
		say_hr("its unlock", managed->UnlockRect(0));
		say_hr("a second unlock", managed->UnlockRect(0));
		RECT part{ 8, 8, 16, 16 };
		say_hr("lock of a part", managed->LockRect(0, &l, &part, 0));
		say("the part's row", "%d", l.Pitch);
		say_hr("a lock inside a lock", managed->LockRect(0, &l, nullptr, 0));
		managed->UnlockRect(0);
		say_hr("lock of a missing level", managed->LockRect(5, &l, nullptr, 0));
		say_hr("lock without a place for the answer", managed->LockRect(0, nullptr, nullptr, 0));
		say_hr("CreateTexture in the default pool", dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &fixed, nullptr));
		say_hr("lock of a texture the processor cannot reach", fixed->LockRect(0, &l, nullptr, 0));
		fixed->UnlockRect(0);
		dev->CreateTexture(64, 64, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dynamic, nullptr);
		say_hr("lock of a dynamic texture", dynamic->LockRect(0, &l, nullptr, D3DLOCK_DISCARD));
		if (l.pBits) memset(l.pBits, 0x11, 64 * l.Pitch);
		dynamic->UnlockRect(0);
		dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &system, nullptr);
		system->LockRect(0, &l, nullptr, 0);
		memset(l.pBits, 0x22, 64 * l.Pitch);
		system->UnlockRect(0);
		system->LockRect(0, &l, nullptr, D3DLOCK_READONLY);
		say("a system texture read back", "%08x", sum(l, 256, 64));
		system->UnlockRect(0);
		say_hr("UpdateTexture", dev->UpdateTexture(system, fixed));
		say("levels", "%lu %lu", managed->GetLevelCount(), fixed->GetLevelCount());
		D3DSURFACE_DESC d{};
		say_hr("GetLevelDesc of a missing level", managed->GetLevelDesc(9, &d));

		IDirect3DVolumeTexture9* volume = nullptr;
		dev->CreateVolumeTexture(16, 8, 4, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &volume, nullptr);
		D3DLOCKED_BOX b{};
		say_hr("lock of a volume", volume->LockBox(0, &b, nullptr, 0));
		say("the volume's rows and slices", "%d %d", b.RowPitch, b.SlicePitch);
		for (int z = 0; z < 4; ++z) memset(static_cast<uint8_t*>(b.pBits) + z * b.SlicePitch, 0x30 + z, b.SlicePitch);
		volume->UnlockBox(0);
		const D3DBOX inner{ 4, 2, 8, 4, 1, 3 };
		say_hr("lock of a box", volume->LockBox(0, &b, &inner, 0));
		say("the box's rows and slices", "%d %d", b.RowPitch, b.SlicePitch);
		say("what the box holds", "%02x %02x", static_cast<uint8_t*>(b.pBits)[0], static_cast<uint8_t*>(b.pBits)[b.SlicePitch]);
		for (int z = 0; z < 2; ++z) for (int y = 0; y < 2; ++y) memset(static_cast<uint8_t*>(b.pBits) + z * b.SlicePitch + y * b.RowPitch, 0x77, 16);
		volume->UnlockBox(0);
		volume->LockBox(0, &b, nullptr, D3DLOCK_READONLY);
		uint32_t all = 0;
		for (int z = 0; z < 4; ++z) for (int y = 0; y < 8; ++y) all = all * 31 + sum(static_cast<uint8_t*>(b.pBits) + z * b.SlicePitch + y * b.RowPitch, 64);
		say("the volume read back", "%08x", all);
		volume->UnlockBox(0);

		// The card's own copy of what a game uploads, read back through a target.
		IDirect3DSurface9 *target = nullptr, *memory = nullptr, *level = nullptr;
		dev->CreateRenderTarget(64, 64, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, nullptr);
		dev->CreateOffscreenPlainSurface(64, 64, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &memory, nullptr);
		fixed->GetSurfaceLevel(0, &level);
		say_hr("StretchRect", dev->StretchRect(level, nullptr, target, nullptr, D3DTEXF_NONE));
		say_hr("GetRenderTargetData", dev->GetRenderTargetData(target, memory));
		say_hr("lock of the copy", memory->LockRect(&l, nullptr, D3DLOCK_READONLY));
		say("the copy", "%08x", sum(l, 256, 64));
		memory->UnlockRect();
		say_hr("ColorFill", dev->ColorFill(target, nullptr, 0xff102030));
		say_hr("GetRenderTargetData again", dev->GetRenderTargetData(target, memory));
		memory->LockRect(&l, nullptr, D3DLOCK_READONLY);
		say("the second copy", "%08x", sum(l, 256, 64));
		memory->UnlockRect();
		say_hr("lock of a target that is not lockable", target->LockRect(&l, nullptr, D3DLOCK_READONLY));
		target->UnlockRect();
		for (IUnknown* o : { static_cast<IUnknown*>(level), static_cast<IUnknown*>(target), static_cast<IUnknown*>(memory), static_cast<IUnknown*>(volume), static_cast<IUnknown*>(managed), static_cast<IUnknown*>(fixed), static_cast<IUnknown*>(dynamic), static_cast<IUnknown*>(system) }) if (o) o->Release();
	}

	void print_format(IDirect3DDevice9* dev, const char* question)
	{
		IDirect3DVertexDeclaration9* decl = nullptr;
		dev->GetVertexDeclaration(&decl);
		if (!decl) { say(question, "none"); return; }
		D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1] = {};
		UINT n = 0;
		decl->GetDeclaration(e, &n);
		char text[512] = "";
		for (UINT i = 0; i < n && i < 17; ++i) snprintf(text + strlen(text), sizeof text - strlen(text), "%d:%d:%d:%d:%d:%d ", e[i].Stream, e[i].Offset, e[i].Type, e[i].Method, e[i].Usage, e[i].UsageIndex);
		say(question, "%u, %s", n, text);
		decl->Release();
	}

	void states(IDirect3DDevice9* dev)
	{
		char q[64];
		for (DWORD i = 7; i < 210; ++i)
		{
			// Only the documented ones: the others hold whatever the implementation likes.
			const bool documented = i <= 9 || (i >= 14 && i <= 16) || i == 19 || i == 20 || (i >= 22 && i <= 29) || (i >= 34 && i <= 38) || i == 48 || (i >= 52 && i <= 60) || (i >= 128 && i <= 137) || i == 139 || (i >= 140 && i <= 143)
				|| (i >= 145 && i <= 148) || i == 151 || i == 152 || (i >= 154 && i <= 163) || i == 165 || i == 167 || i == 168 || (i >= 170 && i <= 176) || (i >= 178 && i <= 195) || i >= 198;
			if (!documented) continue;
			DWORD v = 0;
			const HRESULT hr = dev->GetRenderState(D3DRENDERSTATETYPE(i), &v);
			snprintf(q, sizeof q, "render state %lu", i);
			say(q, "%08lx %lx", hr, v);
		}
		uint32_t h = 0;
		for (DWORD s = 0; s < 16; ++s) for (DWORD i = 1; i < 14; ++i) { DWORD v = 0; dev->GetSamplerState(s, D3DSAMPLERSTATETYPE(i), &v); h = h * 31 + v; }
		say("sampler states", "%08x", h);
		for (DWORD s = 0; s < 8; ++s) for (const DWORD i : { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 22, 23, 24, 26, 27, 28, 32 })
		{
			DWORD v = 0;
			const HRESULT hr = dev->GetTextureStageState(s, D3DTEXTURESTAGESTATETYPE(i), &v);
			snprintf(q, sizeof q, "texture stage %lu state %lu", s, i);
			say(q, "%08lx %lx", hr, v);
		}
		D3DMATRIX m{};
		say_hr("GetTransform", dev->GetTransform(D3DTS_WORLD, &m));
		say("the world matrix", "%g %g %g %g", m._11, m._12, m._44, m._41);
		D3DMATERIAL9 material{};
		dev->GetMaterial(&material);
		say("the material", "%g %g %g", material.Diffuse.r, material.Ambient.r, material.Power);
		float c[4] = { 1, 2, 3, 4 }, got[4] = {};
		say_hr("SetVertexShaderConstantF", dev->SetVertexShaderConstantF(255, c, 1));
		say_hr("GetVertexShaderConstantF", dev->GetVertexShaderConstantF(255, got, 1));
		say("the constant", "%g %g %g %g", got[0], got[1], got[2], got[3]);
		say_hr("constants past the end", dev->SetVertexShaderConstantF(255, c, 2));
		say_hr("pixel constants past the end", dev->SetPixelShaderConstantF(224, c, 1));
		IDirect3DVertexShader9* vs = reinterpret_cast<IDirect3DVertexShader9*>(1);
		say_hr("GetVertexShader without one", dev->GetVertexShader(&vs));
		say("the missing shader", "%d", vs == nullptr);
		IDirect3DBaseTexture9* t = reinterpret_cast<IDirect3DBaseTexture9*>(1);
		say_hr("GetTexture without one", dev->GetTexture(0, &t));
		say("the missing texture", "%d", t == nullptr);
		IDirect3DVertexBuffer9* vb = reinterpret_cast<IDirect3DVertexBuffer9*>(1);
		UINT offset = 7, stride = 7;
		say_hr("GetStreamSource without one", dev->GetStreamSource(0, &vb, &offset, &stride));
		say("the missing stream", "%d %u %u", vb == nullptr, offset, stride);
		IDirect3DIndexBuffer9* ib = reinterpret_cast<IDirect3DIndexBuffer9*>(1);
		say_hr("GetIndices without any", dev->GetIndices(&ib));
		say("the missing indices", "%d", ib == nullptr);
		DWORD fvf = 7;
		say_hr("GetFVF", dev->GetFVF(&fvf));
		say("the vertex format", "%lx", fvf);
		dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
		dev->GetFVF(&fvf);
		say("the vertex format set", "%lx", fvf);
		IDirect3DVertexDeclaration9* decl = nullptr;
		say_hr("GetVertexDeclaration", dev->GetVertexDeclaration(&decl));
		say("a vertex format gives a declaration", "%d", decl != nullptr);
		if (decl) { UINT n = 0; decl->GetDeclaration(nullptr, &n); say("its elements", "%u", n); decl->Release(); }
		if (decl) print_format(dev, "the vertex format's declaration");
		for (const DWORD f : { D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2, D3DFVF_XYZB3 | D3DFVF_NORMAL, D3DFVF_XYZB4 | D3DFVF_LASTBETA_UBYTE4 | D3DFVF_TEX1, D3DFVF_XYZB5 | D3DFVF_LASTBETA_D3DCOLOR,
			D3DFVF_XYZB5, D3DFVF_XYZW | D3DFVF_PSIZE | D3DFVF_TEX3 | D3DFVF_TEXCOORDSIZE1(0) | D3DFVF_TEXCOORDSIZE3(1) | D3DFVF_TEXCOORDSIZE4(2) })
		{
			dev->SetFVF(f);
			snprintf(q, sizeof q, "declaration of vertex format %lx", f);
			print_format(dev, q);
		}
		// A declaration of the game's own has no vertex format, and an empty vertex format changes nothing.
		const D3DVERTEXELEMENT9 own[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 }, { 0, 12, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TANGENT, 0 }, D3DDECL_END() };
		IDirect3DVertexDeclaration9 *mine = nullptr, *current = nullptr;
		dev->CreateVertexDeclaration(own, &mine);
		dev->SetVertexDeclaration(mine);
		dev->GetFVF(&fvf);
		say("the vertex format of a declaration", "%lx", fvf);
		say_hr("an empty vertex format", dev->SetFVF(0));
		dev->GetVertexDeclaration(&current);
		say("the declaration stays", "%d", current == mine);
		if (current) current->Release();
		// Mods save and restore what the game set, by hand or with a state block.
		dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
		IDirect3DStateBlock9* block = nullptr;
		dev->CreateStateBlock(D3DSBT_ALL, &block);
		current = nullptr;
		dev->GetVertexDeclaration(&current);
		dev->SetVertexDeclaration(mine);
		dev->SetVertexDeclaration(current);
		dev->GetFVF(&fvf);
		say("the vertex format after restoring its declaration", "%lx", fvf);
		if (current) current->Release();
		dev->SetVertexDeclaration(mine);
		if (block) { block->Apply(); block->Release(); }
		dev->GetFVF(&fvf);
		say("the vertex format after a state block", "%lx", fvf);
		dev->BeginStateBlock();
		dev->SetVertexDeclaration(mine);
		block = nullptr;
		dev->EndStateBlock(&block);
		dev->GetFVF(&fvf);
		say("the vertex format while a block recorded another", "%lx", fvf);
		if (block) { block->Apply(); block->Release(); }
		dev->GetFVF(&fvf);
		say("the vertex format after that block", "%lx", fvf);
		dev->SetVertexDeclaration(nullptr);
		say("references to the declaration", "%lu", count(mine));
		mine->Release();
		UINT frequency = 7;
		say_hr("GetStreamSourceFreq", dev->GetStreamSourceFreq(0, &frequency));
		say("the stream's frequency", "%u", frequency);
		say_hr("GetClipPlane", dev->GetClipPlane(0, c));
		say("the clip plane", "%g %g %g %g", c[0], c[1], c[2], c[3]);
	}

	void objects(IDirect3DDevice9* dev)
	{
		D3DDEVICE_CREATION_PARAMETERS cp{};
		say_hr("GetCreationParameters", dev->GetCreationParameters(&cp));
		say("created with", "%u %d %lx", cp.AdapterOrdinal, cp.DeviceType, cp.BehaviorFlags);
		say("references to the device", "%lu", count(dev));
		IDirect3DTexture9* t = nullptr;
		dev->CreateTexture(16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr);
		say("references to the device with a texture", "%lu", count(dev));
		say("references to a new texture", "%lu", count(t));
		IDirect3DSurface9 *a = nullptr, *b = nullptr;
		t->GetSurfaceLevel(0, &a);
		t->GetSurfaceLevel(0, &b);
		say("a level is one object", "%d", a == b);
		say("references to the texture and its level", "%lu %lu", count(t), count(a));
		a->Release();
		b->Release();
		dev->SetTexture(0, t);
		say("references to a texture in use", "%lu", count(t));
		IDirect3DBaseTexture9* got = nullptr;
		dev->GetTexture(0, &got);
		say("GetTexture gives the texture", "%d", got == t);
		if (got) got->Release();
		say_hr("SetPrivateData", t->SetPrivateData(__uuidof(IUnknown), "abcd", 4, 0));
		char data[8] = {};
		DWORD size = 2;
		say_hr("GetPrivateData with too little room", t->GetPrivateData(__uuidof(IUnknown), data, &size));
		say("the room it needs", "%lu", size);
		say_hr("GetPrivateData", t->GetPrivateData(__uuidof(IUnknown), data, &size));
		say("the private data", "%.4s", data);
		say_hr("SetPrivateData again", t->SetPrivateData(__uuidof(IUnknown), "efghij", 6, 0));
		size = sizeof data;
		t->GetPrivateData(__uuidof(IUnknown), data, &size);
		say("the private data now", "%lu %.6s", size, data);
		say_hr("GetPrivateData of something else", t->GetPrivateData(__uuidof(IDirect3D9), data, &size));
		say_hr("SetPrivateData with an object", t->SetPrivateData(__uuidof(IDirect3D9), dev, sizeof(IUnknown*), D3DSPD_IUNKNOWN));
		say("references to the device with it", "%lu", count(dev));
		t->SetPrivateData(__uuidof(IDirect3D9), dev, sizeof(IUnknown*), D3DSPD_IUNKNOWN);
		say("references to the device with it set twice", "%lu", count(dev));
		IUnknown* attached = nullptr;
		size = sizeof attached;
		say_hr("GetPrivateData of an object", t->GetPrivateData(__uuidof(IDirect3D9), &attached, &size));
		say("the attached object", "%d", attached == dev);
		if (attached) attached->Release();
		say_hr("FreePrivateData", t->FreePrivateData(__uuidof(IDirect3D9)));
		say_hr("FreePrivateData again", t->FreePrivateData(__uuidof(IDirect3D9)));
		say("references to the device after it", "%lu", count(dev));
		say("type, priority", "%d %lu %lu", t->GetType(), t->SetPriority(3), t->GetPriority());
		IDirect3DDevice9* owner = nullptr;
		t->GetDevice(&owner);
		say("the texture's device is the device", "%d", owner == dev);
		if (owner) owner->Release();
		dev->SetTexture(0, nullptr);
		say("the last reference to the texture", "%lu", t->Release());
		say("references to the device without it", "%lu", count(dev));

		IDirect3DVertexBuffer9* vb = nullptr;
		say_hr("CreateVertexBuffer", dev->CreateVertexBuffer(256, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, nullptr));
		void* p = nullptr;
		say_hr("lock of a buffer", vb->Lock(16, 32, &p, 0));
		memset(p, 0x44, 32);
		vb->Unlock();
		say_hr("lock of a whole buffer", vb->Lock(0, 0, &p, 0));
		say("what the buffer holds", "%08x", sum(static_cast<uint8_t*>(p) + 16, 32));
		vb->Unlock();
		D3DVERTEXBUFFER_DESC d{};
		vb->GetDesc(&d);
		say("the buffer", "%d %d %lx %d %u %lx", d.Format, d.Type, d.Usage, d.Pool, d.Size, d.FVF);
		say_hr("SetStreamSource", dev->SetStreamSource(0, vb, 32, 16));
		IDirect3DVertexBuffer9* bound = nullptr;
		UINT offset = 0, stride = 0;
		dev->GetStreamSource(0, &bound, &offset, &stride);
		say("GetStreamSource", "%d %u %u", bound == vb, offset, stride);
		if (bound) bound->Release();
		dev->SetStreamSource(0, nullptr, 0, 0);
		vb->Release();
		IDirect3DIndexBuffer9* ib = nullptr;
		say_hr("CreateIndexBuffer", dev->CreateIndexBuffer(64, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr));
		say_hr("lock of indices without a place for the answer", ib->Lock(0, 0, nullptr, 0));
		say_hr("lock of indices", ib->Lock(0, 0, &p, 0));
		ib->Unlock();
		ib->Release();

		IDirect3DQuery9* query = nullptr;
		say_hr("whether occlusion queries exist", dev->CreateQuery(D3DQUERYTYPE_OCCLUSION, nullptr));
		say_hr("CreateQuery", dev->CreateQuery(D3DQUERYTYPE_EVENT, &query));
		if (query) { say("the query's answer has", "%lu bytes", query->GetDataSize()); query->Release(); }
		IDirect3DSwapChain9* chain = nullptr;
		say_hr("GetSwapChain", dev->GetSwapChain(0, &chain));
		if (chain)
		{
			D3DPRESENT_PARAMETERS pp{};
			chain->GetPresentParameters(&pp);
			say("the swap chain", "%u %u %d %u %d %d %d", pp.BackBufferWidth, pp.BackBufferHeight, pp.BackBufferFormat, pp.BackBufferCount, pp.SwapEffect, pp.Windowed, pp.EnableAutoDepthStencil);
			chain->Release();
		}
		chain = nullptr;
		say_hr("GetSwapChain 1", dev->GetSwapChain(1, &chain));
		if (chain) chain->Release();
		say("swap chains", "%u", dev->GetNumberOfSwapChains());
		say_hr("TestCooperativeLevel", dev->TestCooperativeLevel());
		IUnknown* unknown = nullptr;
		say_hr("QueryInterface for something else", dev->QueryInterface(__uuidof(IDirect3DTexture9), reinterpret_cast<void**>(&unknown)));
	}

	// A rectangle in pixels of the target, at one depth, filled with texture 0 or with white.
	void rectangle(IDirect3DDevice9* dev, float x0, float x1, float z, bool textured)
	{
		struct Corner { float x, y, z, w, u, v; };
		const Corner c[] = { { x0, 0, z, 1, x0 / 640, 0 }, { x1, 0, z, 1, x1 / 640, 0 }, { x0, 480, z, 1, x0 / 640, 1 }, { x1, 480, z, 1, x1 / 640, 1 } };
		dev->SetTextureStageState(0, D3DTSS_COLOROP, textured ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
		dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, c, sizeof c[0]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	}

	// Draws a depth texture as a picture and says what its two halves hold.
	void say_depth(IDirect3DDevice9* dev, const char* question, IDirect3DTexture9* depth, IDirect3DSurface9* target, IDirect3DSurface9* copy)
	{
		dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff00ff00, 1.0f, 0);
		dev->SetTexture(0, depth);
		rectangle(dev, 0, 640, 0.5f, true);
		dev->SetTexture(0, nullptr);
		dev->SetRenderState(D3DRS_ZENABLE, TRUE);
		D3DLOCKED_RECT l{};
		if (FAILED(dev->GetRenderTargetData(target, copy)) || FAILED(copy->LockRect(&l, nullptr, D3DLOCK_READONLY))) return say(question, "cannot be read");
		const auto at = [&l](UINT x) { return *reinterpret_cast<const DWORD*>(static_cast<const uint8_t*>(l.pBits) + 240 * l.Pitch + 4 * x) & 0xff0000; };
		say(question, "%06lx %06lx", at(160), at(480));
		copy->UnlockRect();
	}

	// Mods read the depth buffer through formats and render states that the makers of graphics cards added to Direct3D 9.
	// Depth Resolve copies the depth buffer into an INTZ texture with the state "RESZ".
	void depth_tricks(IDirect3DDevice9* dev)
	{
		IDirect3D9* d3d = nullptr;
		dev->GetDirect3D(&d3d);
		const auto four = [](const char* c) { return D3DFORMAT(MAKEFOURCC(c[0], c[1], c[2], c[3])); };
		char q[64];
		for (const char* name : { "RESZ", "INTZ", "RAWZ", "DF24", "DF16", "NULL", "ATOC", "INST", "R2VB", "ATI1", "ATI2" })
			for (const DWORD usage : { DWORD(0), DWORD(D3DUSAGE_RENDERTARGET), DWORD(D3DUSAGE_DEPTHSTENCIL) })
				for (const D3DRESOURCETYPE type : { D3DRTYPE_SURFACE, D3DRTYPE_TEXTURE })
				{
					snprintf(q, sizeof q, "format %s usage %lu type %d", name, usage, type);
					say_hr(q, d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, usage, type, four(name)));
				}
		d3d->Release();

		IDirect3DTexture9* depth = nullptr;
		IDirect3DSurface9 *level = nullptr, *target = nullptr, *copy = nullptr, *back = nullptr, *own_depth = nullptr;
		say_hr("CreateTexture INTZ", dev->CreateTexture(640, 480, 1, D3DUSAGE_DEPTHSTENCIL, four("INTZ"), D3DPOOL_DEFAULT, &depth, nullptr));
		if (!depth) return;
		depth->GetSurfaceLevel(0, &level);
		D3DSURFACE_DESC d{};
		say_hr("INTZ level's GetDesc", level->GetDesc(&d));
		say("INTZ level", "%u x %u format %08x usage %lx pool %d type %d", d.Width, d.Height, d.Format, d.Usage, d.Pool, d.Type);
		dev->CreateRenderTarget(640, 480, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, nullptr);
		dev->CreateOffscreenPlainSurface(640, 480, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, nullptr);
		dev->GetRenderTarget(0, &back);
		dev->GetDepthStencilSurface(&own_depth);
		dev->SetRenderTarget(0, target);
		dev->BeginScene();
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);

		say_hr("SetDepthStencilSurface INTZ", dev->SetDepthStencilSurface(level));
		say_hr("Clear of an INTZ depth buffer", dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.25f, 0));
		rectangle(dev, 0, 320, 0.75f, false);
		dev->SetDepthStencilSurface(own_depth);
		say_depth(dev, "depth of an INTZ depth buffer", depth, target, copy);

		dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.125f, 0);
		rectangle(dev, 0, 320, 0.5f, false);
		// The draw brings the state set so far to the graphics card, and a state of its own starts the copy.
		dev->SetTexture(0, depth);
		dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
		const float point[] = { 0, 0, 0, 1, 0, 0 };
		dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
		dev->DrawPrimitiveUP(D3DPT_POINTLIST, 1, point, sizeof point);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		dev->SetRenderState(D3DRS_ZENABLE, TRUE);
		dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
		DWORD before = 0;
		dev->GetRenderState(D3DRS_POINTSIZE, &before);
		say_hr("SetRenderState RESZ", dev->SetRenderState(D3DRS_POINTSIZE, 0x7fa05000));
		dev->SetRenderState(D3DRS_POINTSIZE, before);
		dev->SetTexture(0, nullptr);
		say_depth(dev, "depth copied with RESZ", depth, target, copy);

		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		dev->SetRenderState(D3DRS_LIGHTING, TRUE);
		dev->EndScene();
		dev->SetRenderTarget(0, back);
		dev->SetDepthStencilSurface(own_depth);
		for (IUnknown* o : { static_cast<IUnknown*>(level), static_cast<IUnknown*>(target), static_cast<IUnknown*>(copy), static_cast<IUnknown*>(back), static_cast<IUnknown*>(own_depth) }) if (o) o->Release();
		say("the last reference to the INTZ texture", "%lu", depth->Release());
	}
}

int ask_the_device()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	const HWND window = make_window();
	IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
	D3DPRESENT_PARAMETERS pp{};
	pp.BackBufferWidth = 640; pp.BackBufferHeight = 480; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8; pp.hDeviceWindow = window;
	pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
	IDirect3DDevice9* dev = nullptr;
	say_hr("CreateDevice", d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &dev));
	if (!dev) return 1;
	states(dev);
	targets(dev);
	locks(dev);
	objects(dev);
	depth_tricks(dev);
	area(dev, "before Reset");
	pp.BackBufferWidth = 800; pp.BackBufferHeight = 600;
	say_hr("Reset", dev->Reset(&pp));
	area(dev, "after Reset");
	targets(dev);
	for (int i = 0; i < 3; ++i) dev->Present(nullptr, nullptr, nullptr, nullptr);
	say("the last reference to the device", "%lu", dev->Release());
	say("the last reference to Direct3D", "%lu", d3d->Release());
	printf("done\n");
	return 0;
}
