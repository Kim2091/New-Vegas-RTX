// Fallout: New Vegas: the game's own colour grading can be left out. The engine puts the look of every frame together anew:
// the look of the place, the weather's changes to it, and then the changes of effects such as an injury, a drug or a fade. The
// first two are made neutral here, before the effects are added. See docs/how-it-works.md, "Colour grading".
#include "fnv.hpp"
#include "fnv_addresses.hpp"
#include <cstdlib>
#include <cstring>

namespace
{
	using namespace fnv::addr;
	using Step = void(__fastcall*)(uintptr_t image_space, void*);

	Step g_reset = nullptr, g_end_weather = nullptr;
	bool g_left_out = false, g_ready = false, g_follows_menu = false;
	FILE* g_log = nullptr;

	float& number(uintptr_t address) { return *reinterpret_cast<float*>(address); }

	void __fastcall reset(uintptr_t image_space, void* unused)
	{
		g_reset(image_space, unused);
		if (!g_left_out) return;
		const uintptr_t look = image_space + kLookNow + kLookColours;
		number(look + kColourSaturation) = number(look + kColourContrast) = number(look + kColourBrightness) = 1.0f;
		number(look + kColourTintShare) = 0.0f;
	}

	void __fastcall end_weather(uintptr_t image_space, void* unused)
	{
		if (g_left_out)
		{
			// The weather's factors, what it adds, and its tint. Its fade stays.
			for (uintptr_t at = 0; at <= kColourTintShare; at += 4)
			{
				number(image_space + kWeatherFactors + kLookColours + at) = 1.0f;
				number(image_space + kWeatherAdds + kLookColours + at) = 0.0f;
			}
			for (uintptr_t at = 0; at < 16; at += 4) number(image_space + kWeatherTint + at) = 0.0f;
		}
		g_end_weather(image_space, unused);
	}

	bool ready()
	{
		static bool tried = false;
		if (!tried && fnv::known_exe())
		{
			tried = true;
			g_ready = fnv::replace_call(kResetLookCall, reinterpret_cast<void*>(reset), reinterpret_cast<void**>(&g_reset)) &&
				fnv::replace_call(kEndWeatherCall, reinterpret_cast<void*>(end_weather), reinterpret_cast<void**>(&g_end_weather));
		}
		return g_ready;
	}
}

bool fnv::set_grading(const char* word)
{
	const bool leave = !std::strcmp(word, "leave");
	if (!leave && std::strcmp(word, "keep")) return false;
	if (leave && !ready()) return false;
	if (leave != g_left_out && g_log)
	{
		std::fprintf(g_log, "FNV grading: the game's colours are %s\n", leave ? "left out" : "kept");
		std::fflush(g_log);
	}
	g_left_out = leave;
	return true;
}

void fnv::grade_by_menu(FILE* log)
{
	static bool done = false;
	if (done) return;
	done = true;
	g_log = log;
	const char* word = std::getenv("FNV_PROXY_GRADING");
	if (word || wants_original())
	{
		if (word && !set_grading(word) && log) std::fprintf(log, "FNV grading: %s is not taken\n", word);
		return;
	}
	g_follows_menu = ready();
	if (!g_follows_menu && log) std::fprintf(log, "FNV grading: the game's colours stay (another mod changed the calls that put them together)\n");
}

void fnv::follow_grading_choice()
{
	if (!g_follows_menu) return;
	static bool told = false;
	static MenuValue choice { "__grade.leaveOut" };
	// The runtime shows its switch once it knows that there is somebody to follow it.
	if (!told && !(told = set_game_value("__grade.canLeaveOut", "1"))) return;
	char value[8];
	if (choice.read(value, sizeof value)) set_grading(value[0] == '1' ? "leave" : "keep");
}
