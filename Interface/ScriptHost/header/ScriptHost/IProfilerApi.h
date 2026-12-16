#pragma once

#include <CASTL/CAString.h>
#include <CodeGenMeta.h>
#include <stdint.h>

namespace cs_script
{
	// The host supplies this instance even when native profiling is unavailable.
	CA_BIND()
	class IProfilerApi
	{
	public:
		virtual ~IProfilerApi() = default;
		virtual uint64_t RegisterMarker(castl::string const& name, castl::string const& category,
			castl::string const& function, castl::string const& file, uint32_t line) = 0;
		virtual uint64_t BeginScope(uint64_t marker) = 0;
		virtual bool EndScope(uint64_t token) = 0;
		virtual void Mark(uint64_t marker) = 0;
		virtual void Counter(uint64_t marker, double value) = 0;
		virtual uint32_t Capabilities() = 0;
		virtual uint64_t BeginAsync(uint64_t marker) = 0;
		virtual bool EndAsync(uint64_t token) = 0;
	};
}
