#pragma once

#include "../../../Tools/GpuSyncTrace.h"
#if defined(CA_SHADER_LIFETIME_PROBES)
#include <string_view>

namespace graphics_backend::placement_probe
{
	inline thread_local bool traceBlocks = false;
	inline thread_local unsigned blockFault = 0;

	enum Mode : unsigned { Normal, Create, Commit, Standalone, Virtual, Bind };

	inline Mode Current()
	{
		if (!gs_trace::enabled() || gs_trace::execution.load() != 1) return Normal;
		static Mode const mode = [] {
			auto const* value = std::getenv("CASCADED_VK_PLACEMENT");
			std::string_view name = value ? value : "";
			if (name == "create") return Create;
			if (name == "commit") return Commit;
			if (name == "standalone") return Standalone;
			if (name == "virtual") return Virtual;
			if (name == "bind") return Bind;
			return Normal;
		}();
		return mode;
	}

	inline bool Isolate(bool buffer)
	{
		auto const mode = Current();
		return mode == Standalone || (!buffer && (mode == Create || mode == Commit));
	}
}
#endif
