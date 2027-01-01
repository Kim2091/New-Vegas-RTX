// What goes into the zip besides the crash itself.
#include "reporter.hpp"
#include <algorithm>
#include <dxgi.h>
#include <shlobj.h>

using reporter::format;

namespace
{
	constexpr uint64_t kSecond = 10000000;
	constexpr uint32_t kHead = 4u << 20, kTail = 28u << 20;  // of a longer log only its beginning and its end

	std::wstring lower(std::wstring text)
	{
		CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
		return text;
	}

	void add_file(std::vector<reporter::Entry>& zip, std::string name, const std::wstring& path, uint64_t time)
	{
		// The same name can come from two folders.
		while (std::any_of(zip.begin(), zip.end(), [&](const auto& e) { return _stricmp(e.name.c_str(), name.c_str()) == 0; })) name.insert(name.rfind('/') + 1, "other-");
		zip.push_back({ std::move(name), reporter::whole_file(path), time });
	}

	// The files of a folder that match and were written since the game started.
	void add_session_files(std::vector<reporter::Entry>& zip, const reporter::Game& game, const std::wstring& folder, const wchar_t* pattern, const char* where)
	{
		WIN32_FIND_DATAW found;
		const HANDLE search = FindFirstFileW((folder + pattern).c_str(), &found);
		if (search == INVALID_HANDLE_VALUE) return;
		do
		{
			const uint64_t written = report::number(found.ftLastWriteTime);
			// Some file systems keep the time in steps of two seconds.
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && written + 2 * kSecond >= game.created)
				add_file(zip, where + reporter::utf8(found.cFileName), folder + found.cFileName, written);
		} while (FindNextFileW(search, &found));
		FindClose(search);
	}

	std::string version_of(const std::wstring& path)
	{
		// Loaded from the system's folder by hand: mods put a version.dll of their own beside the game to get loaded.
		static const HMODULE m = LoadLibraryExW(L"version.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		static const auto size_of = reinterpret_cast<decltype(&GetFileVersionInfoSizeW)>(GetProcAddress(m, "GetFileVersionInfoSizeW"));
		static const auto get = reinterpret_cast<decltype(&GetFileVersionInfoW)>(GetProcAddress(m, "GetFileVersionInfoW"));
		static const auto query = reinterpret_cast<decltype(&VerQueryValueW)>(GetProcAddress(m, "VerQueryValueW"));
		if (!size_of || !get || !query) return "-";
		DWORD unused = 0;
		std::vector<char> data(size_of(path.c_str(), &unused));
		VS_FIXEDFILEINFO* v = nullptr;
		UINT size = 0;
		if (data.empty() || !get(path.c_str(), 0, static_cast<DWORD>(data.size()), data.data()) || !query(data.data(), L"\\", reinterpret_cast<void**>(&v), &size) || !v) return "-";
		return format("%u.%u.%u.%u", HIWORD(v->dwFileVersionMS), LOWORD(v->dwFileVersionMS), HIWORD(v->dwFileVersionLS), LOWORD(v->dwFileVersionLS));
	}

	// The package for Mod Organizer 2 has the renderer's folder without the dot.
	std::wstring renderer_folder(const reporter::Game& game)
	{
		return GetFileAttributesW((game.folder + L".trex").c_str()) == INVALID_FILE_ATTRIBUTES ? L"trex\\" : L".trex\\";
	}

	std::string graphics_cards()
	{
		std::string out;
		const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const auto create = dxgi ? reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
		IDXGIFactory1* factory = nullptr;
		if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return "Graphics card: unknown\n";
		IDXGIAdapter1* card = nullptr;
		for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &card)); ++i)
		{
			DXGI_ADAPTER_DESC1 d {};
			LARGE_INTEGER driver {};
			card->GetDesc1(&d);
			card->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver);
			card->Release();
			if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
			out += format("Graphics card: %s, %u MB, driver %u.%u.%u.%u", reporter::utf8(d.Description).c_str(), static_cast<unsigned>(d.DedicatedVideoMemory >> 20),
				HIWORD(driver.HighPart), LOWORD(driver.HighPart), HIWORD(driver.LowPart), LOWORD(driver.LowPart));
			// NVIDIA's own number is in the last five digits.
			if (const unsigned own = (HIWORD(driver.LowPart) % 10) * 10000 + LOWORD(driver.LowPart); d.VendorId == 0x10DE && own) out += format(" (%u.%02u)", own / 100, own % 100);
			out += "\n";
		}
		factory->Release();
		return out.empty() ? "Graphics card: none found\n" : out;
	}
}

std::string reporter::whole_file(const std::wstring& path)
{
	std::string out;
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE) return out;
	const auto read = [&](uint32_t size) {
		const size_t before = out.size();
		out.resize(before + size);
		DWORD n = 0;
		if (!ReadFile(file, out.data() + before, size, &n, nullptr)) n = 0;
		out.resize(before + n);
	};
	LARGE_INTEGER size {};
	GetFileSizeEx(file, &size);
	if (size.QuadPart <= kHead + kTail) read(size.LowPart);
	else
	{
		read(kHead);
		out += format("\r\n\r\n[... %lld bytes are left out here ...]\r\n\r\n", size.QuadPart - kHead - kTail);
		SetFilePointerEx(file, { .QuadPart = -static_cast<LONGLONG>(kTail) }, nullptr, FILE_END);
		read(kTail);
	}
	CloseHandle(file);
	return out;
}

void reporter::add_game_logs(std::vector<Entry>& zip, const Game& game)
{
	add_session_files(zip, game, game.folder, L"*.log", "");
	add_session_files(zip, game, game.folder + L"Data\\NVSE\\Plugins\\", L"*.log", "nvse-plugins/");
	// Crash Logger keeps a copy of every crash here.
	for (const wchar_t* pattern : { L"*.log", L"*.txt" }) add_session_files(zip, game, game.folder + L"Crash Logs\\", pattern, "crash-logs/");
}

void reporter::add_remix_logs(std::vector<Entry>& zip, const Game& game)
{
	// The reporter's own crash and hang files are here too.
	for (const wchar_t* pattern : { L"*.log", L"*.txt", L"*.dmp" }) add_session_files(zip, game, game.logs, pattern, "");
	add_session_files(zip, game, game.logs + L".sentry-native\\reports\\", L"*.dmp", "renderer-crash/");
}

void reporter::add_settings(std::vector<Entry>& zip, const Game& game)
{
	const auto add = [&zip](const std::wstring& path, const char* where) {
		WIN32_FILE_ATTRIBUTE_DATA a;
		if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) add_file(zip, where + utf8(path.substr(path.find_last_of(L'\\') + 1)), path, report::number(a.ftLastWriteTime)); };
	add(game.folder + L"VERSION.txt", "");
	for (const wchar_t* name : { L"rtx.conf", L"user.conf", L"dxvk.conf", L"Data\\NVSE\\Plugins\\nvtf.ini" }) add(game.folder + name, "config/");
	add(game.folder + renderer_folder(game) + L"bridge.conf", "config/");
	std::wstring ini_folder;
	for (const auto& path : game.session->settings_files)
	{
		wchar_t wide[MAX_PATH] = {};
		MultiByteToWideChar(CP_ACP, 0, const_cast<const char*>(path), -1, wide, MAX_PATH - 1);
		if (!wide[0]) continue;
		add(wide, "config/");
		ini_folder = wide;
		ini_folder.resize(ini_folder.find_last_of(L"\\/") + 1);
	}
	if (!ini_folder.empty()) add(ini_folder + L"FalloutCustom.ini", "config/");
}

void reporter::take_newer(std::vector<Entry>& zip, std::vector<Entry> newer)
{
	for (Entry& e : newer)
	{
		const auto old = std::find_if(zip.begin(), zip.end(), [&](const Entry& o) { return _stricmp(o.name.c_str(), e.name.c_str()) == 0; });
		if (old == zip.end()) zip.push_back(std::move(e));
		else if (!e.data.empty()) *old = std::move(e);
	}
}

std::string reporter::load_order(const Game& game)
{
	std::string plugins = utf8(const_cast<const char*>(game.session->plugins)), from = "as the game loaded them";
	wchar_t folder[MAX_PATH] = {};
	if (plugins.empty() && SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, folder)))
	{
		from = "from plugins.txt, since the game ended before it had loaded any";
		plugins = whole_file(std::wstring(folder) + L"\\FalloutNV\\plugins.txt");
	}
	std::string out = "[Plugins] " + from + "\n";
	unsigned number = 0;
	for (size_t at = 0, end; at < plugins.size(); at = end + 1)
	{
		end = (std::min)(plugins.find('\n', at), plugins.size());
		out += format("%02X ", number++) + plugins.substr(at, end - at) + "\n";
	}

	wchar_t windows[MAX_PATH] = {};
	GetWindowsDirectoryW(windows, MAX_PATH);
	const std::wstring system = lower(windows) + L"\\";
	std::string script, other;
	for (const Module& m : game.modules)
	{
		const std::wstring path = lower(m.path);
		if (path.rfind(system, 0) == 0) continue;
		const bool plugin = path.find(L"\\nvse\\plugins\\") != std::wstring::npos;
		(plugin ? script : other) += m.name + " | " + version_of(m.path) + " | " + utf8(m.path) + "\n";
	}
	return out + "\n[NVSE plugins] file | version | path\n" + script + "\n[DLLs] without those of Windows\n" + other;
}

std::string reporter::system_facts()
{
	std::string out;
	const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	OSVERSIONINFOW v { sizeof v };
	if (const auto version = reinterpret_cast<LONG(WINAPI*)(OSVERSIONINFOW*)>(GetProcAddress(ntdll, "RtlGetVersion"))) version(&v);
	out += format("Windows: %u, version %u.%u.%u", v.dwBuildNumber >= 22000 ? 11 : v.dwMajorVersion, v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
	if (const auto wine = reinterpret_cast<const char*(__cdecl*)()>(GetProcAddress(ntdll, "wine_get_version"))) out += format(" (Wine %s)", wine());
	return out + "\n" + graphics_cards();
}

std::string reporter::installed_files(const Game& game)
{
	std::string out;
	const std::wstring renderer = renderer_folder(game);
	for (const std::wstring& name : { std::wstring(L"d3d9.dll"), std::wstring(L"d3d9_remix.dll"), renderer + L"d3d9.dll", renderer + L"NvRemixBridge.exe", std::wstring(report::kReporter) })
	{
		WIN32_FILE_ATTRIBUTE_DATA a;
		out += "  " + utf8(name);
		if (!GetFileAttributesExW((game.folder + name).c_str(), GetFileExInfoStandard, &a)) out += ": missing\n";
		else out += format(": %u bytes, from ", a.nFileSizeLow) + local_time(report::number(a.ftLastWriteTime)) + "\n";
	}
	return out;
}
