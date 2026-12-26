#ifdef CA_SHADER_LIFETIME_PROBES
#include <GraphCacheBudget.h>
#include <limits>

namespace graphics_backend::cache_budget
{
	namespace
	{
		// Scoped to the issuing test thread within this backend module.
		thread_local bool overrideBudget = false;
		thread_local unsigned selectedDomain = 0;
		thread_local Reading sample;
	}

	extern "C" __declspec(dllexport) void TestGraphCacheBudget(unsigned domain, uint64_t usage,
		uint64_t budget, bool enabled) noexcept
	{
		selectedDomain = domain;
		sample = {usage, budget};
		overrideBudget = enabled;
	}

	Reading Observe(unsigned domain, Reading native) noexcept
	{
		return overrideBudget && (domain == selectedDomain || selectedDomain == std::numeric_limits<unsigned>::max())
			? sample : native;
	}
}
#endif
