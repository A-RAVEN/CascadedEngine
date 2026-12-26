#pragma once

#include "JsonReport.h"
#include <GPUMemoryQuery.h>
#include <GraphSubmissionProbe.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace gpu_memory_test
{
	using namespace graphics_backend::gpu_memory;
	using gpu_test::quoteReportText;

	inline const char* Name(Purpose purpose)
	{
		switch (purpose)
		{
		case Purpose::Buffer: return "buffer";
		case Purpose::Texture: return "texture";
		case Purpose::Graph: return "graph";
		case Purpose::Upload: return "upload";
		case Purpose::Readback: return "readback";
		case Purpose::External: return "external";
		default: return "other";
		}
	}

	inline const char* Name(Status status)
	{
		switch (status)
		{
		case Status::Unsupported: return "unsupported";
		case Status::Disabled: return "disabled";
		case Status::Ready: return "ready";
		case Status::Closing: return "closing";
		case Status::Changed: return "changed";
		case Status::Incomplete: return "incomplete";
		default: return "failed";
		}
	}

	// Use decimal integer tokens throughout; no conversion through double.
	inline std::string Number(Measurement value)
	{
		return value ? std::to_string(*value) : "null";
	}

	struct Object
	{
		std::ostream& out;
		bool first = true;
		explicit Object(std::ostream& stream) : out(stream) { out << '{'; }
		~Object() { out << '}'; }

		std::ostream& Key(const char* name)
		{
			if (!std::exchange(first, false)) out << ',';
			return out << '"' << name << "\":";
		}
		void Field(const char* name, uint64_t value) { Key(name) << value; }
		void Field(const char* name, Measurement value) { Key(name) << Number(value); }
		void Field(const char* name, std::string_view value) { Key(name) << quoteReportText(value); }
		void Flag(const char* name, bool value) { Key(name) << (value ? "true" : "false"); }

		template<class Range, class Write>
		void Array(const char* name, const Range& rows, Write write)
		{
			Key(name) << '[';
			bool start = true;
			for (const auto& row : rows)
			{
				if (!std::exchange(start, false)) out << ',';
				write(out, row);
			}
			out << ']';
		}
	};

	inline void CycleFields(std::ostream& out, const Cycle& c)
	{
		Object obj(out);
		obj.Field("sequence", c.sequence);
		obj.Field("requests", c.requests);
		obj.Field("payload", c.payload);
		obj.Field("occupied", c.occupied);
		obj.Field("pagesUsed", c.pagesUsed);
		obj.Field("createdPages", c.createdPages);
		obj.Field("reusedPages", c.reusedPages);
		obj.Field("temporaryRequests", c.temporaryRequests);
		obj.Field("temporaryRequested", c.temporaryRequested);
		obj.Field("temporaryBytes", c.temporaryBytes);
		obj.Field("aliasBindings", c.aliasBindings);
		obj.Field("aliasReusedBindings", c.aliasReusedBindings);
		obj.Field("aliasUnreferenced", c.aliasUnreferenced);
		obj.Field("aliasAllocations", c.aliasAllocations);
		obj.Field("aliasBytes", c.aliasBytes);
		obj.Field("aliasVirtualBytes", c.aliasVirtualBytes);
		obj.Field("aliasRequested", c.aliasRequested);
		obj.Field("aliasUnknown", c.aliasUnknown);
	}

	inline void Write(std::ostream& out, const Snapshot& sample, std::string_view phase,
		uint64_t elapsed, uint64_t observed)
	{
		Object root(out);
		root.Field("version", Snapshot::Version);
		root.Field("unit", "bytes");
		root.Field("phase", phase);
		root.Field("status", Name(sample.status));
		root.Field("mode", sample.mode == Mode::Detailed ? "detailed" : "summary");
		root.Field("reason", sample.reason);
		root.Field("backend", sample.backend);
		root.Field("run", sample.run);
		root.Field("instance", sample.instance);
		root.Field("generation", sample.generation);
		root.Field("sequence", sample.sequence);
		root.Field("detailedScans", sample.detailedScans);
		root.Field("sampleNs", elapsed);
		root.Field("graphStagesDuringSample", observed);
		root.Array("gaps", sample.gaps, [](auto& stream, const auto& text) { stream << quoteReportText(text); });
		root.Array("groups", sample.groups, [](auto& stream, const Group& g) {
			Object obj(stream);
			obj.Field("purpose", Name(g.purpose));
			obj.Field("source", g.source);
			obj.Field("domain", g.domain);
			obj.Field("bucket", g.bucket);
			obj.Field("reason", g.reason);
			obj.Field("alignment", g.alignment);
			obj.Flag("direct", g.direct);
			obj.Field("objects", g.objects);
			obj.Field("requested", g.requested);
			obj.Field("unknownRequests", g.unknownRequests);
			obj.Field("unattributed", g.unattributed);
			obj.Field("allocations", g.allocations);
			obj.Field("allocated", g.allocated);
			obj.Field("dedicated", g.dedicated);
		});
		root.Array("events", sample.events, [](auto& stream, const Events& e) {
			Object obj(stream);
			obj.Field("purpose", Name(e.purpose));
			obj.Field("source", e.source);
			obj.Flag("direct", e.direct);
			obj.Field("created", e.created);
			obj.Field("released", e.released);
			obj.Field("requested", e.requested);
			obj.Field("unknownRequests", e.unknownRequests);
			obj.Field("allocated", e.allocated);
			obj.Field("unknownAllocations", e.unknownAllocations);
		});
		root.Array("domains", sample.domains, [](auto& stream, const Domain& d) {
			Object obj(stream);
			obj.Field("allocator", d.allocator);
			obj.Field("domain", d.domain);
			obj.Field("source", d.source);
			obj.Field("blocks", d.blocks);
			obj.Field("capacity", d.capacity);
			obj.Field("allocations", d.allocations);
			obj.Field("allocated", d.allocated);
			obj.Field("freeBytes", d.freeBytes);
			obj.Field("ranges", d.ranges);
			obj.Field("largest", d.largest);
			obj.Field("rangeReason", d.rangeReason);
		});
		root.Array("budgets", sample.budgets, [](auto& stream, const Budget& b) {
			Object obj(stream);
			obj.Field("domain", b.domain);
			obj.Field("source", b.source);
			obj.Field("usage", b.usage);
			obj.Field("budget", b.budget);
			obj.Field("reason", b.reason);
		});
		root.Field("poolFormat", 2);
		root.Field("bufferGeneration", sample.bufferGeneration);
		root.Flag("bufferPooling", sample.bufferPooling);
		root.Array("persistentPages", sample.persistentPages, [](auto& stream, const PersistentPage& page) {
			Object obj(stream);
			obj.Field("id", page.id);
			obj.Field("generation", page.generation);
			obj.Field("capacity", page.capacity);
			obj.Field("allocated", page.allocated);
			obj.Field("unit", page.unit);
			obj.Field("frozen", page.frozen);
			obj.Field("largest", page.largest);
			obj.Field("padding", page.padding);
			obj.Field("live", page.live);
			obj.Field("pending", page.pending);
			obj.Field("free", page.free);
			obj.Field("tail", page.tail);
			obj.Flag("sealed", page.sealed);
			obj.Array("slices", page.slices, [](auto& sink, const PersistentSlice& slice) {
				Object item(sink);
				item.Field("id", slice.id);
				item.Field("offset", slice.offset);
				item.Field("bytes", slice.bytes);
				item.Field("reserved", slice.reserved);
				item.Field("stride", slice.stride);
				item.Field("count", slice.count);
				item.Field("alignment", slice.alignment);
				item.Flag("pending", slice.pending);
			});
		});
		root.Array("contexts", sample.contexts, [](auto& stream, const Context& c) {
			Object obj(stream);
			obj.Field("slot", c.slot);
			obj.Flag("storageRetired", c.storageRetired);
			obj.Array("retainedSlices", c.retainedSlices, [](auto& sink, uint64_t id) { sink << id; });
			obj.Field("pages", c.pages);
			obj.Field("capacity", c.capacity);
			obj.Field("temporaryBytes", c.temporaryBytes);
			obj.Field("state", c.state);
			CycleFields(obj.Key("current"), c.current);
			CycleFields(obj.Key("previous"), c.previous);
		});
	}

	// A separate annotation channel brackets only the read. Existing test
	// submission sinks are left installed throughout their own measurements.
	inline thread_local uint64_t observedStages = 0;

	inline Snapshot Sample(graphics_backend::CRenderBackend& backend, std::string_view phase, bool detailed = true)
	{
		const auto* path = std::getenv("CASCADED_GPU_MEMORY_REPORT");
		if (!path || !*path) return {};
		const auto* api = std::getenv("CASCADED_GPU_MEMORY_BACKEND");
		if (!api || (std::string_view(api) != "vulkan" && std::string_view(api) != "d3d12"))
			throw std::runtime_error("memory capture requires a selected backend");
		auto module = GetModuleHandleA(std::string_view(api) == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
		auto install = reinterpret_cast<graph_probe::InstallAnnotations>(GetProcAddress(module, "InstallGraphAnnotations"));
		if (!install) throw std::runtime_error("memory capture missing annotation channel");
		observedStages = 0;
		install([](const char* stage) noexcept { if (stage) ++observedStages; });
		const auto start = std::chrono::steady_clock::now();
		auto sample = graphics_backend::QueryGPUMemory(backend, detailed ? Mode::Detailed : Mode::Summary, phase);
		const auto elapsed = std::chrono::steady_clock::now() - start;
		install(nullptr);

		// One file per isolated tester process. Leave complete previous samples
		// readable even when the next test operation fails before returning.
		static std::ofstream out;
		if (!out.is_open())
		{
			out.exceptions(std::ios::failbit | std::ios::badbit);
			out.open(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
			out.imbue(std::locale::classic());
			out << '[';
		}
		else
		{
			out.seekp(-2, std::ios::end);
			out << ",\n";
		}
		Write(out, sample, phase, std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(), observedStages);
		out << "]\n" << std::flush;
		const auto* enabled = std::getenv("CASCADED_GPU_MEMORY_STATS");
		if (observedStages || (enabled && std::string_view(enabled) == "1" ?
			sample.status != Status::Ready || sample.backend != api || sample.phase != phase : sample.status != Status::Disabled))
			throw std::runtime_error("memory sample " + std::string(phase) + ": " + Name(sample.status) + " " + sample.reason);
		return sample;
	}
}
