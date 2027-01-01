// NewVegasRTX-Reporter.exe: waits for the game to end and packs what is needed to find out what went wrong into one zip. It opens no
// network connection. See docs/problem-report.md.
#pragma once
#include "../report/session.hpp"
#include <string>
#include <vector>

namespace reporter
{
	struct Module
	{
		uint32_t base = 0, size = 0;
		std::wstring path;
		std::string name;
	};

	// The game's 4 GB of addresses, in MB. Without a large free piece it cannot load anything more.
	struct AddressSpace { unsigned used = 0, total = 0, largest_free = 0; };

	struct Game
	{
		HANDLE process = nullptr;
		DWORD pid = 0;
		uint64_t created = 0;
		std::wstring folder, logs;               // the game's folder and rtx-remix\logs in it, with a backslash at the end
		const volatile report::Session* session = nullptr;
		// Seen last while it ran.
		std::vector<Module> modules;
		AddressSpace addresses;
	};

	// One file of the zip.
	struct Entry
	{
		std::string name, data;
		uint64_t time = 0;
	};

	// text.cpp
	std::string format(const char* pattern, ...);
	std::string utf8(const std::wstring& text);
	std::string utf8(const char* text);          // from the code page of the system
	uint64_t now();
	std::string local_time(uint64_t time, bool for_file = false);
	// The user's name in all the forms it can have in a path.
	std::vector<std::wstring> user_names();
	// Text gets <user> in its place, a minidump as many x, which keeps its layout.
	void hide_names(std::string& data, const std::vector<std::wstring>& names, bool dump);

	// crash.cpp
	void look_at(Game& game);
	std::string exception_name(uint32_t code);
	std::string describe_crash(const Game& game);
	// `thread` and `pointers` name a crash and are 0 for a hang.
	bool write_dump(const Game& game, const std::wstring& path, DWORD thread, uint32_t pointers);

	// collect.cpp
	std::string whole_file(const std::wstring& path);
	void add_game_logs(std::vector<Entry>& zip, const Game& game);
	void add_remix_logs(std::vector<Entry>& zip, const Game& game);
	void add_settings(std::vector<Entry>& zip, const Game& game);
	// Entries of `newer` replace those of the same name, except by nothing.
	void take_newer(std::vector<Entry>& zip, std::vector<Entry> newer);
	std::string load_order(const Game& game);
	std::string system_facts();
	std::string installed_files(const Game& game);

	// zip.cpp
	bool write_zip(const std::wstring& path, const std::vector<Entry>& entries);
	void delete_old_zips(const std::wstring& folder);

	// window.cpp
	// Where Explorer finds the file. `unknown`: Mod Organizer 2 put it somewhere else and does not say where.
	std::wstring real_path(const std::wstring& path, bool& unknown);
	// The real path in Mod Organizer 2's tree of redirections, or an empty one (window.cpp says how the tree looks).
	std::wstring find_redirected(const std::string& tree, const std::wstring& path);
	void show_window(const wchar_t* heading, const std::wstring& path);
}
