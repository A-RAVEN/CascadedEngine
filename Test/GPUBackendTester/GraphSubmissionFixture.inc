	// Deterministic queue driver. Step is one observation of the current
	// signal state, so the test can withhold progress without scheduling races.
	struct GraphSubmissionFixture
	{
		static uint32_t Bit(EGPUQueueType queue) { return static_cast<uint32_t>(queue); }

		GraphSubmissionResult result;
		uint32_t attempts = 0;
		uint32_t rejectAttempt = 0;
		uint32_t paused = 0;
		uint32_t waits = 0;

		void Pause(EGPUQueueType queue) { paused |= Bit(queue); }
		void Resume(EGPUQueueType queue) { paused &= ~Bit(queue); }

		void Submit(EGPUQueueType queue, bool signal = true)
		{
			if (result.Failed()) return;
			if (++attempts == rejectAttempt)
			{
				result.Fail(GraphError::Submit);
				return;
			}
			result.status = GraphStatus::Success;
			result.Submitted(queue);
			if (signal)
			{
				result.Signaled(queue);
			}
			else
				result.Fail(GraphError::Signal);
		}

		void Step(EGPUQueueType queue, GraphError error = GraphError::None)
		{
			const auto bit = Bit(queue);
			if (!(result.signaledMask & bit) || (result.completedMask & bit)) return;
			++waits;
			if (error != GraphError::None)
				result.Fail(error);
			else if (!(paused & bit))
				result.Completed(queue);
		}

		void Drain(EGPUQueueType queue, uint32_t observationBudget)
		{
			const auto bit = Bit(queue);
			if (!(result.signaledMask & bit)) return;
			for (uint32_t observation = 0; observation < observationBudget; ++observation)
			{
				Step(queue);
				if (result.completedMask & bit) return;
			}
			result.Fail(GraphError::Timeout);
		}

		uint32_t RetainedQueues() const { return result.submittedMask & ~result.completedMask; }
	};

	void TestGraphSubmissionFixture(TestContext&)
	{
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		const auto directBit = GraphSubmissionFixture::Bit(direct);
		const auto computeBit = GraphSubmissionFixture::Bit(compute);
		auto require = [](bool ok, char const* expectation) {
			if (!ok) throw std::runtime_error(std::string("TestGraphSubmissionFixture: ") + expectation);
		};

		GraphSubmissionFixture paused;
		paused.Pause(compute);
		paused.Submit(direct);
		paused.Submit(compute);
		paused.Step(compute);
		paused.Step(direct);
		require(paused.result.completedMask == directBit && paused.RetainedQueues() == computeBit
			&& !paused.result.IsComplete(), "paused compute must retain resources while direct completes");
		paused.Resume(compute);
		paused.Step(compute);
		require(paused.result.IsComplete() && paused.RetainedQueues() == 0, "resumed compute must complete");
		paused.Submit(compute);
		require(paused.result.submissions == 3 && paused.RetainedQueues() == computeBit
			&& !paused.result.IsComplete(), "earlier signal cannot prove a later submit on the same queue");
		paused.Step(compute);
		require(paused.result.IsComplete(), "last submit must complete after a fresh signal");

		GraphSubmissionFixture rejected;
		rejected.rejectAttempt = 1;
		rejected.Submit(direct);
		rejected.Drain(direct, 2);
		require(rejected.result.status == GraphStatus::Failed && rejected.result.error == GraphError::Submit
			&& rejected.result.submissions == 0 && rejected.waits == 0 && rejected.RetainedQueues() == 0,
			"first submit rejection must leave no submitted work or fence wait");

		GraphSubmissionFixture prefix;
		prefix.rejectAttempt = 2;
		prefix.Submit(direct);
		prefix.Submit(compute);
		prefix.Submit(compute);
		prefix.Drain(compute, 2);
		require(prefix.attempts == 2 && prefix.waits == 0 && prefix.result.submissions == 1
			&& prefix.result.status == GraphStatus::Partial && prefix.result.error == GraphError::Submit
			&& prefix.RetainedQueues() == directBit, "rejected second submit must preserve prefix without replay or fake wait");
		prefix.Drain(direct, 2);
		require(prefix.waits == 1 && prefix.result.completedMask == directBit
			&& prefix.RetainedQueues() == 0 && !prefix.result.IsComplete(), "drained prefix must not turn a failed graph into success");

		GraphSubmissionFixture signalFailure;
		signalFailure.Submit(direct, false);
		signalFailure.Drain(direct, 2);
		require(signalFailure.waits == 0 && signalFailure.result.submissions == 1
			&& signalFailure.result.status == GraphStatus::Partial && signalFailure.result.error == GraphError::Signal
			&& signalFailure.RetainedQueues() == directBit, "executed work with failed signal must remain isolated without fence wait");

		GraphSubmissionFixture timeout;
		timeout.Pause(compute);
		timeout.Submit(compute);
		timeout.Drain(compute, 2);
		require(timeout.waits == 2 && timeout.result.error == GraphError::Timeout
			&& timeout.RetainedQueues() == computeBit, "paused queue must exhaust its wait budget and retain work");

		for (GraphError reason : { GraphError::Wait, GraphError::DeviceLost })
		{
			GraphSubmissionFixture failure;
			failure.Submit(direct);
			failure.Step(direct, reason);
			auto expected = reason == GraphError::DeviceLost ? GraphStatus::DeviceLost : GraphStatus::Partial;
			require(failure.result.status == expected && failure.result.error == reason
				&& failure.result.completedMask == 0 && failure.RetainedQueues() == directBit
				&& !failure.result.IsComplete(), "wait failure or device loss cannot prove completion");
		}
	}
