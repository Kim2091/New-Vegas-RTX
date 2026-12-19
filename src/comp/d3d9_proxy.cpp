#include "std_include.hpp"
#include "d3d9_proxy.hpp"
#include "shared/common/config.hpp"
#include "shared/globals.hpp"

namespace d3d9_proxy
{
	static HMODULE chain_module_ = nullptr;
	static std::vector<HMODULE> loaded_dlls_;

	static PFN_Direct3DCreate9      pDirect3DCreate9 = nullptr;
	static PFN_Direct3DCreate9Ex    pDirect3DCreate9Ex = nullptr;
	static PFN_D3DPERF_BeginEvent   pD3DPERF_BeginEvent = nullptr;
	static PFN_D3DPERF_EndEvent     pD3DPERF_EndEvent = nullptr;
	static PFN_D3DPERF_SetMarker    pD3DPERF_SetMarker = nullptr;
	static PFN_D3DPERF_SetRegion    pD3DPERF_SetRegion = nullptr;
	static PFN_D3DPERF_QueryRepeatFrame pD3DPERF_QueryRepeatFrame = nullptr;
	static PFN_D3DPERF_SetOptions   pD3DPERF_SetOptions = nullptr;
	static PFN_D3DPERF_GetStatus    pD3DPERF_GetStatus = nullptr;
	static FARPROC pDirect3DShaderValidatorCreate9 = nullptr;
	static FARPROC pDebugSetLevel = nullptr;
	static FARPROC pDebugSetMute = nullptr;

	static void resolve_procs(HMODULE mod)
	{
		pDirect3DCreate9                = (PFN_Direct3DCreate9)GetProcAddress(mod, "Direct3DCreate9");
		pDirect3DCreate9Ex              = (PFN_Direct3DCreate9Ex)GetProcAddress(mod, "Direct3DCreate9Ex");
		pD3DPERF_BeginEvent             = (PFN_D3DPERF_BeginEvent)GetProcAddress(mod, "D3DPERF_BeginEvent");
		pD3DPERF_EndEvent               = (PFN_D3DPERF_EndEvent)GetProcAddress(mod, "D3DPERF_EndEvent");
		pD3DPERF_SetMarker              = (PFN_D3DPERF_SetMarker)GetProcAddress(mod, "D3DPERF_SetMarker");
		pD3DPERF_SetRegion              = (PFN_D3DPERF_SetRegion)GetProcAddress(mod, "D3DPERF_SetRegion");
		pD3DPERF_QueryRepeatFrame       = (PFN_D3DPERF_QueryRepeatFrame)GetProcAddress(mod, "D3DPERF_QueryRepeatFrame");
		pD3DPERF_SetOptions             = (PFN_D3DPERF_SetOptions)GetProcAddress(mod, "D3DPERF_SetOptions");
		pD3DPERF_GetStatus              = (PFN_D3DPERF_GetStatus)GetProcAddress(mod, "D3DPERF_GetStatus");
		pDirect3DShaderValidatorCreate9 = GetProcAddress(mod, "Direct3DShaderValidatorCreate9");
		pDebugSetLevel                  = GetProcAddress(mod, "DebugSetLevel");
		pDebugSetMute                   = GetProcAddress(mod, "DebugSetMute");
	}

	static void load_dll_list(const std::string& list, const char* tag)
	{
		if (list.empty()) return;

		std::stringstream ss(list);
		std::string entry;
		while (std::getline(ss, entry, ';'))
		{
			auto start = entry.find_first_not_of(" \t");
			if (start == std::string::npos) continue;
			auto end = entry.find_last_not_of(" \t");
			entry = entry.substr(start, end - start + 1);
			if (entry.empty()) continue;

			HMODULE mod = LoadLibraryA(entry.c_str());
			if (mod)
			{
				loaded_dlls_.push_back(mod);
				shared::common::log("Chain", std::format("[{}] Loaded: {}", tag, entry));
			}
			else
			{
				shared::common::log("Chain",
					std::format("[{}] Failed to load: {} (error 0x{:X})", tag, entry, GetLastError()),
					shared::common::LOG_TYPE::LOG_TYPE_WARN);
			}
		}
	}

	static bool passthrough_ = false;

	bool init_system()
	{
		passthrough_ = true;
		char sys_path[MAX_PATH];
		GetSystemDirectoryA(sys_path, MAX_PATH);
		strcat_s(sys_path, "\\d3d9.dll");
		chain_module_ = LoadLibraryA(sys_path);
		if (!chain_module_) return false;
		resolve_procs(chain_module_);
		return pDirect3DCreate9 != nullptr;
	}

	bool passthrough() { return passthrough_; }

	// The bridge client starts the renderer from .trex\NvRemixBridge.exe, or trex\ (Mod Organizer 2's Root Builder
	// skips names that start with a dot). Returns the one it starts, empty when neither is in the game folder.
	static std::string renderer_path()
	{
		for (const char* dir : { "\\.trex\\", "\\trex\\" })
		{
			const std::string path = shared::globals::root_path + dir + "NvRemixBridge.exe";
			if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) return path;
		}
		return {};
	}

	// The version the bridge built into a client or server binary, empty when it can't be read.
	static std::string bridge_version(const std::string& path)
	{
		static constexpr std::string_view kMarker = "remix-main+";
		static constexpr size_t kHashLength = 8;
		std::ifstream file(path, std::ios::binary);
		if (!file) return {};
		const std::string data(std::istreambuf_iterator<char>(file), {});
		const size_t at = data.find(kMarker);
		if (at == std::string::npos || at + kMarker.size() + kHashLength > data.size()) return {};
		return data.substr(at, kMarker.size() + kHashLength);
	}

	// Tells the player in a message box, from its own thread so the game keeps loading.
	static DWORD WINAPI renderer_missing_box(LPVOID)
	{
		MessageBoxW(nullptr,
			L"New Vegas RTX cannot find its renderer: the .trex folder with NvRemixBridge.exe is missing from the game "
			L"folder.\n\nThe game starts without RTX. Reinstall the mod, and make sure the .trex folder (trex in the "
			L"Mod Organizer 2 download) is extracted too. If NvRemixBridge.exe keeps disappearing, your antivirus is "
			L"removing it: check its quarantine.",
			L"New Vegas RTX", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
		return 0;
	}

	// Takes ownership of the heap-allocated text it is given.
	static DWORD WINAPI renderer_mismatch_box(LPVOID param)
	{
		const std::unique_ptr<std::wstring> text(static_cast<std::wstring*>(param));
		MessageBoxW(nullptr, text->c_str(), L"New Vegas RTX", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
		return 0;
	}

	// A path or version from the ANSI code page, as UTF-16.
	static std::wstring to_wide(const std::string& s)
	{
		if (s.empty()) return {};
		const int len = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
		std::wstring w(len > 0 ? len : 0, L'\0');
		if (len > 0) MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
		return w;
	}

	// Names both files with their versions and the folder to delete. When the game folder holds both .trex and
	// trex, the renderer starts from .trex, a leftover from a manual install next to the Mod Organizer 2 copy in trex.
	static void show_renderer_mismatch(const std::string& client, const std::string& client_version,
		const std::string& server, const std::string& server_version)
	{
		const std::string server_dir = server.substr(0, server.find_last_of('\\'));
		const std::string mo2_dir = shared::globals::root_path + "\\trex";
		const DWORD mo2_attributes = GetFileAttributesA(mo2_dir.c_str());
		const bool both = server_dir.ends_with("\\.trex") && mo2_attributes != INVALID_FILE_ATTRIBUTES &&
			(mo2_attributes & FILE_ATTRIBUTE_DIRECTORY);

		std::wstring text = std::format(
			L"New Vegas RTX found renderer files from two different versions, so the game starts without RTX.\n\n"
			L"Bridge client:\n{}\nVersion: {}\n\nBridge server:\n{}\nVersion: {}\n\n",
			to_wide(client), to_wide(client_version), to_wide(server), to_wide(server_version));
		if (both)
			text += std::format(
				L"The game folder has both a .trex folder and a trex folder. The trex folder comes from Mod Organizer 2. "
				L"The .trex folder is an old leftover from a manual install, and the game uses it instead of trex.\n\n"
				L"To fix this, delete this folder:\n{}\n\nThen start the game again.", to_wide(server_dir));
		else
			text += std::format(
				L"To fix this, delete this folder:\n{}\n\nThen install the mod again, so that all its files come from "
				L"the same version. With Mod Organizer 2, also turn off any older version of the mod.", to_wide(server_dir));

		auto* param = new std::wstring(std::move(text));
		if (const auto t = CreateThread(nullptr, 0, renderer_mismatch_box, param, 0, nullptr); t)
			CloseHandle(t);
		else
			delete param;
	}

	bool init()
	{
		auto& cfg = shared::common::config::get();
		const bool use_remix = cfg.remix.enabled && !cfg.remix.dll_name.empty();
		const std::string renderer = use_remix ? renderer_path() : std::string{};
		// The bridge server refuses to run with a client from another commit, and the game closes with it.
		const std::string client = shared::globals::root_path + "\\" + cfg.remix.dll_name;
		const std::string client_version = !renderer.empty() ? bridge_version(client) : std::string{};
		const std::string server_version = !client_version.empty() ? bridge_version(renderer) : std::string{};

		// The Remix bridge first ([Remix] DLLName, default d3d9_remix.dll).
		if (use_remix && renderer.empty())
		{
			shared::common::log("Proxy", "The renderer is missing: no .trex\\NvRemixBridge.exe or trex\\NvRemixBridge.exe in the "
				"game folder. The game starts with the system d3d9, without RTX.", shared::common::LOG_TYPE::LOG_TYPE_ERROR);
			if (const auto t = CreateThread(nullptr, 0, renderer_missing_box, nullptr, 0, nullptr); t) CloseHandle(t);
		}
		else if (!server_version.empty() && server_version != client_version)
		{
			shared::common::log("Proxy", std::format("The renderer files are from different versions: {} is {}, {} is {}. The game "
				"starts with the system d3d9, without RTX.", client, client_version, renderer, server_version),
				shared::common::LOG_TYPE::LOG_TYPE_ERROR);
			show_renderer_mismatch(client, client_version, renderer, server_version);
		}
		else if (use_remix)
		{
			chain_module_ = LoadLibraryA(cfg.remix.dll_name.c_str());
			if (chain_module_)
			{
				resolve_procs(chain_module_);
				shared::common::log("Proxy", std::format("Loaded Remix bridge: {}", cfg.remix.dll_name));
			}
			else
			{
				shared::common::log("Proxy",
					std::format("Remix enabled but could not load '{}' (error 0x{:X}). Falling back to system d3d9.",
						cfg.remix.dll_name, GetLastError()),
					shared::common::LOG_TYPE::LOG_TYPE_WARN);
			}
		}

		if (!pDirect3DCreate9)
		{
			char sys_path[MAX_PATH];
			GetSystemDirectoryA(sys_path, MAX_PATH);
			strcat_s(sys_path, "\\d3d9.dll");

			chain_module_ = LoadLibraryA(sys_path);
			if (chain_module_)
			{
				resolve_procs(chain_module_);
				shared::common::log("Proxy", std::format("Loaded system d3d9: {}", sys_path));
			}
		}

		if (!pDirect3DCreate9)
		{
			shared::common::log("Proxy", "FATAL: Could not load any d3d9 implementation",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return false;
		}

		shared::globals::d3d9_chain_module = chain_module_;

		return true;
	}

	void load_preload_dlls()
	{
		load_dll_list(shared::common::config::get().chain.preload, "Pre");
	}

	void load_postload_dlls()
	{
		load_dll_list(shared::common::config::get().chain.postload, "Post");
	}

	PFN_Direct3DCreate9      get_Direct3DCreate9()      { return pDirect3DCreate9; }
	PFN_Direct3DCreate9Ex    get_Direct3DCreate9Ex()    { return pDirect3DCreate9Ex; }
	PFN_D3DPERF_BeginEvent   get_D3DPERF_BeginEvent()   { return pD3DPERF_BeginEvent; }
	PFN_D3DPERF_EndEvent     get_D3DPERF_EndEvent()     { return pD3DPERF_EndEvent; }
	PFN_D3DPERF_SetMarker    get_D3DPERF_SetMarker()    { return pD3DPERF_SetMarker; }
	PFN_D3DPERF_SetRegion    get_D3DPERF_SetRegion()    { return pD3DPERF_SetRegion; }
	PFN_D3DPERF_QueryRepeatFrame get_D3DPERF_QueryRepeatFrame() { return pD3DPERF_QueryRepeatFrame; }
	PFN_D3DPERF_SetOptions   get_D3DPERF_SetOptions()   { return pD3DPERF_SetOptions; }
	PFN_D3DPERF_GetStatus    get_D3DPERF_GetStatus()    { return pD3DPERF_GetStatus; }
	FARPROC get_Direct3DShaderValidatorCreate9()         { return pDirect3DShaderValidatorCreate9; }
	FARPROC get_DebugSetLevel()                          { return pDebugSetLevel; }
	FARPROC get_DebugSetMute()                           { return pDebugSetMute; }
}

// d3d9.dll exports. Direct3DCreate9 and Direct3DCreate9Ex are defined in
// d3d9ex.cpp; everything else forwards to the real d3d9 chain.

extern "C"
{
	int WINAPI D3DPERF_BeginEvent(D3DCOLOR col, LPCWSTR wszName)
	{
		auto fn = d3d9_proxy::get_D3DPERF_BeginEvent();
		return fn ? fn(col, wszName) : 0;
	}

	int WINAPI D3DPERF_EndEvent()
	{
		auto fn = d3d9_proxy::get_D3DPERF_EndEvent();
		return fn ? fn() : 0;
	}

	void WINAPI D3DPERF_SetMarker(D3DCOLOR col, LPCWSTR wszName)
	{
		auto fn = d3d9_proxy::get_D3DPERF_SetMarker();
		if (fn) fn(col, wszName);
	}

	void WINAPI D3DPERF_SetRegion(D3DCOLOR col, LPCWSTR wszName)
	{
		auto fn = d3d9_proxy::get_D3DPERF_SetRegion();
		if (fn) fn(col, wszName);
	}

	BOOL WINAPI D3DPERF_QueryRepeatFrame()
	{
		auto fn = d3d9_proxy::get_D3DPERF_QueryRepeatFrame();
		return fn ? fn() : FALSE;
	}

	void WINAPI D3DPERF_SetOptions(DWORD dwOptions)
	{
		auto fn = d3d9_proxy::get_D3DPERF_SetOptions();
		if (fn) fn(dwOptions);
	}

	DWORD WINAPI D3DPERF_GetStatus()
	{
		auto fn = d3d9_proxy::get_D3DPERF_GetStatus();
		return fn ? fn() : 0;
	}

	// Undocumented; some games import it.
	void* WINAPI Direct3DShaderValidatorCreate9()
	{
		auto fn = (void* (WINAPI*)())d3d9_proxy::get_Direct3DShaderValidatorCreate9();
		return fn ? fn() : nullptr;
	}

	// Exported as DebugSetLevel and DebugSetMute (d3d9.def). Under their own names
	// the export can bind to d3d9.lib's import of the same name, which on Windows
	// resolves back to this DLL: the jump then loops forever on the caller's thread.
	void WINAPI FnvRemix_DebugSetLevel(DWORD level)
	{
		auto fn = (void (WINAPI*)(DWORD))d3d9_proxy::get_DebugSetLevel();
		if (fn) fn(level);
	}

	void WINAPI FnvRemix_DebugSetMute()
	{
		auto fn = (void (WINAPI*)())d3d9_proxy::get_DebugSetMute();
		if (fn) fn();
	}
}
