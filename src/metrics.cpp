#include "pch.h"

#include "metrics.h"

#include <algorithm>
#include <mutex>

namespace fam::metrics
{
	namespace
	{
		std::atomic<bool> g_enabled{ false };

		std::mutex    g_projectMutex;
		std::uint64_t g_projectCalls{ 0 };
		double        g_projectTotal{ 0.0 };
		double        g_projectMax{ 0.0 };
		bool          g_projectFirst{ true };
	}

	void SetEnabled(bool a_enabled)
	{
		g_enabled.store(a_enabled, std::memory_order_relaxed);
	}

	bool Enabled()
	{
		return g_enabled.load(std::memory_order_relaxed);
	}

	Clock::time_point Now()
	{
		return Clock::now();
	}

	double Ms(Clock::time_point a_start)
	{
		return std::chrono::duration<double, std::milli>(Clock::now() - a_start).count();
	}

	void Log(const char* a_name, double a_ms, const char* a_extra)
	{
		if (!Enabled()) {
			return;
		}
		if (a_extra && *a_extra) {
			logger::info("Familiarity metrics: {} {:.2f} ms ({})", a_name, a_ms, a_extra);
		} else {
			logger::info("Familiarity metrics: {} {:.2f} ms", a_name, a_ms);
		}
	}

	void Project(double a_ms)
	{
		if (!Enabled()) {
			return;
		}
		std::lock_guard lock(g_projectMutex);
		++g_projectCalls;
		g_projectTotal += a_ms;
		g_projectMax = (std::max)(g_projectMax, a_ms);
		if (g_projectFirst) {
			g_projectFirst = false;
			logger::info("Familiarity metrics: Project first {:.3f} ms", a_ms);
		}
		if (a_ms >= 2.0) {
			logger::info("Familiarity metrics: Project slow {:.3f} ms", a_ms);
		}
		if (g_projectCalls % 100 == 0) {
			const double avg = g_projectTotal / static_cast<double>(g_projectCalls);
			logger::info("Familiarity metrics: Project x{} avg {:.3f} ms max {:.3f} ms",
				g_projectCalls, avg, g_projectMax);
		}
	}

	void FlushProject()
	{
		if (!Enabled()) {
			return;
		}
		std::lock_guard lock(g_projectMutex);
		if (g_projectCalls == 0) {
			return;
		}
		const double avg = g_projectTotal / static_cast<double>(g_projectCalls);
		logger::info("Familiarity metrics: Project total {} calls, avg {:.3f} ms, max {:.3f} ms",
			g_projectCalls, avg, g_projectMax);
		g_projectCalls = 0;
		g_projectTotal = 0.0;
		g_projectMax = 0.0;
	}

	Scope::Scope(const char* a_name, double a_minMs)
		: name(a_name), start(Now()), minMs(a_minMs), active(Enabled())
	{
	}

	Scope::~Scope()
	{
		if (!active || !name) {
			return;
		}
		const double ms = Ms(start);
		if (ms >= minMs) {
			Log(name, ms);
		}
	}
}
