#pragma once
#include "Common.h"

namespace graphics_backend
{
	enum class GraphStatus : uint8_t
	{
		Unknown, Empty, Rejected, Success, Partial, Failed, DeviceLost
	};

	enum class GraphError : uint8_t
	{
		None, Submit, Signal, Wait, Timeout, DeviceLost, Present, Acquire, Validation, Unknown
	};

	// A per-call snapshot. Completion here covers submitted commands only.
	// Presentation and resources with later readers have separate lifetimes.
	struct GraphSubmissionResult
	{
		GraphStatus status = GraphStatus::Unknown;
		GraphError error = GraphError::None;
		uint32_t submissions = 0;
		uint32_t submittedMask = 0;
		uint32_t signaledMask = 0;
		uint32_t completedMask = 0;
		uint32_t presentAttempts = 0;
		uint32_t presentSuccesses = 0;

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
