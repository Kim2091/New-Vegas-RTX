#include "reporter.hpp"
#include <algorithm>
#include <cstdarg>
#include <cwctype>
#include <shlobj.h>

std::string reporter::format(const char* pattern, ...)
{
	va_list a, b;
	va_start(a, pattern);
	va_copy(b, a);
	std::string out(static_cast<size_t>((std::max)(_vscprintf(pattern, a), 0)) + 1, '\0');
	vsnprintf(out.data(), out.size(), pattern, b);
	va_end(b);
	va_end(a);
	out.pop_back();
	return out;
}

static std::string narrow(const std::wstring& text, UINT code_page)
{
	std::string out(static_cast<size_t>(WideCharToMultiByte(code_page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
	WideCharToMultiByte(code_page, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
	return out;
}

std::string reporter::utf8(const std::wstring& text) { return narrow(text, CP_UTF8); }

std::string reporter::utf8(const char* text)
{
	const int length = static_cast<int>(strlen(text));
	std::wstring wide(static_cast<size_t>(MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0)), L'\0');
	MultiByteToWideChar(CP_ACP, 0, text, length, wide.data(), static_cast<int>(wide.size()));
	return utf8(wide);
}

uint64_t reporter::now()
{
	FILETIME t;
	GetSystemTimeAsFileTime(&t);
	return report::number(t);
}

std::string reporter::local_time(uint64_t time, bool for_file)
{
	const FILETIME t { static_cast<DWORD>(time), static_cast<DWORD>(time >> 32) };
	SYSTEMTIME utc {}, l {};
	if (!FileTimeToSystemTime(&t, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &l)) return "unknown";
	return format(for_file ? "%04d-%02d-%02d_%02d-%02d-%02d" : "%04d-%02d-%02d %02d:%02d:%02d", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
}

std::vector<std::wstring> reporter::user_names()
{
	std::vector<std::wstring> names;
	const auto add = [&names](std::wstring name) {
		if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name)); };
	const auto last = [](const std::wstring& path) { return path.substr(path.find_last_of(L'\\') + 1); };
	wchar_t text[MAX_PATH] = {};
	DWORD size = MAX_PATH;
	if (GetUserNameW(text, &size)) add(text);
	// The profile's folder can have another name, and a short one such as JOHNSM~1.
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, SHGFP_TYPE_CURRENT, text)))
	{
		add(last(text));
		wchar_t brief[MAX_PATH] = {};
		if (const DWORD n = GetShortPathNameW(text, brief, MAX_PATH); n && n < MAX_PATH) add(last(brief));
	}
	std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
	return names;
}

namespace
{
	unsigned char low(char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c); }

	// Every place where `what` stands in `data`, whatever the case of its letters.
	template <typename Found> void find_all(std::string& data, const std::string& what, Found found)
	{
		for (size_t i = 0; i + what.size() <= data.size(); ++i)
		{
			if (low(data[i]) != low(what[0])) continue;
			size_t n = 1;
			while (n < what.size() && low(data[i + n]) == low(what[n])) ++n;
			if (n == what.size()) { found(i); i += n - 1; }
		}
	}
}

void reporter::hide_names(std::string& data, const std::vector<std::wstring>& names, bool dump)
{
	const auto replace = [&data](const std::string& what, const std::string& with) {
		std::string out;
		size_t copied = 0;
		find_all(data, what, [&](size_t at) { out.append(data, copied, at - copied).append(with); copied = at + what.size(); });
		if (copied) data = out.append(data, copied);
	};
	const bool wide_text = data.size() > 1 && data[0] == '\xFF' && data[1] == '\xFE';
	for (const std::wstring& name : names)
	{
		const std::string forms[] = { narrow(name, CP_UTF8), narrow(name, CP_ACP) };
		// A name of one or two letters would hit words everywhere, so it goes only where it is a folder.
		const bool brief = name.size() < 3;
		if (!dump && !wide_text)
		{
			for (const std::string& form : forms)
			{
				if (!brief) { replace(form, "<user>"); continue; }
				for (const char* slash : { "\\", "\\\\", "/" }) replace(std::string("Users") + slash + form + slash, std::string("Users") + slash + "<user>" + slash);
			}
			continue;
		}
		if (brief) continue;
		if (dump)
			for (const std::string& form : forms) find_all(data, form, [&](size_t at) { std::fill_n(data.begin() + static_cast<ptrdiff_t>(at), form.size(), 'x'); });
		const std::string wide(reinterpret_cast<const char*>(name.data()), 2 * name.size());
		find_all(data, wide, [&](size_t at) { for (size_t i = 0; i < wide.size(); i += 2) { data[at + i] = 'x'; data[at + i + 1] = 0; } });
	}
}
