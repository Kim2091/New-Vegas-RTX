// Standalone test of shared/common/log_format.hpp: a log line formatted with a
// null `const char*` must not throw. 1.3.0 crashed on that (help issue 147: a
// Remix menu row without an ini section went into std::format as a null
// string, "String pointer is null."). Built by build_test.bat and
// tests/run-linux.sh; not part of the shipped DLLs.

#include <cstdio>
#include <cstring>
#include <format>
#include <string>

#include "shared/common/log_format.hpp"

namespace
{
	int g_failed = 0;

	void check(bool ok, const std::string& what)
	{
		std::printf("%s %s\n", ok ? "  ok  " : "FAILED", what.c_str());
		if (!ok) g_failed++;
	}

	bool contains(const std::string& s, const char* part)
	{
		return s.find(part) != std::string::npos;
	}
}

int main()
{
	using shared::common::log_format;
	using shared::common::log_str;

	const char* null_str = nullptr;
	const char* key = "FNV.Scope.FieldStop";

	// The hazard itself: plain std::format throws on a null C string. If this
	// ever stops throwing, the rest still has to pass.
	bool threw = false;
	try { (void)std::vformat("[{}] {}", std::make_format_args(null_str, key)); }
	catch (const std::format_error&) { threw = true; }
	std::printf("  --   std::format with a null const char* %s\n", threw ? "throws (the 1.3.0 crash)" : "does not throw");

	// The 1.3.0 line, with a null section: no exception, a placeholder line.
	std::string line;
	bool escaped = false;
	try
	{
		line = log_format("[{}] {}={} is outside the menu range; the menu shows {} (ini value kept until changed)",
			null_str, key, std::string("0"), std::string("1"));
	}
	catch (...) { escaped = true; }
	check(!escaped, "log_format with a null const char* does not throw");
	if (threw)
	{
		check(contains(line, "log line not formatted"), "the line says it was not formatted: " + line);
		check(contains(line, "is outside the menu range"), "the line names its format string");
	}

	// Every argument null.
	escaped = false;
	try { line = log_format("{} {} {}", null_str, null_str, null_str); }
	catch (...) { escaped = true; }
	check(!escaped, "log_format with only null const char* arguments does not throw");

	// log_str turns a null C string into a placeholder, so the line formats.
	check(std::strcmp(log_str(nullptr), "(none)") == 0, "log_str(nullptr) is \"(none)\"");
	check(std::strcmp(log_str("RemixApi"), "RemixApi") == 0, "log_str keeps a real string");
	line = log_format("[{}] {}", log_str(null_str), log_str(key));
	check(line == "[(none)] FNV.Scope.FieldStop", "log_str inside log_format: " + line);

	// Normal lines come out as std::format makes them.
	line = log_format("{} settings, {:.2f} ms, 0x{:08X}, {}", 42, 1.5, 0xBEEFu, std::string("ini"));
	check(line == "42 settings, 1.50 ms, 0x0000BEEF, ini", "a normal line: " + line);

	// A bad width at run time (a dynamic width that is negative) does not
	// throw either.
	escaped = false;
	try { line = log_format("{:>{}}", std::string("x"), -1); }
	catch (...) { escaped = true; }
	check(!escaped, "a negative dynamic width does not throw: " + line);

	std::printf("=== %d failed ===\n", g_failed);
	return g_failed;
}
