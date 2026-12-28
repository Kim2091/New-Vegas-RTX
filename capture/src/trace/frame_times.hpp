// How long the game works on each frame, and how long it waits in Present. Off unless FNV_PROXY_FRAME_TIMES=1.
// One line per 300 frames goes to the trace log:
// - "game" is the time from the end of one Present to the start of the next,
// - "busy" is the part of it in which the game's render thread really ran on the processor,
// - "present" is the time inside Present, where the game waits for the bridge.
// A long "game" with a short "busy" is a wait inside a draw or lock call, for example a full bridge queue.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <intrin.h>

class FrameTimes
{
public:
	void open(FILE* log)
	{
		const char* v = std::getenv("FNV_PROXY_FRAME_TIMES");
		if (!log || !v || v[0] != '1') return;
		m_log = log;
		QueryPerformanceFrequency(&m_freq);
		for (auto* list : { &m_game, &m_busy, &m_present, &m_frame }) list->reserve(kFrames);
		std::fprintf(log, "Frame times: one line per %u frames\n", static_cast<unsigned>(kFrames));
	}

	// Call at the start of Present, before anything else.
	void before_present()
	{
		if (!m_log) return;
		m_before = now();
		if (!m_after.wall) return;
		m_game.push_back(ms(m_before.wall - m_after.wall));
		// The time stamp counter gives the rate of the cycle counter over the same stretch.
		const double ticks = static_cast<double>(m_before.tsc - m_after.tsc);
		m_busy.push_back(ticks > 0 ? m_game.back() * static_cast<double>(m_before.cycles - m_after.cycles) / ticks : 0);
	}

	// Call when Present returned.
	void after_present()
	{
		if (!m_log) return;
		const Stamp t = now();
		if (m_after.wall)
		{
			m_present.push_back(ms(t.wall - m_before.wall));
			m_frame.push_back(ms(t.wall - m_after.wall));
		}
		m_after = t;
		if (m_frame.size() >= kFrames) report();
	}

private:
	static constexpr size_t kFrames = 300;
	struct Stamp { long long wall = 0; unsigned long long tsc = 0; unsigned long long cycles = 0; };

	static Stamp now()
	{
		Stamp s;
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		s.wall = t.QuadPart;
		s.tsc = __rdtsc();
		QueryThreadCycleTime(GetCurrentThread(), &s.cycles);
		return s;
	}

	double ms(long long ticks) const { return 1000.0 * static_cast<double>(ticks) / static_cast<double>(m_freq.QuadPart); }

	void line(const char* name, std::vector<double>& list)
	{
		std::sort(list.begin(), list.end());
		const auto at = [&](double p) { return list.empty() ? 0.0 : list[static_cast<size_t>(p * static_cast<double>(list.size() - 1))]; };
		std::fprintf(m_log, " | %s %.1f/%.1f/%.1f", name, at(0.5), at(0.95), at(1.0));
		list.clear();
	}

	void report()
	{
		// How many slow frames came with a slow game part, before the lists are sorted.
		std::vector<double> sorted = m_frame;
		std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
		const double limit = 1.3 * sorted[sorted.size() / 2];
		unsigned slow = 0;
		double game = 0, busy = 0, present = 0;
		for (size_t i = 0; i < m_frame.size() && i < m_game.size() && i < m_busy.size(); i++)
		{
			if (m_frame[i] <= limit) continue;
			slow++;
			game += m_game[i];
			busy += m_busy[i];
			present += m_present[i];
		}
		SYSTEMTIME t;
		GetLocalTime(&t);
		std::fprintf(m_log, "[%02u:%02u:%02u] Frame times, ms p50/p95/max", t.wHour, t.wMinute, t.wSecond);
		line("frame", m_frame);
		line("game", m_game);
		line("busy", m_busy);
		line("present", m_present);
		if (slow) std::fprintf(m_log, " | %u slow frames over %.1f ms, average game %.1f busy %.1f present %.1f", slow, limit,
			game / slow, busy / slow, present / slow);
		std::fprintf(m_log, "\n");
		std::fflush(m_log);
	}

	FILE* m_log = nullptr;
	LARGE_INTEGER m_freq{};
	Stamp m_before, m_after;
	std::vector<double> m_game, m_busy, m_present, m_frame;
};
