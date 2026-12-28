// Test program for the frame tools: draws a small scene in which it is known what every draw's picture comes from.
//   framecap_testhost.exe FRAMES OUT_DIR [--record FRAME COUNT]
// It writes its own pictures of every frame (frameN.fcimage) and draws.json, the truth about each draw. With --record it
// asks the proxy for a recording the way a user does, with the trigger file.
//   framecap_testhost.exe --ex | --ex-create-device
// Draws one triangle through Direct3D 9Ex and asks for a recording of it.
//   framecap_testhost.exe --answers
// Prints what the device answers to a game's questions (answers.cpp).
// The shaders are assembled at run time by D3DAssemble (d3dcompiler_47.dll; Wine's has it).
#include <windows.h>
#include <d3d9.h>
#include <d3dcommon.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

HWND make_window();
int ask_the_device();

namespace
{
	IDirect3DDevice9* dev = nullptr;
	int g_errors = 0;
#define OK(x) do { const HRESULT hr_ = (x); if (FAILED(hr_)) { printf("ERROR line %d: %s = %08lx\n", __LINE__, #x, hr_); ++g_errors; } } while (0)

	using AssembleFn = HRESULT(WINAPI*)(const void*, SIZE_T, const char*, const D3D_SHADER_MACRO*, ID3DInclude*, UINT, ID3DBlob**, ID3DBlob**);
	std::vector<uint8_t> assemble(const char* text)
	{
		static const auto fn = reinterpret_cast<AssembleFn>(GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DAssemble"));
		ID3DBlob *code = nullptr, *err = nullptr;
		if (!fn || FAILED(fn(text, strlen(text), nullptr, nullptr, nullptr, 0, &code, &err)) || !code)
		{
			printf("ERROR assembling:\n%s\n%s\n", text, err ? static_cast<const char*>(err->GetBufferPointer()) : "");
			++g_errors;
			return {};
		}
		const auto* p = static_cast<const uint8_t*>(code->GetBufferPointer());
		return { p, p + code->GetBufferSize() };
	}
	IDirect3DVertexShader9* vs(const char* t)
	{
		IDirect3DVertexShader9* s = nullptr;
		const auto c = assemble(t);
		if (!c.empty()) OK(dev->CreateVertexShader(reinterpret_cast<const DWORD*>(c.data()), &s));
		return s;
	}
	IDirect3DPixelShader9* ps(const char* t)
	{
		IDirect3DPixelShader9* s = nullptr;
		const auto c = assemble(t);
		if (!c.empty()) OK(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(c.data()), &s));
		return s;
	}

	uint32_t rnd(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16); }
	// kind: 0-3 different coloured noise, 4 a bumpy normal map, 5 a smooth light map, 6 noise with holes in its alpha.
	uint32_t texel(int kind, UINT x, UINT y, UINT size)
	{
		const UINT step = size / 32 ? size / 32 : 1;
		const uint32_t r = rnd((x / step) * 7919 + (y / step) * 104729 + kind * 15485863);
		if (kind == 4) return 0xff000000 | ((96 + (r & 63)) << 16) | ((96 + ((r >> 8) & 63)) << 8) | 240;
		if (kind == 5) { const UINT v = 90 + 160 * x / size; return 0xff000000 | (v << 16) | (v << 8) | v; }
		const uint32_t tint[] = { 0xffb060, 0x60ff90, 0x7090ff, 0xffffff, 0, 0, 0xc0ff40 };
		const uint32_t v = 40 + (r % 200), t = tint[kind];
		const uint32_t a = kind == 6 ? ((r >> 20) & 1) * 255 : 255;
		return (a << 24) | ((((t >> 16) & 255) * v / 255) << 16) | ((((t >> 8) & 255) * v / 255) << 8) | ((t & 255) * v / 255);
	}
	void fill(D3DLOCKED_RECT l, int kind, UINT level, UINT size)
	{
		const UINT n = size >> level;
		for (UINT y = 0; y < n; ++y)
			for (UINT x = 0; x < n; ++x)
			{
				// Each level averages the texels of level 0.
				uint32_t s[4] = {}, count = 0;
				const UINT f = 1u << level, st = f > 8 ? f / 8 : 1;
				for (UINT j = 0; j < f; j += st) for (UINT i = 0; i < f; i += st) { const uint32_t c = texel(kind, x * f + i, y * f + j, size); for (int k = 0; k < 4; ++k) s[k] += (c >> (k * 8)) & 255; ++count; }
				uint32_t c = 0;
				for (int k = 0; k < 4; ++k) c |= (s[k] / count) << (k * 8);
				reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(l.pBits) + y * l.Pitch)[x] = c;
			}
	}
	IDirect3DTexture9* texture(int kind, UINT size = 128, D3DPOOL pool = D3DPOOL_MANAGED)
	{
		IDirect3DTexture9* t = nullptr;
		OK(dev->CreateTexture(size, size, 0, 0, D3DFMT_A8R8G8B8, pool, &t, nullptr));
		for (UINT l = 0; t && l < t->GetLevelCount(); ++l) { D3DLOCKED_RECT r; OK(t->LockRect(l, &r, nullptr, 0)); fill(r, kind, l, size); t->UnlockRect(l); }
		return t;
	}

	struct Vertex { float x, y, z; float u, v; float u2, v2; D3DCOLOR color; };
	const D3DVERTEXELEMENT9 kElements[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 }, { 0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 },
		{ 0, 20, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 1 }, { 0, 28, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0 }, D3DDECL_END() };
	// A cell of the 4 x 4 grid the scene is laid out on, as two triangles over a 4 x 4 mesh (so that vertex colours vary).
	std::vector<Vertex> cell(int n, float z = 0.5f, D3DCOLOR (*color)(int, int) = nullptr)
	{
		std::vector<Vertex> v;
		const float x0 = -1.0f + 0.5f * (n % 4), y0 = 1.0f - 0.5f * (n / 4);
		for (int j = 0; j < 5; ++j) for (int i = 0; i < 5; ++i)
			v.push_back({ x0 + 0.48f * i / 4, y0 - 0.48f * j / 4, z, i / 4.0f, j / 4.0f, 0.3f + j / 8.0f, 0.1f - i / 8.0f, color ? color(i, j) : 0xffffffff });
		return v;
	}
	std::vector<uint16_t> cell_indices(int add = 0)
	{
		std::vector<uint16_t> x;
		for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i)
			for (const int k : { 0, 1, 5, 1, 6, 5 }) x.push_back(static_cast<uint16_t>(j * 5 + i + k + add));
		return x;
	}

	FILE* g_truth = nullptr;
	bool g_first_truth = true;
	int g_draw = 0;
	// The truth about the draw that follows: the sampler and coordinate its detail comes from ("-" when no single one
	// does), and whether vertex colour or vertex alpha matter.
	void truth(int frame, const char* name, int sampler, const char* coordinate, bool vertex_color, bool vertex_alpha)
	{
		if (frame == 0)
		{
			fprintf(g_truth, "%s{\"draw\": %d, \"name\": \"%s\", \"sampler\": %d, \"coordinate\": \"%s\", \"vertex_color\": %s, \"vertex_alpha\": %s}", g_first_truth ? "" : ",\n",
				g_draw, name, sampler, coordinate, vertex_color ? "true" : "false", vertex_alpha ? "true" : "false");
			g_first_truth = false;
		}
		++g_draw;
	}

	void save_back_buffer(const std::string& path)
	{
		IDirect3DSurface9 *bb = nullptr, *mem = nullptr;
		D3DSURFACE_DESC d;
		D3DLOCKED_RECT l;
		OK(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb));
		bb->GetDesc(&d);
		OK(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &mem, nullptr));
		OK(dev->GetRenderTargetData(bb, mem));
		OK(mem->LockRect(&l, nullptr, D3DLOCK_READONLY));
		if (FILE* f = fopen(path.c_str(), "wb"))
		{
			const uint32_t head[3] = { d.Width, d.Height, static_cast<uint32_t>(d.Format) };
			fwrite("FCIMAGE1", 1, 8, f);
			fwrite(head, 4, 3, f);
			for (UINT y = 0; y < d.Height; ++y) fwrite(static_cast<uint8_t*>(l.pBits) + y * l.Pitch, 4, d.Width, f);
			fclose(f);
		}
		else ++g_errors;
		mem->UnlockRect();
		mem->Release();
		bb->Release();
	}

	const char* kVs11 = "vs_1_1\ndcl_position v0\ndcl_texcoord0 v1\ndcl_texcoord1 v2\ndcl_color v3\nmov oPos, v0\nmov oT0.xy, v1\nmov oT1.xy, v2\nmov oD0, v3\n";
	const char* kVsScale = "vs_1_1\ndef c10, 3, 2.5, 0, 0\ndcl_position v0\ndcl_texcoord0 v1\ndcl_color v3\nmov oPos, v0\nmad oT0.xy, v1, c10.xyzw, c4\nmov oD0, v3\n";
	const char* kVs3 = "vs_3_0\ndcl_position v0\ndcl_texcoord0 v1\ndcl_texcoord1 v2\ndcl_color v3\ndcl_position o0\ndcl_texcoord0 o1.xy\ndcl_texcoord1 o2.xy\ndcl_color o3\nmov o0, v0\nmov o1.xy, v1\nmov o2.xy, v2\nmov o3, v3\n";
	const char* kVs3Packed = "vs_3_0\ndcl_position v0\ndcl_texcoord0 v1\ndcl_texcoord1 v2\ndcl_position o0\ndcl_texcoord2 o1\nmov o0, v0\nmov o1.xy, v2\nmov o1.zw, v1.xyxy\n";
	const char* kVsInstance = "vs_3_0\ndcl_position v0\ndcl_texcoord0 v1\ndcl_texcoord3 v4\ndcl_position o0\ndcl_texcoord0 o1.xy\nadd r0, v0, v4\nmov r0.w, v0.w\nmov o0, r0\nmov o1.xy, v1\n";
	const char* kPs11 = "ps_1_1\ntex t0\nmul r0, t0, v0\n";
	const char* kPsLit = "ps_2_0\ndef c0, 2, -1, 0.3, 0.7\ndcl t0.xy\ndcl_2d s0\ndcl_2d s1\ntexld r0, t0, s0\ntexld r1, t0, s1\nmad r0.xyz, r0, c0.x, c0.y\nnrm r2.xyz, r0\ndp3_sat r2.w, r2, c1\nmad r2.w, r2.w, c0.w, c0.z\nmul r1.xyz, r1, r2.w\nmov oC0, r1\n";
	const char* kPsPlain2 = "ps_2_0\ndcl t0.xy\ndcl_2d s0\ntexld r0, t0, s0\nmov oC0, r0\n";
	const char* kPsLightMap = "ps_3_0\ndcl_texcoord0 v0.xy\ndcl_texcoord1 v1.xy\ndcl_2d s0\ndcl_2d s1\ntexld r0, v0, s0\ntexld r1, v1, s1\nmul r0.xyz, r0, r1\nmov r0.w, r1.w\nmov oC0, r0\n";
	const char* kPsPacked = "ps_3_0\ndcl_texcoord2 v0\ndcl_2d s2\ntexld r0, v0.zwzw, s2\nmov oC0, r0\n";
	const char* kPsLayers = "ps_2_0\ndcl t0.xy\ndcl v0\ndcl_2d s0\ndcl_2d s1\ntexld r0, t0, s0\ntexld r1, t0, s1\nlrp r2, v0.x, r0, r1\nmov r2.w, v0.w\nmov oC0, r2\n";
	const char* kPsPlain3 = "ps_3_0\ndcl_texcoord0 v0.xy\ndcl_2d s0\ntexld r0, v0, s0\nmov oC0, r0\n";
	const char* kPsCube = "ps_2_0\ndef c0, 2, -1, 1, 0\ndcl t0.xy\ndcl_cube s0\nmad r0.xyz, t0.xyxw, c0.x, c0.y\nmov r0.w, c0.z\ntexld r0, r0, s0\nmov oC0, r0\n";
	const char* kPsVolume = "ps_2_0\ndef c0, 0.5, 1, 0, 0\ndcl t0.xy\ndcl_volume s0\nmov r0, c0.x\nmov r0.xy, t0\ntexld r0, r0, s0\nmov oC0, r0\n";

	D3DCOLOR fade(int i, int j) { return D3DCOLOR_ARGB(i * 63, 255, 255 - j * 40, 200); }
	D3DCOLOR weights(int i, int) { return D3DCOLOR_ARGB(255, i * 63, 0, 0); }
	D3DCOLOR tint(int i, int j) { return D3DCOLOR_ARGB(255, 80 + i * 40, 255 - j * 50, 120); }
}

namespace
{
	void ask_for_recording(int frames)
	{
		char exe[MAX_PATH];
		GetModuleFileNameA(nullptr, exe, MAX_PATH);
		std::string t = exe;
		t = t.substr(0, t.find_last_of('.')) + "_trace_record.trigger";
		if (FILE* f = fopen(t.c_str(), "w")) { fprintf(f, "%d", frames); fclose(f); }
	}
	// Draws one triangle a frame on a Direct3D 9Ex device, made by CreateDeviceEx or by CreateDevice of the Ex object, and
	// shows it with PresentEx. Both calls and PresentEx have vtable slots of their own.
	int draw_with_ex(bool create_device_ex)
	{
		const HWND window = make_window();
		D3DPRESENT_PARAMETERS pp{};
		pp.BackBufferWidth = 640; pp.BackBufferHeight = 480; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.Windowed = TRUE;
		pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = window; pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
		IDirect3D9Ex* d3d = nullptr;
		IDirect3DDevice9Ex* ex = nullptr;
		OK(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d));
		if (!d3d) return 1;
		const DWORD flags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
		if (create_device_ex) OK(d3d->CreateDeviceEx(0, D3DDEVTYPE_HAL, window, flags, &pp, nullptr, &ex));
		else
		{
			IDirect3DDevice9* plain = nullptr;
			OK(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, flags, &pp, &plain));
			if (plain) OK(plain->QueryInterface(IID_IDirect3DDevice9Ex, reinterpret_cast<void**>(&ex)));
		}
		if (!ex) return 1;
		struct { float x, y, z, w; D3DCOLOR color; } const triangle[3] = { { 100, 400, 0.5f, 1, 0xffff0000 }, { 320, 50, 0.5f, 1, 0xff00ff00 }, { 540, 400, 0.5f, 1, 0xff0000ff } };
		for (int frame = 0; frame < 24; ++frame)
		{
			if (frame == 5) ask_for_recording(1);
			OK(ex->BeginScene());
			OK(ex->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff202040, 1, 0));
			OK(ex->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
			OK(ex->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, sizeof triangle[0]));
			OK(ex->EndScene());
			OK(ex->PresentEx(nullptr, nullptr, nullptr, nullptr, 0));
		}
		printf("done, %d errors\n", g_errors);
		return g_errors ? 1 : 0;
	}
}

HWND make_window()
{
	WNDCLASSA wc{};
	wc.lpfnWndProc = DefWindowProcA;
	wc.lpszClassName = "framecap_testhost";
	RegisterClassA(&wc);
	return CreateWindowA(wc.lpszClassName, "test", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, nullptr, nullptr, nullptr, nullptr);
}

int main(int argc, char** argv)
{
	if (argc == 2 && !strcmp(argv[1], "--answers")) return ask_the_device();
	if (argc == 2 && !strcmp(argv[1], "--ex")) return draw_with_ex(true);
	if (argc == 2 && !strcmp(argv[1], "--ex-create-device")) return draw_with_ex(false);
	if (argc < 3) return 2;
	if (!strcmp(argv[1], "--assemble") && argc >= 4)
	{
		// Assembles 0.asm, 1.asm ... of a folder to .bin files, for the disassembler's test.
		for (int i = 0; i < atoi(argv[3]); ++i)
		{
			const std::string path = std::string(argv[2]) + "/" + std::to_string(i);
			std::string text;
			if (FILE* f = fopen((path + ".asm").c_str(), "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) text.append(b, n); fclose(f); }
			const auto code = assemble(text.c_str());
			if (code.empty()) continue;
			if (FILE* f = fopen((path + ".bin").c_str(), "wb")) { fwrite(code.data(), 1, code.size(), f); fclose(f); }
		}
		return g_errors ? 1 : 0;
	}
	const int frames = atoi(argv[1]);
	const std::string out = argv[2];
	int record = -1, count = 1;
	if (argc >= 6 && !strcmp(argv[3], "--record")) { record = atoi(argv[4]); count = atoi(argv[5]); }

	const HWND window = make_window();
	IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
	D3DPRESENT_PARAMETERS pp{};
	pp.BackBufferWidth = 640; pp.BackBufferHeight = 480; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8; pp.hDeviceWindow = window;
	pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
	OK(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE | D3DCREATE_MULTITHREADED, &pp, &dev));
	if (!dev) return 1;
	g_truth = fopen((out + "/draws.json").c_str(), "wb");
	if (!g_truth) return 1;
	fputs("[\n", g_truth);

	IDirect3DVertexDeclaration9 *decl = nullptr, *decl_instance = nullptr;
	OK(dev->CreateVertexDeclaration(kElements, &decl));
	const D3DVERTEXELEMENT9 inst[] = { kElements[0], kElements[1], { 1, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_TEXCOORD, 3 }, D3DDECL_END() };
	OK(dev->CreateVertexDeclaration(inst, &decl_instance));
	auto *vs11 = vs(kVs11), *vs_scale = vs(kVsScale), *vs3 = vs(kVs3), *vs3_packed = vs(kVs3Packed), *vs_inst = vs(kVsInstance);
	auto *ps11 = ps(kPs11), *ps_lit = ps(kPsLit), *ps_plain2 = ps(kPsPlain2), *ps_lightmap = ps(kPsLightMap), *ps_packed = ps(kPsPacked), *ps_layers = ps(kPsLayers),
		*ps_plain3 = ps(kPsPlain3), *ps_cube = ps(kPsCube), *ps_volume = ps(kPsVolume);
	IDirect3DTexture9* noise[4];
	for (int i = 0; i < 4; ++i) noise[i] = texture(i);
	// Its second level is never written, which the recorder must notice: a lock through the bridge gives random memory there.
	IDirect3DTexture9* half_written = nullptr;
	OK(dev->CreateTexture(32, 32, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &half_written, nullptr));
	{ D3DLOCKED_RECT l; OK(half_written->LockRect(0, &l, nullptr, 0)); fill(l, 1, 0, 32); half_written->UnlockRect(0); }
	auto *bumps = texture(4), *lightmap = texture(5), *holes = texture(6), *changing = texture(0, 64);
	// Filled by UpdateTexture: the recorder cannot read it, and must say so.
	IDirect3DTexture9 *source = texture(1, 64, D3DPOOL_SYSTEMMEM), *uploaded = nullptr;
	OK(dev->CreateTexture(64, 64, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &uploaded, nullptr));
	OK(dev->UpdateTexture(source, uploaded));
	IDirect3DCubeTexture9* cube = nullptr;
	OK(dev->CreateCubeTexture(32, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, nullptr));
	for (int f = 0; f < 6; ++f) for (UINT l = 0; l < cube->GetLevelCount(); ++l) { D3DLOCKED_RECT r; OK(cube->LockRect(D3DCUBEMAP_FACES(f), l, &r, nullptr, 0)); fill(r, f % 4, l, 32); cube->UnlockRect(D3DCUBEMAP_FACES(f), l); }
	IDirect3DVolumeTexture9* volume = nullptr;
	OK(dev->CreateVolumeTexture(32, 32, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &volume, nullptr));
	{
		D3DLOCKED_BOX b;
		OK(volume->LockBox(0, &b, nullptr, 0));
		for (int z = 0; z < 4; ++z) { D3DLOCKED_RECT r{ b.RowPitch, static_cast<uint8_t*>(b.pBits) + z * b.SlicePitch }; fill(r, z % 4, 0, 32); }
		volume->UnlockBox(0);
	}
	IDirect3DTexture9 *target = nullptr, *history = nullptr;
	OK(dev->CreateTexture(128, 128, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &target, nullptr));
	OK(dev->CreateTexture(128, 128, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &history, nullptr));
	IDirect3DSurface9 *target_s = nullptr, *history_s = nullptr, *bb = nullptr, *depth = nullptr;
	OK(target->GetSurfaceLevel(0, &target_s));
	OK(history->GetSurfaceLevel(0, &history_s));
	OK(dev->GetRenderTarget(0, &bb));
	OK(dev->GetDepthStencilSurface(&depth));
	OK(dev->ColorFill(history_s, nullptr, 0xff305070));

	// One static buffer with every indexed cell behind a run of unused vertices, drawn with a base vertex.
	IDirect3DVertexBuffer9 *all = nullptr, *dynamic = nullptr, *offsets = nullptr;
	IDirect3DIndexBuffer9* ib = nullptr;
	const UINT pad = 37;
	std::vector<Vertex> v(pad);
	std::vector<int> base;
	const auto add = [&](const std::vector<Vertex>& c) { base.push_back(static_cast<int>(v.size())); v.insert(v.end(), c.begin(), c.end()); };
	add(cell(0, 0.5f, tint)); add(cell(1)); add(cell(2)); add(cell(3)); add(cell(4)); add(cell(5, 0.5f, weights)); add(cell(6)); add(cell(7)); add(cell(8));
	add(cell(9)); add(cell(10)); add(cell(11)); add(cell(12)); add(cell(13)); add(cell(14));
	void* p;
	OK(dev->CreateVertexBuffer(static_cast<UINT>(v.size() * sizeof(Vertex)), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &all, nullptr));
	OK(all->Lock(0, 0, &p, 0)); memcpy(p, v.data(), v.size() * sizeof(Vertex)); all->Unlock();
	// The indices start at 5 rather than 0, which a wrong vertex range would show.
	const std::vector<uint16_t> idx = cell_indices(5);
	OK(dev->CreateIndexBuffer(static_cast<UINT>((idx.size() + 7) * 2), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr));
	OK(ib->Lock(0, 0, &p, 0)); memset(p, 0, 14); memcpy(static_cast<uint16_t*>(p) + 7, idx.data(), idx.size() * 2); ib->Unlock();
	OK(dev->CreateVertexBuffer(1024 * sizeof(Vertex), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &dynamic, nullptr));
	OK(dev->CreateVertexBuffer(3 * 12, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &offsets, nullptr));
	{ const float o[9] = { 0, 0, 0, 0.17f, -0.17f, -0.1f, 0.34f, -0.34f, -0.2f }; OK(offsets->Lock(0, 0, &p, 0)); memcpy(p, o, sizeof o); offsets->Unlock(); }

	IDirect3DStateBlock9* block = nullptr;
	OK(dev->BeginStateBlock());
	OK(dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE));
	OK(dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA));
	OK(dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA));
	OK(dev->EndStateBlock(&block));

	const auto indexed = [&](int n) { OK(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, base[n] - 5, 5, 25, 7, 32)); };
	for (int frame = 0; frame < frames; ++frame)
	{
		if (frame == record) ask_for_recording(count);
		const float time = frame * 0.013f;
		g_draw = 0;
		OK(dev->BeginScene());
		for (DWORD s = 0; s < 4; ++s)
		{
			dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
			dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP); dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
		}
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetVertexDeclaration(decl);
		dev->SetStreamSource(0, all, 0, sizeof(Vertex));
		dev->SetIndices(ib);
		const float scroll[4] = { time, 0.25f, 0, 0 }, sun[4] = { 0.5f, 0.3f, 0.81f, 0 };
		dev->SetVertexShaderConstantF(4, scroll, 1);
		dev->SetPixelShaderConstantF(1, sun, 1);

		// A render-to-texture pass, whose picture the main pass uses.
		OK(dev->SetRenderTarget(0, target_s));
		OK(dev->SetDepthStencilSurface(nullptr));
		OK(dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff102030, 1, 0));
		dev->SetVertexShader(vs_scale); dev->SetPixelShader(ps_plain2); dev->SetTexture(0, noise[2]);
		truth(frame, "into a texture, scrolled in the vertex shader", 0, "TEXCOORD0", false, false); indexed(5);

		OK(dev->SetRenderTarget(0, bb));
		OK(dev->SetDepthStencilSurface(depth));
		OK(dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xff404048, 1, 0));

		dev->SetVertexShader(vs11); dev->SetPixelShader(ps11); dev->SetTexture(0, noise[0]);
		truth(frame, "one texture times vertex colour, 1.1", 0, "input", true, false); indexed(0);

		dev->SetPixelShader(ps_lit); dev->SetTexture(0, bumps); dev->SetTexture(1, noise[1]);
		truth(frame, "normal map first, colour second", 1, "input", false, false); indexed(1);

		dev->SetVertexShader(vs_scale); dev->SetPixelShader(ps_plain2); dev->SetTexture(0, noise[3]);
		truth(frame, "coordinate scaled and scrolled in the vertex shader", 0, "TEXCOORD0", false, false); indexed(2);

		dev->SetVertexShader(vs3); dev->SetPixelShader(ps_lightmap); dev->SetTexture(0, lightmap); dev->SetTexture(1, noise[2]);
		truth(frame, "light map first, colour second with its own coordinate, 3.0", 1, "TEXCOORD1", false, false); indexed(3);

		dev->SetVertexShader(vs3_packed); dev->SetPixelShader(ps_packed); dev->SetTexture(2, noise[1]);
		truth(frame, "coordinate in zw of another set, 3.0", 2, "TEXCOORD2.zw", false, false); indexed(4);

		dev->SetVertexShader(vs11); dev->SetPixelShader(ps_layers); dev->SetTexture(0, noise[0]); dev->SetTexture(1, noise[1]);
		truth(frame, "two layers mixed by vertex colour", -1, "-", true, false); indexed(5);

		// Smoke: a dynamic buffer, faded by vertex alpha, blend state from a state block.
		dev->SetPixelShader(ps11); dev->SetTexture(0, noise[3]);
		{
			const auto c = cell(6, 0.4f, fade);
			std::vector<Vertex> t;
			for (const auto i : cell_indices()) t.push_back(c[i]);
			const bool restart = frame % 5 == 0;
			const UINT at = (frame % 5) * 96;
			OK(dynamic->Lock(at * sizeof(Vertex), 96 * sizeof(Vertex), &p, restart ? D3DLOCK_DISCARD : D3DLOCK_NOOVERWRITE));
			for (auto& x : t) x.u += time;
			memcpy(p, t.data(), 96 * sizeof(Vertex));
			dynamic->Unlock();
			dev->SetStreamSource(0, dynamic, 0, sizeof(Vertex));
			OK(block->Apply());
			truth(frame, "smoke faded by vertex alpha", 0, "input", true, true);
			OK(dev->DrawPrimitive(D3DPT_TRIANGLELIST, at, 32));
			// The same, without a buffer.
			const auto c2 = cell(7, 0.4f, fade);
			t.clear();
			for (const auto i : cell_indices()) t.push_back(c2[i]);
			truth(frame, "smoke from user memory", 0, "input", true, true);
			OK(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 32, t.data(), sizeof(Vertex)));
		}
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

		// Fixed function, 32-bit indices from user memory.
		{
			dev->SetVertexShader(nullptr); dev->SetPixelShader(nullptr);
			dev->SetTexture(0, noise[1]); dev->SetTexture(1, nullptr);
			dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX2);
			struct Fixed { float x, y, z, u, v, u2, v2; };
			std::vector<Fixed> f(9);
			for (const auto& c : cell(8)) f.push_back({ c.x, c.y, c.z, c.u, c.v, c.u2, c.v2 });
			std::vector<uint32_t> i32;
			for (const auto i : cell_indices(9)) i32.push_back(i);
			D3DMATRIX id{};
			id._11 = id._22 = id._33 = id._44 = 1;
			dev->SetTransform(D3DTS_WORLD, &id); dev->SetTransform(D3DTS_VIEW, &id); dev->SetTransform(D3DTS_PROJECTION, &id);
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE); dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR); dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffc0ff80);
			truth(frame, "fixed function", 0, "TEXCOORD0", false, false);
			OK(dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 34, 32, i32.data(), D3DFMT_INDEX32, f.data(), sizeof(Fixed)));
			dev->SetVertexDeclaration(decl);
			dev->SetStreamSource(0, all, 0, sizeof(Vertex));
			dev->SetIndices(ib);
		}

		// Leaves: cut out by the alpha test.
		dev->SetVertexShader(vs11); dev->SetPixelShader(ps11); dev->SetTexture(0, holes);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE); dev->SetRenderState(D3DRS_ALPHAREF, 128); dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
		truth(frame, "cut out by its alpha", 0, "input", false, false); indexed(9);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);

		// Three instances of a small mesh.
		dev->SetVertexShader(vs_inst); dev->SetPixelShader(ps_plain3); dev->SetTexture(0, noise[2]);
		dev->SetVertexDeclaration(decl_instance);
		dev->SetStreamSource(1, offsets, 0, 12);
		dev->SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | 3u); dev->SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1u);
		truth(frame, "three instances", 0, "input", false, false); indexed(10);
		dev->SetStreamSourceFreq(0, 1); dev->SetStreamSourceFreq(1, 1); dev->SetStreamSource(1, nullptr, 0, 0);
		dev->SetVertexDeclaration(decl);

		// The texture drawn above, this frame's picture so far, and last frame's: contents only the GPU has.
		dev->SetVertexShader(vs11); dev->SetPixelShader(ps_plain2); dev->SetTexture(0, target);
		truth(frame, "a render target as a texture", 0, "input", false, false); indexed(12);
		dev->SetTexture(0, history);
		truth(frame, "last frame's picture", 0, "input", false, false); indexed(13);
		const RECT part{ 0, 0, 320, 240 };
		OK(dev->StretchRect(bb, &part, history_s, nullptr, D3DTEXF_LINEAR));

		// One texture before and after the CPU changes it, half of it behind a scissor.
		dev->SetTexture(0, changing);
		const RECT sc{ 330, 360, 400, 470 };
		dev->SetScissorRect(&sc);
		dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
		truth(frame, "a texture before it changes, scissored", 0, "input", false, false); indexed(14);
		dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		D3DLOCKED_RECT l;
		OK(changing->LockRect(0, &l, nullptr, 0)); fill(l, frame % 4, 0, 64); changing->UnlockRect(0);
		dev->SetVertexShader(vs11);
		{
			std::vector<Vertex> t;
			const auto c = cell(15);
			for (const auto i : cell_indices()) t.push_back(c[i]);
			for (auto& x : t) x.x = 0.5f + (x.x - 0.5f) * 0.5f;
			truth(frame, "the texture after it changed", 0, "input", false, false);
			OK(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 32, t.data(), sizeof(Vertex)));
			for (auto& x : t) x.x += 0.24f;
			for (size_t i = 0; i < 48; ++i) t[i].z = 0.5f;
			dev->SetPixelShader(ps_cube); dev->SetTexture(0, cube);
			truth(frame, "a cube map", -1, "-", false, false);
			OK(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 16, t.data(), sizeof(Vertex)));
			dev->SetPixelShader(ps_volume); dev->SetTexture(0, volume);
			truth(frame, "a volume texture", -1, "-", false, false);
			OK(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 16, t.data() + 48, sizeof(Vertex)));
		}
		// Contents the recorder cannot read. The tools must report this one, not show something made up.
		dev->SetStreamSource(0, all, 0, sizeof(Vertex));   // DrawPrimitiveUP unset it
		dev->SetPixelShader(ps_plain2); dev->SetTexture(0, uploaded);
		truth(frame, "a texture the recorder cannot read", 0, "input", false, false); indexed(11);
		// After the unread one: hidden behind everything, covers nothing.
		{
			auto c = cell(0, 0.9f);
			std::vector<Vertex> t;
			for (const auto i : cell_indices()) t.push_back(c[i]);
			dev->SetTexture(0, half_written);
			truth(frame, "hidden", 0, "input", false, false);
			OK(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 32, t.data(), sizeof(Vertex)));
		}

		OK(dev->EndScene());
		save_back_buffer(out + "/frame" + std::to_string(frame) + ".fcimage");
		OK(dev->Present(nullptr, nullptr, nullptr, nullptr));
	}
	fputs("\n]\n", g_truth);
	fclose(g_truth);
	printf("%d frames, %d errors\n", frames, g_errors);
	fflush(stdout);
	TerminateProcess(GetCurrentProcess(), g_errors ? 1 : 0);
	return 0;
}
