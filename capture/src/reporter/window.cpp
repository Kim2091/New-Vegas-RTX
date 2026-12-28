// Shows the player where the report is.
#include "reporter.hpp"
#include <algorithm>
#include <commctrl.h>
#include <shellapi.h>

// Task dialogs need version 6 of the common controls.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
	// Mod Organizer 2 answers file calls of the game and of this program from its virtual file system (usvfs), so the path here is not
	// where the file really is. usvfs can print its tree of redirections: one node per line, "<a space per level><name> -> <real path>".
	std::string redirections(bool& active)
	{
		using Print = BOOL(WINAPI*)(char*, size_t*);
		const HMODULE m = GetModuleHandleW(L"usvfs_x86.dll");
		active = m != nullptr;
		if (!m) return {};
		auto print = reinterpret_cast<Print>(GetProcAddress(m, "usvfsCreateVFSDump"));
		if (!print) print = reinterpret_cast<Print>(GetProcAddress(m, "CreateVFSDump"));
		if (!print) return {};
		// The first call only asks for the size.
		size_t size = 0;
		print(nullptr, &size);
		if (!size) return {};
		std::string out(size += 65536, '\0');
		if (!print(out.data(), &size)) return {};
		out.resize(strnlen(out.data(), out.size()));
		return out;
	}

	std::string lower(std::string text)
	{
		for (char& c : text)
			if (c >= 'A' && c <= 'Z') c += 32;
		return text;
	}

	constexpr int kShowFile = 100, kCopyPath = 101;

	void show_file(const std::wstring& path)
	{
		ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
	}

	void copy_text(HWND owner, const std::wstring& text)
	{
		if (!OpenClipboard(owner)) return;
		EmptyClipboard();
		const size_t size = 2 * (text.size() + 1);
		if (const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size))
		{
			memcpy(GlobalLock(memory), text.c_str(), size);
			GlobalUnlock(memory);
			if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
		}
		CloseClipboard();
	}

	HRESULT CALLBACK on_dialog(HWND window, UINT message, WPARAM button, LPARAM, LONG_PTR data)
	{
		const auto& path = *reinterpret_cast<const std::wstring*>(data);
		if (message == TDN_CREATED) SetForegroundWindow(window);
		if (message != TDN_BUTTON_CLICKED || (button != kShowFile && button != kCopyPath)) return S_OK;
		if (button == kShowFile) show_file(path);
		else copy_text(window, path);
		return S_FALSE;  // the window stays open
	}
}

// `path` itself can be redirected, or the nearest folder above it.
std::wstring reporter::find_redirected(const std::string& tree, const std::wstring& path)
{
	const std::string wanted = lower(reporter::utf8(path));
	std::vector<std::string> nodes;
	std::string best;
	size_t best_length = 0;
	for (size_t at = 0, end; at < tree.size(); at = end + 1)
	{
		end = (std::min)(tree.find('\n', at), tree.size());
		std::string line = tree.substr(at, end - at);
		const size_t level = line.find_first_not_of(' '), arrow = line.find(" -> ");
		if (level == std::string::npos || arrow == std::string::npos || arrow < level) continue;
		nodes.resize(level);
		nodes.push_back(lower(line.substr(level, arrow - level)));
		std::string real = line.substr(arrow + 4);
		real.erase(real.find_last_not_of(" \r\t") + 1);
		std::string node;
		for (const auto& n : nodes)
			if (!n.empty()) node += (node.empty() ? "" : "\\") + n;
		// The tree's root can stand before the drive, so the drive decides where the node's own path starts.
		if (const size_t drive = node.find(wanted.substr(0, 2)); drive != std::string::npos) node.erase(0, drive);
		const bool holds = wanted == node || (wanted.compare(0, node.size(), node) == 0 && wanted[node.size()] == '\\');
		if (real.empty() || !holds || node.size() <= best_length) continue;
		best_length = node.size();
		best = real + reporter::utf8(path).substr(node.size());
	}
	std::wstring out(best.size(), L'\0');
	out.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, best.data(), static_cast<int>(best.size()), out.data(), static_cast<int>(out.size()))));
	return out;
}

std::wstring reporter::real_path(const std::wstring& path, bool& unknown)
{
	bool active = false;
	const std::string tree = redirections(active);
	unknown = active && tree.empty();
	const std::wstring real = find_redirected(tree, path);
	return real.empty() ? path : real;
}

void reporter::show_window(const wchar_t* heading, const std::wstring& path)
{
	bool unknown = false;
	const std::wstring shown = real_path(path, unknown);
	std::wstring text = L"A report about it is ready. If you ask for help, please send this file along:\n\n" + shown;
	if (unknown) text += L"\n\nYou started the game with Mod Organizer 2. If the file is not there, look in its Overwrite folder.";

	const HMODULE controls = LoadLibraryW(L"comctl32.dll");
	const auto dialog = reinterpret_cast<decltype(&TaskDialogIndirect)>(controls ? GetProcAddress(controls, "TaskDialogIndirect") : nullptr);
	if (dialog)
	{
		const TASKDIALOG_BUTTON buttons[] = { { kShowFile, L"Show File" }, { kCopyPath, L"Copy Path" } };
		TASKDIALOGCONFIG c {};
		c.cbSize = sizeof c;
		c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
		c.dwCommonButtons = TDCBF_CLOSE_BUTTON;
		c.pszWindowTitle = L"New Vegas RTX";
		c.pszMainIcon = TD_WARNING_ICON;
		c.pszMainInstruction = heading;
		c.pszContent = text.c_str();
		c.cButtons = static_cast<UINT>(std::size(buttons));
		c.pButtons = buttons;
		c.nDefaultButton = kShowFile;
		c.pfCallback = on_dialog;
		c.lpCallbackData = reinterpret_cast<LONG_PTR>(&shown);
		if (SUCCEEDED(dialog(&c, nullptr, nullptr, nullptr))) return;
	}
	text = heading + (L"\n\n" + text) + L"\n\nShow the file in Explorer?";
	if (MessageBoxW(nullptr, text.c_str(), L"New Vegas RTX", MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES) show_file(shown);
}
