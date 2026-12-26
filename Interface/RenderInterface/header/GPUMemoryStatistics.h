#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace graphics_backend::gpu_memory
{
	// Byte counts describe overlapping views of a backend, never process residency.
	enum class Mode { Summary, Detailed };
	enum class Status { Unsupported, Disabled, Ready, Closing, Changed, Incomplete, Failed };
	enum class Purpose { Buffer, Texture, Graph, Upload, Readback, Other, External };
	using Measurement = std::optional<uint64_t>;

	struct Domain
	{
		std::string allocator, domain, source;
		uint64_t blocks = 0, capacity = 0, allocations = 0, allocated = 0;
		Measurement ranges, largest;
		std::string rangeReason;
		uint64_t freeBytes = 0;
	};

	struct Budget
	{
		// One system view per heap/segment. Not additive across allocators or instances.
		std::string domain, source;
		Measurement usage, budget;
		std::string reason;
	};

	struct Cycle
	{
		uint64_t sequence = 0, requests = 0, payload = 0, occupied = 0;
		uint64_t pagesUsed = 0, createdPages = 0, reusedPages = 0;
		uint64_t temporaryRequests = 0, temporaryBytes = 0, temporaryRequested = 0;
		uint64_t aliasBindings = 0, aliasAllocations = 0, aliasBytes = 0;
		uint64_t aliasVirtualBytes = 0, aliasRequested = 0, aliasUnknown = 0, aliasReusedBindings = 0, aliasUnreferenced = 0;
	};

	struct Context
	{
		uint64_t slot = 0, pages = 0, capacity = 0, temporaryBytes = 0;
		std::string state = "idle";
		Cycle current, previous;
		std::vector<uint64_t> retainedSlices;
		bool storageRetired = false; // Current cycle demand remains historical until the next acquisition.
	};

	struct PersistentSlice
	{
		uint64_t id, offset, bytes, reserved, stride, count, alignment; // Alignment in page units.
		bool pending;
	};

	struct PersistentPage
	{
		uint64_t id = 0, generation = 0, capacity = 0, allocated = 0, unit = 0;
		// A retained slice counts once even when referenced by several execution slots.
		uint64_t live = 0, pending = 0, free = 0, tail = 0, frozen = 0, largest = 0, padding = 0;
		bool sealed = false;
		std::vector<PersistentSlice> slices;
	};

	struct Group
	{
		Purpose purpose{};
		std::string source, domain, bucket, reason;
		Measurement alignment;
		bool direct = false;
		// Amounts sum only known terms. Denominators and omissions are explicit.
		uint64_t objects = 0, requested = 0, unknownRequests = 0, unattributed = 0;
		uint64_t allocations = 0, allocated = 0, dedicated = 0;
	};

	struct Events
	{
		Purpose purpose{};
		bool direct = false;
		std::string source;
		uint64_t created = 0, released = 0, requested = 0, unknownRequests = 0;
		uint64_t allocated = 0, unknownAllocations = 0;
	};

	struct Snapshot
	{
		static constexpr uint32_t Version = 1;
		Status status = Status::Unsupported;
		Mode mode = Mode::Summary;
		std::string backend, run, phase, reason;
		uint64_t instance = 0, generation = 0, sequence = 0;
		uint64_t detailedScans = 0;
		uint64_t bufferGeneration = 0;
		bool bufferPooling = false;
		std::vector<PersistentPage> persistentPages;
		std::vector<Group> groups;
		std::vector<Events> events;
		std::vector<Context> contexts;
		std::vector<Domain> domains;
		std::vector<Budget> budgets;
		std::vector<std::string> gaps;
	};

	// Optional native capability. The returned snapshot contains no GPU object or pointer.
	class Provider
	{
	public:
		virtual Snapshot CaptureMemory(Mode mode, std::string_view phase) noexcept = 0;
	protected:
		~Provider() = default;
	};
}
