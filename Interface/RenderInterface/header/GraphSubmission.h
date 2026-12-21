#pragma once
#include "Common.h"
#include <atomic>
#include <stdexcept>

namespace graphics_backend
{
	enum class GPUWaitStatus : uint8_t { Complete, Pending, Timeout, Invalid, DeviceLost, Failed };

	inline uint64_t NextGraphGeneration()
	{
		// Each backend owns a generation namespace, additionally scoped by owner.
		static std::atomic<uint64_t> next{1};
		auto value = next.load(std::memory_order_relaxed);
		for (;;)
		{
			if (value == UINT64_MAX) throw std::overflow_error("GPU generation exhausted");
			if (next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed)) return value;
		}
	}

	struct GPUFencePoint
	{
		EGPUQueueType queue;
		uint64_t value;
	};

	// One maximum per physical queue. Never take a maximum across queues.
	struct GPUCompletionSet
	{
		uintptr_t owner = 0;
		uint64_t generation = 0;
		uint64_t values[3]{};

		static constexpr size_t Index(EGPUQueueType queue)
		{
			switch (queue)
			{
			case EGPUQueueType::eDirect: return 0;
			case EGPUQueueType::eCompute: return 1;
			case EGPUQueueType::eCopy: return 2;
			default: throw std::invalid_argument("Invalid GPU timeline");
			}
		}
		uint64_t Value(EGPUQueueType queue) const { return values[Index(queue)]; }
		bool Empty() const { return !(values[0] || values[1] || values[2]); }

		void Add(GPUFencePoint point)
		{
			if (!point.value) return;
			if (point.value == UINT64_MAX) throw std::overflow_error("GPU fence exhausted");
			auto& value = values[Index(point.queue)];
			if (point.value > value) value = point.value;
		}

		void Merge(GPUCompletionSet const& other)
		{
			if (other.Empty()) return;
			if (!other.owner || !other.generation || (owner && owner != other.owner)
				|| (generation && generation != other.generation))
				throw std::invalid_argument("Incompatible GPU timelines");
			owner = other.owner;
			generation = other.generation;
			for (size_t i = 0; i < 3; ++i)
				if (other.values[i] > values[i]) values[i] = other.values[i];
		}
	};

	// Owned by the underlying allocation, never by a transient handle or view.
	// Access is serialized with queue admission. Publish only after signal success.
	class GPUResourceAccess
	{
		GPUCompletionSet writer;
		GPUCompletionSet readers;
	public:
		GPUCompletionSet Dependencies(bool writeOrTransition) const
		{
			auto required = writer;
			if (writeOrTransition) required.Merge(readers);
			return required;
		}

		void Publish(bool writeOrTransition, GPUCompletionSet const& use)
		{
			if (use.Empty()) return;
			if (writeOrTransition)
			{
				// This use must already depend on the old writer and all readers.
				writer = use;
				readers = {};
			}
			else readers.Merge(use);
		}

		void Clear() { *this = {}; }
	};

	enum class GraphStatus : uint8_t
	{
		Unknown, Empty, Rejected, Success, Partial, Failed, DeviceLost
	};

	enum class GraphError : uint8_t
	{
		None, Submit, Signal, Wait, Timeout, DeviceLost, Present, Acquire, Validation, Unknown, Recording
	};

	// Queue-independent view for ordinary submissions. Success means accepted,
	// not completed. A default constructed result carries no proof of submission.
	struct GraphExecutionOutcome
	{
		GraphStatus status = GraphStatus::Unknown;
		GraphError error = GraphError::None;
		uint32_t submissions = 0;
	};

	// A per-call snapshot. Completion here covers submitted commands only.
	// Presentation and resources with later readers have separate lifetimes.
	struct GraphSubmissionResult
	{
		GPUCompletionSet points;
		bool deferred = false;
		GraphStatus status = GraphStatus::Unknown;
		GraphError error = GraphError::None;
		uint32_t submissions = 0;
		uint32_t submittedMask = 0;
		uint32_t signaledMask = 0;
		uint32_t completedMask = 0;
		uint32_t presentAttempts = 0;
		uint32_t presentSuccesses = 0;

		GraphExecutionOutcome Outcome() const noexcept
		{
			return { status, error, submissions };
		}

		void Submitted(EGPUQueueType queue)
		{
			auto const bit = static_cast<uint32_t>(queue);
			++submissions;
			submittedMask |= bit;
			// A second submission to this queue invalidates the earlier proof.
			signaledMask &= ~bit;
			completedMask &= ~bit;
		}

		void Signaled(EGPUQueueType queue)
		{
			signaledMask |= submittedMask & static_cast<uint32_t>(queue);
		}

		void Completed(EGPUQueueType queue)
		{
			Signaled(queue);
			completedMask |= submittedMask & static_cast<uint32_t>(queue);
		}

		void Fail(GraphError reason)
		{
			if (error != GraphError::None && reason != GraphError::DeviceLost)
				return;
			error = reason;
			if (reason == GraphError::DeviceLost)
				status = GraphStatus::DeviceLost;
			else if (submissions)
				status = GraphStatus::Partial;
			else if (reason == GraphError::Unknown)
				status = GraphStatus::Unknown;
			else
				status = reason == GraphError::Validation ? GraphStatus::Rejected : GraphStatus::Failed;
		}

		bool Failed() const
		{
			return error != GraphError::None || status == GraphStatus::Rejected
				|| status == GraphStatus::Partial || status == GraphStatus::Failed
				|| status == GraphStatus::DeviceLost;
		}

		bool IsComplete() const
		{
			return status == GraphStatus::Success && !Failed()
				&& submittedMask != 0 && completedMask == submittedMask;
		}
	};
}
