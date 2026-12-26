#pragma once
#include <cstdint>

namespace graphics_backend::cache_budget
{
	struct Reading
	{
		uint64_t usage = 0, budget = 0;
	};

	// Each owner retains one latch per physical memory domain and device generation.
	struct Pressure
	{
		bool active = false;

		constexpr bool Update(Reading value) noexcept
		{
			if (!value.budget)
				return active = false;
			// Compare with ceil(90%) and floor(80%) without overflowing uint64_t.
			uint64_t const high = value.budget - value.budget / 10;
			uint64_t const low = value.budget - value.budget / 5 - (value.budget % 5 != 0);
			if (value.usage >= high) active = true;
			else if (value.usage <= low) active = false;
			return active;
		}
	};

#ifdef CA_SHADER_LIFETIME_PROBES
	Reading Observe(unsigned domain, Reading native) noexcept;
#else
	inline Reading Observe(unsigned, Reading native) noexcept { return native; }
#endif
}
