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

		GPUCompletionSet write{1, NextGraphGeneration()};
		write.Add({ compute, 42 });
		auto read = GPUCompletionSet{write.owner, write.generation};
		read.Add({ direct, 107 });
		read.Add({ direct, 105 });
		read.Add({ EGPUQueueType::eCopy, 0 });
		GPUResourceAccess shared;
		shared.Publish(true, write);
		shared.Publish(false, read);
		auto beforeRead = shared.Dependencies(false);
		require(beforeRead.Value(compute) == 42 && !beforeRead.Value(direct), "compatible reads depend only on producer");
		auto second = GPUCompletionSet{write.owner, write.generation};
		second.Add({ compute, 43 });
		shared.Publish(false, second);
		auto overwrite = shared.Dependencies(true);
		require(overwrite.Value(compute) == 43 && overwrite.Value(direct) == 107 &&
			!overwrite.Value(EGPUQueueType::eCopy), "write must join every reader on its own timeline");
		auto next = GPUCompletionSet{write.owner, write.generation};
		next.Add({ compute, 44 });
		shared.Publish(true, next);
		require(shared.Dependencies(true).Value(direct) == 0, "ordered write supersedes prior readers");
		auto wrong = next;
		wrong.generation = NextGraphGeneration();
		bool rejectedGeneration = false;
		try { next.Merge(wrong); } catch (std::invalid_argument const&) { rejectedGeneration = true; }
		require(rejectedGeneration, "different device generations must not merge");
		bool rejectedOverflow = false;
		try { next.Add({direct, UINT64_MAX}); } catch (std::overflow_error const&) { rejectedOverflow = true; }
		require(rejectedOverflow, "reserved value must never become a completion point");
		shared.Clear();
		require(shared.Dependencies(true).Empty(), "resource reuse must start without stale state");

		// These are queue counters, not elapsed times. Advance X while the
		// queue using Y is held back, and then complete the prior read of X.
		GPUResourceAccess x, y;
		x.Publish(true, write);
		y.Publish(true, read);
		GPUCompletionSet whole = write;
		whole.Merge(read);
		GPUCompletionSet observed{write.owner, write.generation};
		auto ready = [&](GPUCompletionSet const& use) {
			return use.owner == observed.owner && use.generation == observed.generation &&
				use.Value(compute) <= observed.Value(compute) && use.Value(direct) <= observed.Value(direct);
		};
		require(!ready(x.Dependencies(false)), "read cannot outrun producer");
		observed.Merge(write);
		require(ready(x.Dependencies(false)) && !ready(y.Dependencies(false)) && !ready(whole),
			"independent X reader can run before Y, but executor must stay alive");
		auto excessive = x.Dependencies(false);
		excessive.Merge(whole);
		require(!ready(excessive), "negative control: graph union must stall the independent reader");
		x.Publish(false, read);
		require(ready(x.Dependencies(false)) && !ready(x.Dependencies(true)),
			"read-before-write must defer waiting for the pending reader to the write");
		auto missing = x.Dependencies(true);
		missing.values[GPUCompletionSet::Index(direct)] = 0;
		require(ready(missing) && !ready(x.Dependencies(true)),
			"negative control: omitting the pending reader must expose a premature overwrite");
		observed.Merge(read);
		require(ready(x.Dependencies(true)) && ready(whole), "release the last reader and executor");
		std::cout << "[graph-fence] delayed Y: independent X ready, overwrite and executor held, both controls detected" << std::endl;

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

		auto projected = [&](GraphSubmissionResult const& result, GraphStatus status, GraphError error, uint32_t count) {
			auto const view = result.Outcome();
			require(view.status == status && view.error == error && view.submissions == count,
				"submission outcome lost status, error or accepted prefix");
		};
		projected({}, GraphStatus::Unknown, GraphError::None, 0);
		projected(rejected.result, GraphStatus::Failed, GraphError::Submit, 0);
		projected(prefix.result, GraphStatus::Partial, GraphError::Submit, 1);
		projected(signalFailure.result, GraphStatus::Partial, GraphError::Signal, 1);
		projected(timeout.result, GraphStatus::Partial, GraphError::Timeout, 1);
		GraphSubmissionResult recording;
		recording.Fail(GraphError::Recording);
		projected(recording, GraphStatus::Failed, GraphError::Recording, 0);
		GraphSubmissionResult uncertain;
		uncertain.Fail(GraphError::Unknown);
		projected(uncertain, GraphStatus::Unknown, GraphError::Unknown, 0);
		for (GraphError reason : { GraphError::Wait, GraphError::DeviceLost })
		{
			GraphSubmissionFixture failure;
			failure.Submit(direct);
			failure.Step(direct, reason);
			auto expected = reason == GraphError::DeviceLost ? GraphStatus::DeviceLost : GraphStatus::Partial;
			projected(failure.result, expected, reason, 1);
			require(failure.result.status == expected && failure.result.error == reason
				&& failure.result.completedMask == 0 && failure.RetainedQueues() == directBit
				&& !failure.result.IsComplete(), "wait failure or device loss cannot prove completion");
		}
	}
