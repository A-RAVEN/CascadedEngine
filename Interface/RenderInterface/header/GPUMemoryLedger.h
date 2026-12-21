#pragma once

#include "GPUMemoryStatistics.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>
#include <utility>

namespace graphics_backend::gpu_memory
{
	inline bool Add(uint64_t& sum, uint64_t value) noexcept
	{
		if (value > UINT64_MAX - sum) return false;
		sum += value;
		return true;
	}

	inline Measurement Product(uint64_t count, uint64_t stride) noexcept
	{
		if (stride && count > UINT64_MAX / stride) return {};
		return count * stride;
	}

	inline std::optional<double> Utilization(uint64_t used, uint64_t capacity) noexcept
	{
		if (!capacity || used > capacity) return {};
		return static_cast<double>(used) / static_cast<double>(capacity);
	}

	// Backend-side observation only. The key never leaves the ledger. Nonzero keys
	// identify views of one physical allocation, zero denotes an independent allocation.
	struct Record
	{
		Purpose purpose{};
		Measurement requested, allocated, alignment;
		std::string source, domain;
		uint64_t objects = 1, allocationKey = 0;
		bool direct = false, dedicated = false;
		std::string reason;
	};

	namespace detail
	{
		struct Item
		{
			Record record;
			size_t event;
		};

		struct State
		{
			std::mutex lifetime, metadata;
			std::atomic<bool> closing{false}, failed{false};
			std::atomic<uint64_t> writers{}, revision{}, slot{}, cycle{}, sample{};
			uint64_t instance = 0, generation = 0, nextRecord = 0, scans = 0;
			std::string backend, run;
			std::map<uint64_t, Item> items;
			std::map<uint64_t, Context> contexts;
			std::vector<Events> events;

			uint64_t Next(std::atomic<uint64_t>& counter) noexcept
			{
				auto old = counter.load();
				while (old != UINT64_MAX)
					if (counter.compare_exchange_weak(old, old + 1)) return old + 1;
				failed = true;
				return 0;
			}
		};

		inline std::string Bucket(const Record& row)
		{
			if (row.purpose != Purpose::Buffer) return "other";
			if (!row.requested) return "unknown";
			for (uint64_t ceiling : {128, 256, 1024, 4096, 65536})
				if (*row.requested <= ceiling) return std::to_string(ceiling);
			return ">65536";
		}

		inline bool GroupRecords(const std::vector<Record>& rows, Snapshot& result)
		{
			// No physical amount is attributed to a single logical view of shared memory.
			std::map<uint64_t, const Record*> physical;
			for (const auto& row : rows)
			{
				if (row.source.empty() || row.domain.empty() || (row.alignment && !*row.alignment) ||
					(row.purpose == Purpose::External && row.allocated)) return false;
				if (!row.allocationKey) continue;
				auto [pos, inserted] = physical.emplace(row.allocationKey, &row);
				if (!inserted)
				{
					const auto& first = *pos->second;
					if (first.allocated != row.allocated || first.domain != row.domain ||
						first.direct != row.direct || first.purpose != row.purpose || first.source != row.source ||
						first.dedicated != row.dedicated) return false;
				}
			}
			using Key = std::tuple<Purpose, std::string, std::string, std::string, Measurement, bool, std::string>;
			std::map<Key, size_t> index;
			for (const auto& row : rows)
			{
				auto bucket = Bucket(row);
				auto [where, added] = index.try_emplace(
					Key{row.purpose, row.source, row.domain, bucket, row.alignment, row.direct, row.reason},
					result.groups.size());
				if (added) result.groups.push_back({row.purpose, row.source, row.domain, std::move(bucket),
					row.reason, row.alignment, row.direct});
				auto& group = result.groups[where->second];
				if (!Add(group.objects, row.objects)) return false;
				if (row.requested)
				{
					if (!Add(group.requested, *row.requested)) return false;
				}
				else if (!Add(group.unknownRequests, row.objects)) return false;
				if ((!row.allocated || row.allocationKey) && !Add(group.unattributed, row.objects)) return false;
				if (!row.allocated || (row.allocationKey && physical.at(row.allocationKey) != &row)) continue;
				if (!Add(group.allocations, 1) || !Add(group.allocated, *row.allocated) ||
					!Add(group.dedicated, row.dedicated ? 1 : 0)) return false;
			}
			return true;
		}

		inline bool CheckDomains(Snapshot& result)
		{
			std::set<std::pair<std::string, std::string>> seen;
			for (auto& d : result.domains)
			{
				if (d.allocator.empty() || d.domain.empty() || d.source.empty() ||
					!seen.emplace(d.allocator, d.domain).second || d.allocated > d.capacity) return false;
				// Each physical block and allocation consumes at least one byte.
				// An allocator may retain empty blocks after every allocation is freed.
				if ((!d.blocks != !d.capacity) || d.blocks > d.capacity ||
					(!d.allocations != !d.allocated) || d.allocations > d.allocated) return false;
				d.freeBytes = d.capacity - d.allocated;
				if (d.ranges.has_value() != d.largest.has_value()) return false;
				if (d.ranges)
				{
					if (result.mode != Mode::Detailed || *d.largest > d.freeBytes ||
						(!*d.ranges && *d.largest) || (*d.ranges && !*d.largest)) return false;
					if (*d.ranges && *d.ranges - 1 > d.freeBytes - *d.largest) return false;
				}
				else if (d.rangeReason.empty()) return false;
			}
			std::set<std::string> segments;
			for (const auto& b : result.budgets)
				if (b.domain.empty() || b.source.empty() || !segments.insert(b.domain).second ||
					((!b.usage || !b.budget) && b.reason.empty())) return false;
			return true;
		}
	}

	// Bracket the native operation AND its metadata change. Writers never acquire
	// the sampling gate. Nested scopes and concurrent writers are both permitted.
	class Mutation
	{
		std::shared_ptr<detail::State> state;
	public:
		explicit Mutation(std::shared_ptr<detail::State> s = {}) noexcept : state(std::move(s))
		{
			if (state && !state->Next(state->writers)) state.reset();
		}
		Mutation(const Mutation&) = delete;
		Mutation& operator=(const Mutation&) = delete;
		Mutation(Mutation&&) noexcept = default;
		~Mutation()
		{
			if (!state) return;
			state->Next(state->revision);
			--state->writers;
		}
	};

	// Tickets keep just the accounting data alive, never the backend or its allocator.
	class Receipt
	{
		friend class Ledger;
		std::shared_ptr<detail::State> state;
		uint64_t id = 0;
		Receipt(std::shared_ptr<detail::State> s, uint64_t key) noexcept : state(std::move(s)), id(key) {}
	public:
		Receipt() = default;
		Receipt(const Receipt&) = delete;
		Receipt& operator=(const Receipt&) = delete;
		Receipt(Receipt&&) noexcept = default;
		Receipt& operator=(Receipt&& other) noexcept
		{
			if (this != &other)
			{
				Reset();
				state = std::move(other.state);
				id = other.id;
			}
			return *this;
		}
		~Receipt() { Reset(); }
		Mutation Mutate() const noexcept { return Mutation(state); }
		void Reset() noexcept
		{
			auto s = std::move(state);
			if (!s) return;
			try
			{
				Mutation change(s);
				std::lock_guard lock(s->metadata);
				auto pos = s->items.find(id);
				if (pos == s->items.end()) { s->failed = true; return; }
				auto& events = s->events[pos->second.event];
				if (!Add(events.released, 1)) s->failed = true;
				s->items.erase(pos);
			}
			catch (...) { s->failed = true; }
		}
	};

	class Ledger
	{
		// Published once at backend initialization. Close does not invalidate a
		// reader's state. Reinitialization requires a new, quiescent lifetime.
		std::shared_ptr<detail::State> state;
		bool disabled = true, initFailed = false;
		std::atomic<bool> closed{false};

	public:
		Ledger() = default;
		Ledger(const Ledger&) = delete;
		Ledger& operator=(const Ledger&) = delete;
		~Ledger() { Close(); }

		void Open(std::string_view backend) noexcept
		{
			const char* enabled = std::getenv("CASCADED_GPU_MEMORY_STATS");
			const char* run = std::getenv("CASCADED_GPU_MEMORY_RUN");
			Open(backend, enabled && std::string_view(enabled) == "1", run ? run : "");
		}

		void Open(std::string_view backend, bool enabled, std::string_view run) noexcept
		{
			Close();
			state.reset();
			closed = false;
			disabled = !enabled;
			initFailed = false;
			if (disabled) return;
			try
			{
				auto s = std::make_shared<detail::State>();
				static std::atomic<uint64_t> generations{};
				s->generation = s->Next(generations);
				s->instance = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
				s->backend = backend;
				s->run = run.empty() ? std::to_string(s->instance) : std::string(run);
				state = std::move(s);
			}
			catch (...) { initFailed = true; }
		}

		void Close() noexcept
		{
			closed = true;
			if (!state) return;
			state->closing = true;
			// Drain a CPU-only reader before any allocator can be destroyed.
			std::lock_guard gate(state->lifetime);
		}
		bool Enabled() const noexcept { return !disabled && !closed && state && !state->failed; }
		void Fail() noexcept { if (state) state->failed = true; }
		Mutation Mutate() const noexcept { return Mutation(Enabled() ? state : nullptr); }
		uint64_t NextSlot() noexcept { return Enabled() ? state->Next(state->slot) : 0; }
		uint64_t NextCycle() noexcept { return Enabled() ? state->Next(state->cycle) : 0; }

		Receipt Track(Record record) noexcept
		{
			if (!Enabled()) return {};
			try
			{
				auto change = Mutate();
				auto& s = *state;
				std::lock_guard lock(s.metadata);
				auto event = std::find_if(s.events.begin(), s.events.end(), [&](const Events& e) {
					return e.purpose == record.purpose && e.direct == record.direct && e.source == record.source;
				});
				if (event == s.events.end())
				{
					s.events.push_back({record.purpose, record.direct, record.source});
					event = std::prev(s.events.end());
				}
				if (!Add(s.nextRecord, 1) || !Add(event->created, 1) ||
					!(record.requested ? Add(event->requested, *record.requested) : Add(event->unknownRequests, 1)) ||
					!(record.allocated ? Add(event->allocated, *record.allocated) : Add(event->unknownAllocations, 1)))
				{
					Fail();
					return {};
				}
				s.items.emplace(s.nextRecord, detail::Item{std::move(record), static_cast<size_t>(event - s.events.begin())});
				return Receipt(state, s.nextRecord);
			}
			catch (...) { Fail(); return {}; }
		}

		void SetContext(const Context& context) noexcept
		{
			if (!Enabled()) return;
			try
			{
				auto change = Mutate();
				std::lock_guard lock(state->metadata);
				if (!context.slot) { Fail(); return; }
				state->contexts[context.slot] = context;
			}
			catch (...) { Fail(); }
		}

		template<class Collect>
		Snapshot Capture(Mode mode, std::string_view phase, Collect&& collect) const noexcept
		{
			Snapshot result;
			result.mode = mode;
			if (closed) { result.status = Status::Closing; return result; }
			if (!state) { result.status = initFailed ? Status::Failed : Status::Disabled; return result; }
			try
			{
				auto& s = *state;
				result.phase = phase;
				result.backend = s.backend;
				result.instance = s.instance;
				result.run = s.run;
				result.generation = s.generation;
				result.sequence = s.Next(s.sample);
				std::unique_lock gate(s.lifetime, std::try_to_lock);
				if (closed || s.closing) { result.status = Status::Closing; return result; }
				const auto revision = s.revision.load();
				if (!gate || s.writers)
				{
					result.status = Status::Changed;
					result.reason = "sampling-or-mutation-in-progress";
					return result;
				}
				if (s.failed) { result.status = Status::Incomplete; result.reason = "ledger-failure"; return result; }
				std::vector<Record> rows;
				{
					std::lock_guard lock(s.metadata);
					rows.reserve(s.items.size());
					for (const auto& [key, item] : s.items) rows.push_back(item.record);
					for (const auto& [slot, context] : s.contexts) result.contexts.push_back(context);
					result.events = s.events;
				}
				// No metadata lock while calling native allocator APIs.
				result.status = Status::Ready;
				collect(result);
				if (closed || s.closing || s.writers || revision != s.revision)
				{
					result.status = closed || s.closing ? Status::Closing : Status::Changed;
					result.reason = "lifetime-or-resources-changed";
				}
				if (result.status != Status::Ready) return result;
				if (mode == Mode::Detailed && !Add(s.scans, 1)) s.failed = true;
				result.detailedScans = s.scans;
				if (s.failed) result.reason = "ledger-failure";
				else if (!detail::GroupRecords(rows, result)) result.reason = "invalid-records-or-overflow";
				else if (!detail::CheckDomains(result)) result.reason = "invalid-domains-or-overflow";
				if (!result.reason.empty()) result.status = Status::Incomplete;
			}
			catch (...) { result.status = Status::Failed; }
			return result;
		}
	};
}
