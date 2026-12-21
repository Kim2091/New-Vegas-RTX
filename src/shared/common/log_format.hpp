#pragma once

// Formatting for log lines that never throws into the game.
//
// std::format throws std::format_error at run time for a null `const char*`
// argument ("String pointer is null."). A log line formatted on a hook or
// frame path then ends the game: 1.3.0 crashed that way ~120 frames after
// start when a Remix menu row without an ini section was logged (help issue 147).
// Header-only so tests/log_format builds it without the rest of the logger.

#include <exception>
#include <format>
#include <string>

namespace shared::common
{
	// A C string for a log line: never null.
	constexpr const char* log_str(const char* s) noexcept
	{
		return s ? s : "(none)";
	}

	// std::format for log lines. Never throws: a line that can't be formatted
	// (a null `const char*` argument, a bad width) comes back as a placeholder
	// that names the format string, so the log still shows where it was.
	template <class... Args>
	std::string log_format(std::format_string<Args...> fmt, Args&&... args) noexcept
	{
		try
		{
			return std::vformat(fmt.get(), std::make_format_args(args...));
		}
		catch (const std::exception& e)
		{
			try
			{
				return std::string("(log line not formatted: ") + e.what() + "; format \"" +
					std::string(fmt.get()) + "\")";
			}
			catch (...) { return {}; }
		}
		catch (...)
		{
			return {};
		}
	}
}
