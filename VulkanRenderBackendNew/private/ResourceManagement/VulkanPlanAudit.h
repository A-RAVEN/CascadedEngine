#pragma once

#if defined(CA_SHADER_LIFETIME_PROBES)
#include "../../../Tools/GpuSyncTrace.h"
#include <chrono>

namespace graphics_backend::plan_audit
{
	struct Counts { unsigned estimate{}, replan{}, virtualCalls{}; };
	inline thread_local Counts calls;

	struct Measure
	{
		using Clock = std::chrono::steady_clock;
		static constexpr unsigned version = 2;
		Clock::time_point start{}, last{};
		unsigned long long times[6]{};
		unsigned current = 1;
		bool timed = false;

		Measure()
		{
			calls = {};
			auto flag = std::getenv("CASCADED_VK_TIMING");
			timed = !gs_trace::enabled() && flag && flag[0] == '1' && !flag[1];
			if (timed) start = last = Clock::now();
		}

		void stage(unsigned next)
		{
			if (!timed) return;
			auto now = Clock::now();
			times[current] += std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count();
			last = now;
			current = next;
		}

		~Measure()
		{
			stage(0);
			GS_EVENT("plan_metrics version=%u estimate=%u replan=%u virtual=%u", version,
				calls.estimate, calls.replan, calls.virtualCalls);
			if (!timed) return;
			static std::atomic<unsigned> sequence{0};
			if (FILE* out = std::fopen("planning.csv", "a"))
			{
				std::fprintf(out, "%u,%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
					version, ++sequence, calls.estimate, calls.replan, calls.virtualCalls,
					times[0], times[1], times[2], times[3], times[4], times[5],
					(unsigned long long)std::chrono::duration_cast<std::chrono::nanoseconds>(last - start).count());
				std::fclose(out);
			}
		}
	};
}
#define VK_PLAN_AUDIT ::graphics_backend::plan_audit::Measure planMeasure
#define VK_PLAN_STAGE(n) planMeasure.stage(n)
#define VK_PLAN_COUNT(name) (++::graphics_backend::plan_audit::calls.name)
#else
#define VK_PLAN_AUDIT ((void)0)
#define VK_PLAN_STAGE(n) ((void)0)
#define VK_PLAN_COUNT(name) ((void)0)
#endif
