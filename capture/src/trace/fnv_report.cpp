// Fallout: New Vegas: what the problem report gets to know from the game: where the player is, which plugins are loaded, which INI
// files the game reads, whether it is loading or closing. See docs/problem-report.md. The game's memory is only read.
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include "../report/report.hpp"
#include <cstring>

namespace
{
	using namespace fnv::addr;
	template <typename T> T read(uintptr_t address) { return *reinterpret_cast<const T*>(address); }

	bool quitting()
	{
		__try
		{
			const uintptr_t engine = read<uintptr_t>(kEngine.address);
			return !engine || read<uint8_t>(engine + kQuitRequested);
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	const char* name_of(uintptr_t form)
	{
		const char* const name = read<const char*>(form + kPlaceName);
		return name && *name ? name : "no name";
	}

	void write_place(report::Session& s)
	{
		__try
		{
			const uintptr_t player = read<uintptr_t>(kPlayer.address), cell = player ? read<uintptr_t>(player + kReferenceCell) : 0;
			if (!cell) return;
			const auto* at = reinterpret_cast<const float*>(player + kReferencePlace);
			char where[256] = "indoors";
			const uintptr_t world = read<uint8_t>(cell + kCellFlags) & 1 ? 0 : read<uintptr_t>(cell + kCellWorldSpace);
			const auto* grid = world ? read<const int32_t*>(cell + kCellGridPlace) : nullptr;
			if (world) _snprintf_s(where, _TRUNCATE, "outdoors at %d,%d in %s (%08x)", grid ? grid[0] : 0, grid ? grid[1] : 0, name_of(world), read<uint32_t>(world + kFormId));
			// Written in one go, since the game can end at any moment.
			char line[sizeof s.place];
			_snprintf_s(line, _TRUNCATE, "%s (%08x), %s, position %.0f %.0f %.0f", name_of(cell), read<uint32_t>(cell + kFormId), where, at[0], at[1], at[2]);
			std::memcpy(s.place, line, sizeof line);
		}
		__except (EXCEPTION_EXECUTE_HANDLER) {}
	}

	void write_plugins(report::Session& s)
	{
		static uint32_t written = 0;
		__try
		{
			const uintptr_t data = read<uintptr_t>(kDataHandler.address);
			const uint32_t count = data ? read<uint32_t>(data + kPluginCount) : 0;
			if (!count || count > 255 || count == written) return;
			size_t used = 0;
			for (uint32_t i = 0; i < count; ++i)
			{
				const uintptr_t plugin = read<uintptr_t>(data + kPlugins + 4 * i);
				if (!plugin) return;
				const char* const name = reinterpret_cast<const char*>(plugin + kPluginName);
				const size_t length = strnlen(name, MAX_PATH);
				if (used + length + 2 > sizeof s.plugins) break;
				std::memcpy(s.plugins + used, name, length);
				used += length;
				s.plugins[used++] = '\n';
			}
			s.plugins[used] = 0;
			written = count;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) {}
	}

	void write_settings_files(report::Session& s)
	{
		__try
		{
			const uintptr_t collections[] = { read<uintptr_t>(kIniSettings.address), read<uintptr_t>(kRendererSettings.address) };
			for (int i = 0; i < 2; ++i)
				if (collections[i]) strncpy_s(s.settings_files[i], reinterpret_cast<const char*>(collections[i] + kSettingsFile), _TRUNCATE);
		}
		__except (EXCEPTION_EXECUTE_HANDLER) {}
	}
}

void fnv::start_report(FILE* log, const std::wstring& folder, const std::wstring& game_folder)
{
	static bool done = false;
	if (done) return;
	done = true;
	if (!known_exe() || !report::wanted()) return;
	report::Game game;
	game.reporter = folder + report::kReporter;
	if (GetFileAttributesW(game.reporter.c_str()) == INVALID_FILE_ATTRIBUTES)
	{
		if (log) fprintf(log, "Problem report: none, NewVegasRTX-Reporter.exe is not beside this d3d9.dll\n");
		return;
	}
	game.folder = game_folder;
	game.loading_flag = kMenuShown.address + kLoadingMenu;
	game.quitting = quitting;
	report::start(game, log);
}

void fnv::update_report()
{
	report::Session* const s = report::on_frame();
	if (!s) return;
	write_place(*s);
	write_plugins(*s);
	if (!s->settings_files[0][0]) write_settings_files(*s);
}
