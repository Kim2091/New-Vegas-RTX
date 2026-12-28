// framecap_replay: draws a frame recording again, on any d3d9.dll, without the game. See docs/frame-tools.md.
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include "measure.hpp"
#include "player.hpp"

using namespace framecap;

namespace
{
	const char* kUsage =
		"framecap_replay FILE [options]\n"
		"  --d3d9 DLL        the d3d9.dll to draw with (default: the one next to this exe, or the system's)\n"
		"  --out DIR         write the picture of every frame, and with --measure the numbers, to this folder\n"
		"  --loop N          play the recording N times (0: until the window is closed)\n"
		"  --skip LIST       leave draws out, for example 12,40-55 (numbers as framecap.py lists them)\n"
		"  --only LIST       draw nothing else\n"
		"  --stop N          end each frame after draw N, and take the picture of that draw's target\n"
		"  --targets         also write the last contents of every render target\n"
		"  --shaders DIR     use <blob number>.shader files from this folder in place of the recorded shaders\n"
		"  --remix-filters   filter textures as the Remix runtime does (8x anisotropic), not as the game asks\n"
		"  --measure         find out which textures and vertex colours each draw's picture comes from\n"
		"  --pixel X,Y       print every draw that changes this pixel of the target it draws to\n"
		"  --show            show the window (needed for some d3d9.dlls)\n";

	bool g_quit = false;
	LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM a, LPARAM b)
	{
		if (m == WM_CLOSE) { g_quit = true; return 0; }
		return DefWindowProcA(w, m, a, b);
	}

	struct List
	{
		std::vector<std::pair<uint32_t, uint32_t>> parts;
		void parse(const char* s)
		{
			while (*s)
			{
				char* e;
				const uint32_t a = strtoul(s, &e, 10);
				uint32_t b = a;
				if (*e == '-') b = strtoul(e + 1, &e, 10);
				if (e == s) throw std::runtime_error("cannot read the list of draws");
				parts.push_back({ a, b });
				s = *e == ',' ? e + 1 : e;
				if (*s && *e != ',') throw std::runtime_error("cannot read the list of draws");
			}
		}
		bool has(uint32_t v) const { for (const auto& p : parts) if (v >= p.first && v <= p.second) return true; return false; }
	};

	// An image file of our own: "FCIMAGE1", width, height, D3D format, then packed rows. framecap.py turns it into a PNG.
	bool save_surface(IDirect3DDevice9* dev, IDirect3DSurface9* s, const std::string& path)
	{
		D3DSURFACE_DESC d;
		uint32_t row, rows;
		if (FAILED(s->GetDesc(&d)) || !surface_layout(d.Format, d.Width, d.Height, row, rows)) return false;
		IDirect3DSurface9 *flat = nullptr, *mem = nullptr;
		if (d.MultiSampleType != D3DMULTISAMPLE_NONE)
		{
			if (FAILED(dev->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &flat, nullptr))) return false;
			dev->StretchRect(s, nullptr, flat, nullptr, D3DTEXF_NONE);
		}
		bool ok = false;
		D3DLOCKED_RECT l;
		if (SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &mem, nullptr)) &&
			SUCCEEDED(dev->GetRenderTargetData(flat ? flat : s, mem)) && SUCCEEDED(mem->LockRect(&l, nullptr, D3DLOCK_READONLY)))
		{
			if (FILE* f = fopen(path.c_str(), "wb"))
			{
				const uint32_t head[3] = { d.Width, d.Height, static_cast<uint32_t>(d.Format) };
				ok = fwrite("FCIMAGE1", 1, 8, f) == 8 && fwrite(head, 4, 3, f) == 3;
				for (uint32_t y = 0; y < rows; ++y) ok = fwrite(static_cast<uint8_t*>(l.pBits) + ptrdiff_t(y) * l.Pitch, 1, row, f) == row && ok;
				ok = fclose(f) == 0 && ok;
			}
			mem->UnlockRect();
		}
		if (mem) mem->Release();
		if (flat) flat->Release();
		return ok;
	}

	struct PixelWatch
	{
		int x = -1, y = -1;
		IDirect3DSurface9 *one_px = nullptr, *mem = nullptr;
		D3DFORMAT format = D3DFMT_UNKNOWN;
		std::string value(IDirect3DDevice9* dev, IDirect3DSurface9* s)
		{
			D3DSURFACE_DESC d;
			s->GetDesc(&d);
			uint32_t row, rows;
			if (x >= int(d.Width) || y >= int(d.Height) || !surface_layout(d.Format, 1, 1, row, rows)) return {};
			if (format != d.Format)
			{
				if (one_px) one_px->Release();
				if (mem) mem->Release();
				one_px = mem = nullptr;
				format = d.Format;
				dev->CreateRenderTarget(1, 1, format, D3DMULTISAMPLE_NONE, 0, FALSE, &one_px, nullptr);
				dev->CreateOffscreenPlainSurface(1, 1, format, D3DPOOL_SYSTEMMEM, &mem, nullptr);
			}
			const RECT r{ x, y, x + 1, y + 1 };
			D3DLOCKED_RECT l;
			if (!one_px || !mem || FAILED(dev->StretchRect(s, &r, one_px, nullptr, D3DTEXF_NONE)) || FAILED(dev->GetRenderTargetData(one_px, mem)) ||
				FAILED(mem->LockRect(&l, nullptr, D3DLOCK_READONLY))) return {};
			std::string v;
			char t[8];
			for (uint32_t i = 0; i < row; ++i) { snprintf(t, sizeof t, "%02x", static_cast<uint8_t*>(l.pBits)[i]); v += t; }
			mem->UnlockRect();
			return v;
		}
	};

	int run(int argc, char** argv)
	{
		std::string path, dll, out, shaders;
		List skip, only;
		uint32_t loops = 1, stop = 0xffffffffu;
		bool measure = false, targets = false, show = false, filters = false;
		PixelWatch pixel;
		for (int i = 1; i < argc; ++i)
		{
			const std::string a = argv[i];
			const auto next = [&]() -> const char* { if (++i >= argc) throw std::runtime_error(a + " needs a value"); return argv[i]; };
			if (a == "--d3d9") dll = next();
			else if (a == "--out") out = next();
			else if (a == "--loop") loops = strtoul(next(), nullptr, 10);
			else if (a == "--skip") skip.parse(next());
			else if (a == "--only") only.parse(next());
			else if (a == "--stop") stop = strtoul(next(), nullptr, 10);
			else if (a == "--targets") targets = true;
			else if (a == "--shaders") shaders = next();
			else if (a == "--remix-filters") filters = true;
			else if (a == "--measure") measure = true;
			else if (a == "--pixel") { if (sscanf(next(), "%d,%d", &pixel.x, &pixel.y) != 2) throw std::runtime_error("--pixel needs X,Y"); }
			else if (a == "--show") show = true;
			else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option " + a);
			else path = a;
		}
		if (path.empty()) { fputs(kUsage, stderr); return 2; }
		if (measure && out.empty()) throw std::runtime_error("--measure needs --out");

		CaptureFile file(path.c_str());
		printf("%s\n%zu draws, %zu frames, %u blobs\n", file.info.c_str(), file.draws.size(), file.presents.size(), file.blob_count());

		// The device: the size, format and multisampling of the recorded back buffer.
		D3DPRESENT_PARAMETERS pp{};
		pp.BackBufferWidth = 640; pp.BackBufferHeight = 480; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		for (const auto& [id, r] : file.resources)
			if (r.flags[0] & ResBackBuffer)
			{
				pp.BackBufferWidth = r.width[0]; pp.BackBufferHeight = r.height[0]; pp.BackBufferFormat = static_cast<D3DFORMAT>(r.format[0]);
				pp.MultiSampleType = static_cast<D3DMULTISAMPLE_TYPE>(r.ms_type[0]); pp.MultiSampleQuality = r.ms_quality[0];
			}
		pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
		pp.Windowed = TRUE;
		pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
		WNDCLASSA wc{};
		wc.lpfnWndProc = window_proc;
		wc.lpszClassName = "framecap_replay";
		wc.hInstance = GetModuleHandleA(nullptr);
		RegisterClassA(&wc);
		RECT wr{ 0, 0, static_cast<LONG>(pp.BackBufferWidth), static_cast<LONG>(pp.BackBufferHeight) };
		AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
		HWND window = CreateWindowA(wc.lpszClassName, "Frame replay", WS_OVERLAPPEDWINDOW | (show ? WS_VISIBLE : 0), 0, 0, wr.right - wr.left, wr.bottom - wr.top,
			nullptr, nullptr, wc.hInstance, nullptr);
		pp.hDeviceWindow = window;

		HMODULE lib = LoadLibraryA(dll.empty() ? "d3d9.dll" : dll.c_str());
		if (!lib) throw std::runtime_error("cannot load the d3d9.dll");
		// A proxy next to this program is loaded instead of the system's, and can change the picture.
		char used[MAX_PATH] = {};
		GetModuleFileNameA(lib, used, MAX_PATH);
		printf("drawing on %s\n", used);
		auto create = reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(lib, "Direct3DCreate9"));
		IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
		if (!d3d) throw std::runtime_error("Direct3DCreate9 failed");
		IDirect3DDevice9* dev = nullptr;
		const HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED | D3DCREATE_FPU_PRESERVE, &pp, &dev);
		if (FAILED(hr)) { char b[64]; snprintf(b, sizeof b, "CreateDevice failed (%08lx)", hr); throw std::runtime_error(b); }

		Player player(file, dev);
		player.shader_dir = shaders;
		player.remix_filters = filters;
		player.back_width = pp.BackBufferWidth;
		player.back_height = pp.BackBufferHeight;
		Measure probe(player);
		FILE* numbers = nullptr;
		if (measure)
		{
			numbers = fopen((out + "/measure.jsonl").c_str(), "wb");
			if (!numbers) throw std::runtime_error("cannot write to " + out);
		}
		// Which draw last wrote each pixel of each target, without counting blended ones: what the eye sees there.
		std::map<uint64_t, std::vector<uint32_t>> owners;
		std::map<uint64_t, std::pair<uint32_t, uint32_t>> owner_size;
		std::map<uint64_t, uint32_t> owner_frame;
		std::vector<bool> any_draw(file.draws.size(), false);

		for (uint32_t loop = 0; !g_quit && (loops == 0 || loop < loops); ++loop)
		{
			player.begin_pass();
			dev->BeginScene();
			std::set<uint32_t> depth_ready, drawn_to;
			bool stopped = false;
			IDirect3DSurface9* stop_target = nullptr;
			for (const auto& e : file.events)
			{
				MSG m;
				switch (e.tag)
				{
				case TagContent: player.content(file.contents[e.index]); break;
				case TagClear:
					if (stopped) break;
					if (file.clears[e.index].flags[0] & D3DCLEAR_ZBUFFER) depth_ready.insert(file.clears[e.index].ds[0]);
					player.clear(file.clears[e.index]);
					drawn_to.insert(file.clears[e.index].rt[0]);
					break;
				case TagStretch: if (!stopped) player.stretch(file.stretches[e.index]); drawn_to.insert(file.stretches[e.index].dst[0]); break;
				case TagColorFill: if (!stopped) player.fill(file.fills[e.index]); break;
				case TagDraw:
				{
					const Draw& d = file.draws[e.index];
					if (stopped || skip.has(e.index) || (!only.parts.empty() && !only.has(e.index))) break;
					player.set_state(d);
					drawn_to.insert(d.rt[0]);
					if (d.ds[0] && depth_ready.insert(d.ds[0]).second) player.problem("a depth buffer was used before it was cleared: its old contents are not in the recording");
					if (measure)
					{
						const std::string r = probe.run(d);
						if (!r.empty())
						{
							const std::vector<uint8_t> state = file.blob(d.render_states[0]);
							const auto* rs = reinterpret_cast<const DWORD*>(state.data());
							const bool blended = rs[D3DRS_ALPHABLENDENABLE] == TRUE, colour = (rs[D3DRS_COLORWRITEENABLE] & 7) != 0;
							fprintf(numbers, "{\"draw\": %u, %s, \"blended\": %s}\n", e.index, r.c_str(), blended ? "true" : "false");
							const uint64_t key = (uint64_t(d.rt[0]) << 32) | d.rt_sub[0];
							auto& o = owners[key];
							// The map is of the last frame that draws into the target: it starts empty in each.
							if (o.empty() || owner_frame[key] != d.frame[0]) { o.assign(probe.covered.size(), 0xffffffffu); owner_size[key] = { probe.width, probe.height }; owner_frame[key] = d.frame[0]; }
							if (!blended && colour && probe.covered_count)
								for (size_t i = 0; i < o.size(); ++i) if (probe.covered[i]) o[i] = e.index;
						}
						if (e.index % 50 == 0) { printf("measured draw %u of %zu\n", e.index, file.draws.size()); fflush(stdout); }
					}
					std::string before;
					IDirect3DSurface9* target = nullptr;
					if (pixel.x >= 0) { target = player.surface(d.rt[0], d.rt_sub[0]); if (target) before = pixel.value(dev, target); }
					player.draw(d);
					if (target)
					{
						const std::string after = pixel.value(dev, target);
						if (after != before) printf("pixel: draw %u target %u: %s -> %s\n", e.index, d.rt[0], before.c_str(), after.c_str());
						target->Release();
					}
					if (e.index == stop) { stopped = true; stop_target = player.surface(d.rt[0], d.rt_sub[0]); }
					break;
				}
				case TagPresent:
				{
					const Present& p = file.presents[e.index];
					dev->EndScene();
					if (!drawn_to.count(p.resource[0])) player.problem("a frame shows a picture that nothing in the recording drew");
					drawn_to.clear();
					if (!out.empty() && (loops != 0 && loop + 1 == loops))
					{
						IDirect3DSurface9* bb = stop_target;
						if (!bb) dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
						const std::string name = out + "/frame" + std::to_string(p.frame[0]) + ".fcimage";
						if (!bb || !save_surface(dev, bb, name)) player.problem("a frame's picture could not be written");
						if (bb) bb->Release();
						stop_target = nullptr;
						if (targets)
							for (const auto& [id, r] : file.resources)
								if ((r.usage[0] & D3DUSAGE_RENDERTARGET) && !(r.flags[0] & ResBackBuffer))
								{
									IDirect3DSurface9* s = player.surface(id, 0);
									if (s) { save_surface(dev, s, out + "/frame" + std::to_string(p.frame[0]) + "_target" + std::to_string(id) + ".fcimage"); s->Release(); }
								}
					}
					player.check(dev->Present(nullptr, nullptr, nullptr, nullptr), "Present");
					while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
					dev->BeginScene();
					break;
				}
				default: break;
				}
			}
			dev->EndScene();
		}
		if (numbers && fclose(numbers) != 0) throw std::runtime_error("cannot write the measurements");
		for (const auto& [key, o] : owners)
		{
			const std::string name = out + "/owners_target" + std::to_string(key >> 32) + (key & 0xffffffff ? "_" + std::to_string(key & 0xffffffff) : "") + ".fcowner";
			if (FILE* f = fopen(name.c_str(), "wb"))
			{
				const uint32_t head[2] = { owner_size[key].first, owner_size[key].second };
				fwrite("FCOWNER1", 1, 8, f);
				fwrite(head, 4, 2, f);
				fwrite(o.data(), 4, o.size(), f);
				fclose(f);
			}
		}
		for (const auto& [text, n] : player.problems) printf("%s: %u times\n", text.c_str(), n);
		printf("done\n");
		fflush(stdout);
		return 0;
	}
}

int main(int argc, char** argv)
{
	int rc = 1;
	try { rc = run(argc, argv); }
	catch (const std::exception& e) { fprintf(stderr, "framecap_replay: %s\n", e.what()); }
	fflush(stdout);
	fflush(stderr);
	// Leaves without unloading the d3d9.dll, some of which hang there.
	TerminateProcess(GetCurrentProcess(), static_cast<UINT>(rc));
	return rc;
}
