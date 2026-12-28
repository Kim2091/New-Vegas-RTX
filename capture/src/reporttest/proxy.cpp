// Test program for the problem report: loads the real proxy (d3d9.dll) and passes for FalloutNV.exe. Its data stands at the addresses
// that src/trace/fnv_addresses.hpp has for the game, so it shows what the proxy reads there.
//   FalloutNV.exe quit | crash | menu
#include "../trace/fnv_addresses.hpp"
#include <windows.h>
#include <d3d9.h>
#include <cstdio>
#include <cstring>

namespace
{
	// Covers the game's data from below 0x01000000 to above 0x01200000. The image starts at 0x00400000 as the game's does.
	char g_game_data[0xE80000];

	template <typename T> void set(uintptr_t address, T value) { std::memcpy(reinterpret_cast<void*>(address), &value, sizeof value); }
	uintptr_t address(const void* p) { return reinterpret_cast<uintptr_t>(p); }

	void lay_out_the_game(bool in_the_world)
	{
		using namespace fnv::addr;
		static char engine[64], player[0x700], cell[0x100], world[0x100], data[0x700], plugins[2][0x200], ini[0x120], prefs[0x120];
		static const int32_t grid[] = { -18, 3 };
		set(kEngine.address, address(engine));
		char folder[MAX_PATH];
		GetModuleFileNameA(nullptr, folder, MAX_PATH);
		*(std::strrchr(folder, '\\') + 1) = 0;
		sprintf_s(ini + kSettingsFile, MAX_PATH, "%sDocuments\\Fallout.ini", folder);
		sprintf_s(prefs + kSettingsFile, MAX_PATH, "%sDocuments\\FalloutPrefs.ini", folder);
		set(kIniSettings.address, address(ini));
		set(kRendererSettings.address, address(prefs));
		if (!in_the_world) return;
		set(kPlayer.address, address(player));
		set(address(player) + kReferenceCell, address(cell));
		const float place[] = { -70000.0f, 2500.0f, 8400.0f };
		std::memcpy(player + kReferencePlace, place, sizeof place);
		set(address(cell) + kFormId, 0x0010A1B2u);
		set(address(cell) + kPlaceName, address("Goodsprings"));
		set(address(cell) + kCellGridPlace, address(grid));
		set(address(cell) + kCellWorldSpace, address(world));
		set(address(world) + kFormId, 0x000DA726u);
		set(address(world) + kPlaceName, address("Mojave Wasteland"));
		set(kDataHandler.address, address(data));
		set(address(data) + kPluginCount, 2u);
		set(address(data) + kPlugins, address(plugins[0]));
		set(address(data) + kPlugins + 4, address(plugins[1]));
		strcpy_s(plugins[0] + kPluginName, 32, "FalloutNV.esm");
		strcpy_s(plugins[1] + kPluginName, 32, "Some Mod.esp");
	}
}

int main(int count, char** words)
{
	const char* const how = count > 1 ? words[1] : "quit";
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
	if (address(g_game_data) > 0x01000000 || address(g_game_data) + sizeof g_game_data < 0x01210000) { printf("ERROR: the data is at %p\n", g_game_data); return 1; }
	lay_out_the_game(std::strcmp(how, "menu") != 0);

	const HWND window = CreateWindowA("static", "Fallout: New Vegas", WS_POPUP | WS_VISIBLE, 0, 0, 320, 240, nullptr, nullptr, nullptr, nullptr);
	IDirect3D9* const d3d = Direct3DCreate9(D3D_SDK_VERSION);
	D3DPRESENT_PARAMETERS pp {};
	pp.Windowed = TRUE;
	pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.hDeviceWindow = window;
	IDirect3DDevice9* device = nullptr;
	const HRESULT hr = d3d ? d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device) : E_FAIL;
	if (!device) { printf("ERROR: no device, %08lx\n", hr); return 1; }
	for (int i = 0; i < 100; ++i)
	{
		MSG m;
		while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
		device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000 + i, 1.0f, 0);
		device->Present(nullptr, nullptr, nullptr, nullptr);
		Sleep(70);
	}
	printf("frames shown\n");
	fflush(stdout);
	if (!std::strcmp(how, "crash")) *static_cast<volatile int*>(nullptr) = 1;
	// As the engine does on its way out.
	set(fnv::addr::kEngine.address, 0);
	return 0;
}
