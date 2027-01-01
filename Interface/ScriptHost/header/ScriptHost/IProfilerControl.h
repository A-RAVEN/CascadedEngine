#pragma once

#include <CASTL/CAString.h>
#include <CodeGenMeta.h>
#include <stdint.h>

namespace cs_script
{
	// Optional editor-only profiler control facade (P4 D5).
	// Generated bindings live exclusively in Scripting.Editor.dll (never in pure-runtime Scripting.Managed.dll).
	// StopCapture only closes profiler admission and queues an out-of-frame Drain/seal/unload in Editor/Main.cpp.
	CA_BIND()
	class IProfilerControl
	{
	public:
		virtual ~IProfilerControl() = default;
		virtual bool IsAvailable() const = 0;
		virtual bool StartCapture(castl::string const& outputPath, uint64_t maxBytes) = 0;
		virtual bool StopCapture(uint32_t timeoutMs) = 0;
		virtual castl::string StatusJson() const = 0;
		// Pure read-only cached host frame timing + throttled gpu_memory::Provider telemetry snapshot JSON (P6).
		virtual castl::string TelemetryJson() const = 0;
	};
}
