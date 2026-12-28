// Writes a zip that Windows opens by itself: deflated entries with names in UTF-8, less than 4 GB. The compression is miniz's.
#include "reporter.hpp"
#include "../../external/miniz/miniz.h"
#include <algorithm>
#include <functional>

namespace
{
	constexpr size_t kKept = 10;
	constexpr wchar_t kNames[] = L"NewVegasRTX-report_*.zip";
	constexpr size_t kNameLength = 42;  // NewVegasRTX-report_2026-12-26_14-03-22.zip

	void put(std::string& out, std::initializer_list<std::pair<uint32_t, int>> numbers)
	{
		for (const auto& [value, bytes] : numbers)
			for (int i = 0; i < bytes; ++i) out += static_cast<char>(value >> (8 * i));
	}
}

bool reporter::write_zip(const std::wstring& path, const std::vector<Entry>& entries)
{
	const std::wstring unfinished = path + L".tmp";
	const HANDLE file = CreateFileW(unfinished.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) return false;
	bool good = true;
	uint32_t written = 0, count = 0;
	const auto write = [&](const void* data, size_t size) {
		DWORD n = 0;
		good = good && WriteFile(file, data, static_cast<DWORD>(size), &n, nullptr) && n == size;
		written += static_cast<uint32_t>(size);
	};
	std::string directory;
	for (const Entry& e : entries)
	{
		size_t packed = 0;
		const int flags = static_cast<int>(tdefl_create_comp_flags_from_zip_params(6, -MZ_DEFAULT_WINDOW_BITS, MZ_DEFAULT_STRATEGY));
		void* const data = tdefl_compress_mem_to_heap(e.data.data(), e.data.size(), &packed, flags);
		if (!data) continue;
		const FILETIME utc { static_cast<DWORD>(e.time), static_cast<DWORD>(e.time >> 32) };
		FILETIME local {};
		WORD day = 0x21, time = 0;
		if (FileTimeToLocalFileTime(&utc, &local)) FileTimeToDosDateTime(&local, &day, &time);
		const auto crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(e.data.data()), e.data.size()));
		// Version 2.0, names in UTF-8, deflated. The same fields stand before the data and in the directory at the end.
		std::string fields;
		put(fields, { { 20, 2 }, { 0x800, 2 }, { 8, 2 }, { time, 2 }, { day, 2 }, { crc, 4 }, { static_cast<uint32_t>(packed), 4 },
			{ static_cast<uint32_t>(e.data.size()), 4 }, { static_cast<uint32_t>(e.name.size()), 2 }, { 0, 2 } });
		put(directory, { { 0x02014B50, 4 }, { 20, 2 } });
		directory += fields;
		put(directory, { { 0, 2 }, { 0, 2 }, { 0, 2 }, { 0, 4 }, { written, 4 } });
		directory += e.name;
		std::string head;
		put(head, { { 0x04034B50, 4 } });
		head += fields + e.name;
		write(head.data(), head.size());
		write(data, packed);
		mz_free(data);
		++count;
	}
	const uint32_t size = static_cast<uint32_t>(directory.size());
	put(directory, { { 0x06054B50, 4 }, { 0, 4 }, { count, 2 }, { count, 2 }, { size, 4 }, { written, 4 }, { 0, 2 } });
	write(directory.data(), directory.size());
	CloseHandle(file);
	if (good && MoveFileExW(unfinished.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
	DeleteFileW(unfinished.c_str());
	return false;
}

// The names hold the time, so in the order of the names the newest come first.
void reporter::delete_old_zips(const std::wstring& folder)
{
	std::vector<std::wstring> zips;
	WIN32_FIND_DATAW found;
	const HANDLE search = FindFirstFileW((folder + kNames).c_str(), &found);
	if (search == INVALID_HANDLE_VALUE) return;
	do
		if (wcslen(found.cFileName) == kNameLength) zips.push_back(found.cFileName);
	while (FindNextFileW(search, &found));
	FindClose(search);
	std::sort(zips.begin(), zips.end(), std::greater<>());
	for (size_t i = kKept; i < zips.size(); ++i) DeleteFileW((folder + zips[i]).c_str());
}
