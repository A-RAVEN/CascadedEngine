namespace pooled_buffer_test
{
	using Record = std::array<uint32_t, 20>;
	using Buffer = castl::shared_ptr<GPUBuffer>;
	using Graph = castl::shared_ptr<GPUGraph>;
	static_assert(sizeof(Record) == 80);
	constexpr auto inputUsage = EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst;
	constexpr auto outputUsage = inputUsage | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc;
	constexpr auto direct = EGPUQueueType::eDirect;
	constexpr auto compute = EGPUQueueType::eCompute;
	constexpr uint64_t deadline = 10'000'000'000ull;
	constexpr size_t slotsPerPage = 65536 / sizeof(Record);
	using GateAction = bool (*)(CRenderBackend*, int) noexcept;

	void Require(bool pass, std::string const& reason)
	{
		if (!pass) throw std::runtime_error("Pooled buffers: " + reason);
	}

	void Object(std::string_view name, Buffer const& buffer, uint64_t count, uint64_t stride, EBufferUsageFlags usage)
	{
		Require(buffer && buffer->GetDescriptor() == GPUBufferDescriptor::Create(count, stride) &&
			ResourceOwnership(*buffer).Usage() == usage, std::string(name) + ": wrong descriptor or usage");
		auto const label = std::string(name);
		buffer->SetName(label.c_str());
		std::cout << "[gs-pool] object=" << name << " obj=" << reinterpret_cast<uintptr_t>(buffer.get())
			<< " count=" << count << " stride=" << stride
			<< " usage=" << static_cast<EBufferUsageFlags::MaskType>(usage) << std::endl;
	}

	Buffer Input(CRenderBackend& backend)
	{
		auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, sizeof(Record)), inputUsage);
		Require(bool(buffer), "eligible buffer allocation failed");
		return buffer;
	}

	Record Series(uint32_t base)
	{
		Record words;
		for (size_t i = 0; i < words.size(); ++i) words[i] = base + static_cast<uint32_t>(i);
		return words;
	}

	Record Add(Record value, uint32_t bias)
	{
		for (auto& word : value) word += bias;
		return value;
	}

	struct Fixture
	{
		CRenderBackend& backend;
		TaskScheduler* scheduler;

		GraphSubmissionResult Submit(char const* label, Graph graph, GraphError expected = GraphError::None) const
		{
			auto const identity = reinterpret_cast<uintptr_t>(graph.get());
			auto const result = ExecuteGraphDeferred(backend, scheduler, graph);
			graph.reset();
			std::cout << "[gs-pool] result=" << label << " graph=" << identity
				<< " status=" << int(result.status) << " error=" << int(result.error)
				<< " submissions=" << result.submissions << " deferred=" << result.deferred
				<< " direct=" << result.points.Value(direct) << " compute=" << result.points.Value(compute)
				<< " submitted=" << result.submittedMask << " signaled=" << result.signaledMask
				<< " completed=" << result.completedMask << std::endl;
			Require(!result.presentAttempts && !result.presentSuccesses && result.error == expected,
				std::string(label) + ": unexpected presentation or graph error");
			if (expected == GraphError::None)
				Require(result.status == GraphStatus::Success && result.deferred && result.submissions &&
					!result.points.Empty() && result.submittedMask == result.signaledMask,
					std::string(label) + ": missing deferred execution");
			else if (expected == GraphError::Recording)
				Require(result.status == GraphStatus::Failed && !result.submissions && !result.submittedMask &&
					!result.signaledMask && !result.completedMask && result.points.Empty(),
					std::string(label) + ": invalid graph escaped preflight");
			else if (expected == GraphError::Signal)
				Require(result.status == GraphStatus::Partial && result.submissions >= 2 &&
					result.submittedMask == (static_cast<uint32_t>(direct) | static_cast<uint32_t>(compute)) &&
					result.signaledMask == static_cast<uint32_t>(compute) &&
					!(result.completedMask & static_cast<uint32_t>(direct)) &&
					!result.points.Value(direct) && result.points.Value(compute),
					std::string(label) + ": unproven execution reported a completion point");
			return result;
		}

		void Poll(char const* label, GPUCompletionSet const& points, uint64_t timeout, GPUWaitStatus expected) const
		{
			Require(!points.Empty(), std::string(label) + ": missing actual completion points");
			auto const status = WaitGraphPoints(backend, points, timeout);
			std::cout << "[gs-pool] poll=" << label << " status=" << int(status)
				<< " direct=" << points.Value(direct) << " compute=" << points.Value(compute) << std::endl;
			Require(status == expected, std::string(label) + ": unexpected completion status");
		}

		void Done(char const* label, GraphSubmissionResult const& result) const
		{
			Poll(label, result.points, deadline, GPUWaitStatus::Complete);
		}

		template<size_t count>
		void Read(char const* label, Buffer const& buffer, std::array<Record, count> const& expected) const
		{
			std::array<Record, count> actual{};
			auto token = backend.Readback(BufferHandle(buffer),
				{reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)});
			Require(bool(token), std::string(label) + ": direct readback rejected");
			token->Wait();
			Require(token->IsReady(), std::string(label) + ": direct readback incomplete");
			std::cout << "[gs-pool] readback=" << label;
			for (auto const& record : actual)
				for (auto word : record) std::cout << ' ' << word;
			std::cout << std::endl;
			Require(actual == expected, std::string(label) + ": readback mismatch");
		}

		void Read(char const* label, Buffer const& buffer, Record const& expected) const
		{
			Read(label, buffer, std::array<Record, 1>{expected});
		}

		Graph Upload(Buffer const& buffer, Record const& data) const
		{
			auto graph = backend.CreateRecordingGraph();
			graph->ScheduleData(BufferHandle(buffer), data);
			return graph;
		}

		castl::shared_ptr<ShaderStruct> ReadParams() const
		{
			auto block = backend.CreateShaderStruct(CANAME("PooledReadParams"));
			Require(bool(block), "missing PooledReadParams");
			return block;
		}

		void Dispatch(GPUGraph& graph, bool async, cacore::PathHash const& shader, char const* entry, cacore::NameHash const& name,
			castl::shared_ptr<ShaderStruct> const& block) const
		{
			auto batch = ComputeBatch::New(async);
			batch.Dispatch({shader}, entry, 1, 1, 1, {{name, block}});
			graph.Comp(batch);
		}

		void CopyRecord(GPUGraph& graph, bool async, Buffer const& input, Buffer const& output,
			uint32_t destination, uint32_t bias) const
		{
			auto block = ReadParams();
			block->SetBuffer(CANAME("source"), BufferHandle(input)).SetBuffer(CANAME("target"), BufferHandle(output))
				.SetValue(CANAME("destination"), destination).SetValue(CANAME("bias"), bias);
			Dispatch(graph, async, CAPATH("Shaders/Test/TestPooledBuffers"), "readPooledRecord", CANAME("readParams"), block);
		}

		void CopyAsyncRecord(GPUGraph& graph, Buffer const& input, Buffer const& output, char const* entry) const
		{
			auto block = backend.CreateShaderStruct(CANAME("PooledAsyncParams"));
			Require(bool(block), "missing PooledAsyncParams");
			block->SetBuffer(CANAME("source"), BufferHandle(input)).SetBuffer(CANAME("target"), BufferHandle(output));
			Dispatch(graph, true, CAPATH("Shaders/Test/TestPooledAsync"), entry, CANAME("asyncParams"), block);
		}

		void Sample(std::string_view label) const
		{
			Require(gpu_memory_test::Sample(backend, label).status == gpu_memory_test::Status::Ready,
				"missing enabled memory statistics");
		}
	};

	struct Gate
	{
		CRenderBackend& backend;
		GateAction action;
		std::atomic<bool> releaseRequested{false};
		std::thread watchdog;
		bool armed = false;
		bool released = false;
		bool timedOut = false;

		void Arm(EGPUQueueType queue)
		{
			armed = action(&backend, queue == compute ? 3 : 0);
			Require(armed, "native queue gate could not arm");
			auto const limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			watchdog = std::thread([this, limit] {
				while (!releaseRequested.load() && std::chrono::steady_clock::now() < limit)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				timedOut = !releaseRequested.load();
				released = action(&backend, 1);
			});
		}

		void Open()
		{
			releaseRequested.store(true);
			watchdog.join();
			Require(released && !timedOut, "queue gate missed its independent release deadline");
		}

		void Close()
		{
			Require(action(&backend, 2), "completed queue gate could not close");
			armed = false;
		}

		~Gate()
		{
			if (!armed) return;
			releaseRequested.store(true);
			if (watchdog.joinable()) watchdog.join();
			if (!released) released = action(&backend, 1);
			try
			{
				if (released) { backend.WaitIdle(); action(&backend, 2); }
			}
			catch (...) {}
		}
	};

#include "BufferReplay.inc"
#ifdef CA_SHADER_LIFETIME_PROBES
	void Concurrent(Fixture const& fixture)
	{
		constexpr size_t workers = 4;
		constexpr size_t records = 32;
		std::array<std::array<Buffer, records>, workers> held;
		std::array<std::exception_ptr, workers> errors;
		std::atomic<bool> start{false};
		std::array<std::jthread, workers> threads;
		for (size_t thread = 0; thread < workers; ++thread)
		{
			threads[thread] = std::jthread([&, thread](std::stop_token stop) {
				while (!start.load() && !stop.stop_requested()) std::this_thread::yield();
				if (stop.stop_requested()) return;
				try
				{
					for (auto& buffer : held[thread]) buffer = Input(fixture.backend);
					for (size_t slot = 0; slot < records; slot += 2)
					{
						held[thread][slot].reset();
						held[thread][slot] = Input(fixture.backend);
					}
				}
				catch (...) { errors[thread] = std::current_exception(); }
			});
		}
		start.store(true);
		for (auto& thread : threads) thread.join();
		for (auto const& error : errors)
			if (error) std::rethrow_exception(error);
		std::set<GPUBuffer const*> identities;
		for (size_t thread = 0; thread < workers; ++thread)
			for (size_t slot = 0; slot < records; ++slot)
			{
				auto const& buffer = held[thread][slot];
				Require(identities.insert(buffer.get()).second, "parallel live object identity collision");
				Object("T" + std::to_string(thread) + "_" + std::to_string(slot), buffer, 1, sizeof(Record), inputUsage);
			}
		fixture.Sample("concurrent-held");
		for (auto& set : held)
			for (auto& buffer : set) buffer.reset();
		fixture.Sample("concurrent-cleared");
	}

	void RunGated(Fixture const& fixture, GateAction action, bool pooled, bool split, Buffer& a, ShaderBuffer<Record> const& typed,
		Buffer const& c, Buffer const& w1, Buffer const& w2, Record const& aValue, Record const& bValue,
		Record const& cValue, Record const& bNew)
	{
		auto& backend = fixture.backend;
		auto const b = typed.Resource();
		auto prepare = backend.CreateRecordingGraph();
		fixture.CopyRecord(*prepare, false, b, w1, 0, 0);
		fixture.CopyRecord(*prepare, false, c, w1, 1, 0);
		fixture.CopyRecord(*prepare, true, a, w2, 0, 0);
		auto const mapping = fixture.Submit("prepare", std::move(prepare));
		fixture.Done("prepare", mapping);
		backend.WaitIdle();
		bool const separateCompute = mapping.points.Value(compute) != 0;
		std::cout << "[gs-pool] separate_compute=" << separateCompute << std::endl;

		auto readers = backend.CreateRecordingGraph();
		// C and B both write W1. Recording C first separates B from A by a batch.
		if (split) fixture.CopyRecord(*readers, false, c, w1, 1, 2000);
		fixture.CopyRecord(*readers, false, b, w1, 0, 1000);
		if (!split) fixture.CopyRecord(*readers, false, c, w1, 1, 2000);
		fixture.CopyAsyncRecord(*readers, a, w2, "gatedReader");
		auto overwrite = backend.CreateRecordingGraph();
		overwrite->ScheduleData(typed, std::span<Record const>(&bNew, 1));
		castl::weak_ptr<GPUBuffer> oldA(a);
		Gate gate{backend, action};
		gate.Arm(separateCompute ? compute : direct);
		auto const readResult = fixture.Submit("readers", std::move(readers));
		auto const writeResult = fixture.Submit("overwrite", std::move(overwrite));
		auto queuePoint = [](GPUCompletionSet const& all, EGPUQueueType queue) {
			GPUCompletionSet result{all.owner, all.generation};
			result.Add({queue, all.Value(queue)});
			return result;
		};
		fixture.Poll("direct_reader", queuePoint(readResult.points, direct),
			separateCompute ? 2'000'000'000ull : 0, separateCompute ? GPUWaitStatus::Complete : GPUWaitStatus::Pending);
		if (separateCompute)
			fixture.Poll("compute_reader", queuePoint(readResult.points, compute), 0, GPUWaitStatus::Pending);
		bool const canWriteWhileBlocked = separateCompute && !pooled;
		fixture.Poll("direct_overwrite", queuePoint(writeResult.points, direct),
			canWriteWhileBlocked ? 2'000'000'000ull : 0, canWriteWhileBlocked ? GPUWaitStatus::Complete : GPUWaitStatus::Pending);
		a.reset();
		Require(!oldA.expired(), "pending graph lost the last A reference");
		std::cout << "[gs-pool] pending_alive=1" << std::endl;
		fixture.Sample("pending");
		auto intruder = Input(backend);
		Object("pending_new", intruder, 1, sizeof(Record), inputUsage);
		gate.Open();
		fixture.Done("readers", readResult);
		fixture.Done("overwrite", writeResult);
		Require(!oldA.expired(), "completion poll unexpectedly collected the execution slot");
		std::cout << "[gs-pool] completed_alive=1" << std::endl;
		fixture.Sample("completed");
		intruder.reset();
		backend.WaitIdle();
		gate.Close();
		Require(oldA.expired(), "retired graph still owns A");
		std::cout << "[gs-pool] retired_expired=1" << std::endl;
		fixture.Sample("retired");
		auto replacement = Input(backend);
		Object("replacement", replacement, 1, sizeof(Record), inputUsage);
		fixture.Sample("reused");

		fixture.Read("gated_W1", w1, std::array{Add(bValue, 1000), Add(cValue, 2000)});
		fixture.Read("gated_W2", w2, Add(aValue, 3000));
		// Reuse immediately after retirement with the prior page state still published.
		auto const value = Series(1900);
		fixture.Done("reuse_upload", fixture.Submit("reuse_upload", fixture.Upload(replacement, value)));
		auto reuse = backend.CreateRecordingGraph();
		fixture.CopyRecord(*reuse, true, replacement, w2, 0, 80);
		fixture.Done("reuse_read", fixture.Submit("reuse_read", std::move(reuse)));
		fixture.Read("replacement", replacement, value);
		fixture.Read("reuse_W2", w2, Add(value, 80));
		fixture.Read("neighbor_B", b, bNew);
		fixture.Read("neighbor_C", c, cValue);
		if (split)
		{
			auto tail = backend.CreateRecordingGraph();
			fixture.CopyRecord(*tail, false, c, w1, 1, 5000);
			fixture.CopyRecord(*tail, false, b, w1, 0, 4000);
			fixture.CopyAsyncRecord(*tail, replacement, w2, "tailReader");
			auto const updated = Series(7100);
			tail->ScheduleData(typed, std::span<Record const>(&updated, 1));
			fixture.Done("tail", fixture.Submit("tail", std::move(tail)));
			fixture.Read("tail_W1", w1, std::array{Add(bNew, 4000), Add(cValue, 5000)});
			fixture.Read("tail_W2", w2, Add(value, 6000));
			fixture.Read("tail_A", replacement, value);
			fixture.Read("tail_B", b, updated);
			fixture.Read("tail_C", c, cValue);
		}
	}

	void RunQueues(Fixture const& fixture, GateAction action, bool pooled, bool split)
	{
		auto& backend = fixture.backend;
		fixture.Sample("baseline");
		std::vector<Buffer> fillers;
		if (pooled) fillers.push_back(Input(backend));
		auto a = Input(backend);
		Object("A", a, 1, sizeof(Record), inputUsage);
		auto initial = backend.CreateRecordingGraph();
		auto aValue = Series(100);
		auto const bValue = Series(200);
		auto const cValue = Series(600);
		auto const bNew = Series(900);
		std::optional<ShaderBuffer<Record>> typed(
			ShaderBuffer<Record>::Create(backend, fixture.ReadParams(), "source", 1,
				[](std::span<Record const> records, std::span<unsigned char> bytes) {
					Require(records.size() == 1 && bytes.size() == sizeof(Record), "bad typed writer extent");
					std::memcpy(bytes.data(), records.data(), bytes.size());
				}));
		auto b = typed->Resource();
		Require(typed->Stride() == sizeof(Record), "reflection returned wrong stride");
		Object("B", b, 1, sizeof(Record), inputUsage);
		initial->ScheduleData(BufferHandle(a), aValue);
		initial->ScheduleData(*typed, std::span<Record const>(&bValue, 1));
		if (pooled)
			while (fillers.size() < slotsPerPage - 2) fillers.push_back(Input(backend));
		auto c = Input(backend);
		Object("C", c, 1, sizeof(Record), inputUsage);
		if (pooled)
			while (fillers.size() < 2 * slotsPerPage - 5) fillers.push_back(Input(backend));
		auto w1 = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(2, sizeof(Record)), outputUsage);
		auto w2 = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, sizeof(Record)), outputUsage);
		Object("W1", w1, 2, sizeof(Record), outputUsage);
		Object("W2", w2, 1, sizeof(Record), outputUsage);
		auto extra = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, sizeof(Record)), inputUsage | EBufferUsage::eDataSrc);
		auto larger = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(2, sizeof(Record)), inputUsage);
		Object("extra-usage", extra, 1, sizeof(Record), inputUsage | EBufferUsage::eDataSrc);
		Object("larger", larger, 2, sizeof(Record), inputUsage);
		fixture.Sample("initial-held");
		initial->ScheduleData(BufferHandle(c), cValue);
		fixture.Done("initial", fixture.Submit("initial", std::move(initial)));

		auto partial = backend.CreateRecordingGraph();
		aValue[3] = 701;
		partial->ScheduleData(BufferHandle(a), &aValue[3], sizeof(uint32_t), 12);
		fixture.Done("partial", fixture.Submit("partial", std::move(partial)));
		auto outOfBounds = backend.CreateRecordingGraph();
		std::array<uint8_t, 2> const bad{0xE1, 0xF2};
		outOfBounds->ScheduleData(BufferHandle(a), bad.data(), bad.size(), 79);
		fixture.Submit("bounds", std::move(outOfBounds), GraphError::Recording);
		bool misuseRejected = false;
		try
		{
			auto invalid = fixture.ReadParams();
			invalid->SetBuffer(CANAME("source"), BufferHandle(b)).SetBuffer(CANAME("target"), BufferHandle(a));
		}
		catch (std::invalid_argument const&) { misuseRejected = true; }
		Require(misuseRejected, "a copy destination was accepted as a shader-writing target");
		std::cout << "[gs-pool] uav_rejected=1" << std::endl;
		fixture.Read("partial_A", a, aValue);
		fixture.Read("partial_B", b, bValue);
		fixture.Read("partial_C", c, cValue);

		auto dualRead = backend.CreateRecordingGraph();
		{
			auto block = backend.CreateShaderStruct(CANAME("PooledDualReadParams"));
			Require(bool(block), "missing PooledDualReadParams");
			block->SetBuffer(CANAME("left"), BufferHandle(a)).SetBuffer(CANAME("right"), BufferHandle(b))
				.SetBuffer(CANAME("target"), BufferHandle(w1));
			fixture.Dispatch(*dualRead, false, CAPATH("Shaders/Test/TestPooledDualRead"),
				"readTwoPooledRecords", CANAME("dualReadParams"), block);
			fixture.CopyRecord(*dualRead, false, a, w1, 1, 50);
		}
		fixture.Done("dual_read", fixture.Submit("dual_read", std::move(dualRead)));
		Record sum = aValue;
		for (size_t i = 0; i < sum.size(); ++i) sum[i] += bValue[i];
		fixture.Read("dual_read_W1", w1, std::array{sum, Add(aValue, 50)});

		auto dualWrite = backend.CreateRecordingGraph();
		{
			auto block = backend.CreateShaderStruct(CANAME("PooledDualWriteParams"));
			Require(bool(block), "missing PooledDualWriteParams");
			block->SetBuffer(CANAME("first"), BufferHandle(w1)).SetBuffer(CANAME("second"), BufferHandle(w2));
			fixture.Dispatch(*dualWrite, false, CAPATH("Shaders/Test/TestPooledDualWrite"),
				"writeTwoPooledWitnesses", CANAME("dualWriteParams"), block);
		}
		fixture.Done("dual_write", fixture.Submit("dual_write", std::move(dualWrite)));
		fixture.Read("dual_write_W1", w1, std::array{Series(3000), Add(aValue, 50)});
		fixture.Read("dual_write_W2", w2, Series(4000));
		fixture.Read("shader_neighbor_B", b, bValue);
		RunGated(fixture, action, pooled, split, a, *typed, c, w1, w2, aValue, bValue, cValue, bNew);
		typed.reset();
		b.reset();
		c.reset();
		larger.reset();
		fillers.clear();
		backend.WaitIdle();
		fixture.Sample("cleared");
		if (pooled) Concurrent(fixture);
	}

#include "MixedPagesTest.inc"

	void RunNativeErrors(Fixture const& fixture)
	{
		fixture.Sample("baseline");
		auto check = [&](char const* label, uint64_t count, uint64_t stride) {
			auto const desc = GPUBufferDescriptor::Create(count, stride);
			for (int trial = 0; trial < 2; ++trial)
			{
				std::cout << "[gs-pool] intent=" << label << " count=" << count << " stride=" << stride
					<< " usage=" << static_cast<EBufferUsageFlags::MaskType>(inputUsage) << std::endl;
				Buffer buffer;
				try { buffer = fixture.backend.CreateGPUBuffer(desc, inputUsage); }
				catch (std::runtime_error const&)
				{
					if (trial != 0) throw;
					std::cout << "[gs-pool] caught=" << label << std::endl;
					fixture.Sample(std::string(label) + "-failed");
					continue;
				}
				Require(trial == 1, "native error swallowed");
				Object(label, buffer, count, stride, inputUsage);
				fixture.Sample(std::string(label) + "-held");
			}
			fixture.Sample(std::string(label) + "-released");
		};
		check("shared", 3, 24);
		check("dedicated", 8193, 4);
	}

	void RunGrowth(Fixture const& fixture)
	{
		fixture.Sample("baseline");
		auto fallback = Input(fixture.backend);
		Object("fallback", fallback, 1, sizeof(Record), inputUsage);
		fixture.Sample("fallback");
		auto next = Input(fixture.backend);
		Object("growth_retry", next, 1, sizeof(Record), inputUsage);
		fixture.Sample("growth-retry");
		auto const firstWords = Series(1100);
		auto const nextWords = Series(2100);
		auto init = fixture.Upload(fallback, firstWords);
		init->ScheduleData(BufferHandle(next), nextWords);
		fixture.Done("growth", fixture.Submit("growth", std::move(init)));
		fixture.Read("fallback", fallback, firstWords);
		fixture.Read("growth_retry", next, nextWords);
		fallback.reset();
		next.reset();
		fixture.backend.WaitIdle();
		fixture.Sample("cleared");
	}

	void RunSignal(Fixture const& fixture, HMODULE module)
	{
		auto const arm = reinterpret_cast<unsigned (*)(unsigned) noexcept>(GetProcAddress(module, "TestGraphSyncFault"));
		Require(arm != nullptr, "missing signal fault injection");
		auto a = Input(fixture.backend);
		auto neighbor = Input(fixture.backend);
		Object("fault_A", a, 1, sizeof(Record), inputUsage);
		Object("fault_neighbor", neighbor, 1, sizeof(Record), inputUsage);
		auto output = fixture.backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, sizeof(Record)), outputUsage);
		Object("fault_out", output, 1, sizeof(Record), outputUsage);
		fixture.Done("fault_init", fixture.Submit("fault_init", fixture.Upload(a, Series(1200))));
		fixture.backend.WaitIdle();
		auto failed = fixture.backend.CreateRecordingGraph();
		fixture.CopyRecord(*failed, true, a, output, 0, 1);
		auto const update = Series(1300);
		failed->ScheduleData(BufferHandle(neighbor), update);
		castl::weak_ptr<GPUBuffer> old(a);
		arm(3);
		auto const partial = fixture.Submit("signal", std::move(failed), GraphError::Signal);
		Require(arm(0) == 3, "planned signal fault did not fire");
		fixture.Done("signal_prefix", partial);
		a.reset();
		Require(!old.expired(), "unknown work released its buffer early");
		fixture.Sample("signal-unknown");
		auto next = Input(fixture.backend);
		Object("after_signal", next, 1, sizeof(Record), inputUsage);
		fixture.Sample("signal-new");
		fixture.backend.Release();
		Require(old.expired(), "shutdown left the quarantined graph alive");
		std::cout << "[gs-pool] signal_shutdown=1" << std::endl;
		neighbor.reset();
		next.reset();
	}

	void RunReadbackFailure(Fixture const& fixture, bool waitStage)
	{
		auto neighbor = Input(fixture.backend);
		auto a = Input(fixture.backend);
		Object("readback_B", neighbor, 1, sizeof(Record), inputUsage);
		Object("readback_A", a, 1, sizeof(Record), inputUsage);
		fixture.Done("readback_init", fixture.Submit("readback_init", fixture.Upload(a, Series(3200))));
		fixture.backend.WaitIdle();
		fixture.Sample("before-readback");
		castl::weak_ptr<GPUBuffer> old(a);
		Record sentinel{};
		sentinel.fill(0xCCCCCCCC);
		auto actual = sentinel;
		auto token = fixture.backend.Readback(BufferHandle(a),
			{reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)});
		if (waitStage)
		{
			Require(bool(token) && actual == sentinel, "async readback-wait did not return pending token");
			token->Wait();
			Require(!token->IsReady() && actual == sentinel, "readback wait failure exposed unconfirmed data");
			token.reset();
		}
		else
		{
			Require(!token && actual == sentinel, "readback failure exposed unconfirmed data");
		}
		a.reset();
		Require(!old.expired(), "lost the source of an unconfirmed readback");
		std::cout << "[gs-pool] readback_null=1 unchanged_bytes=" << sizeof(actual) << " held=1" << std::endl;
		auto next = Input(fixture.backend);
		Object("readback_new", next, 1, sizeof(Record), inputUsage);
		fixture.Sample("held-readback");
		fixture.backend.Release();
		Require(old.expired(), "readback source remained held after shutdown drain");
		std::cout << "[gs-pool] readback_shutdown=1" << std::endl;
	}

	void RunRebuild(TestContext& ctx, Fixture const& fixture, HMODULE module)
	{
		using NewBackend = CRenderBackend* (*)(cacore::IModuleManager*, CRenderBackend*) noexcept;
		auto const makeBackend = reinterpret_cast<NewBackend>(GetProcAddress(module, "TestFreshViewBackend"));
		Require(makeBackend != nullptr, "missing fresh backend fixture");
		auto old = Input(fixture.backend);
		Object("old", old, 1, sizeof(Record), inputUsage);
		castl::weak_ptr<GPUBuffer> witness(old);
		fixture.backend.Release();
		Require(!witness.expired(), "shutdown invalidated a held wrapper");
		std::cout << "[gs-pool] old_alive=1" << std::endl;
		auto dispose = [makeBackend](CRenderBackend* backend) { makeBackend(nullptr, backend); };
		std::unique_ptr<CRenderBackend, decltype(dispose)> next(makeBackend(ctx.pModuleManager, nullptr), dispose);
		Require(bool(next), "fresh backend initialization failed");
		Record foreignData{};
		Require(!next->Readback(BufferHandle(old), {reinterpret_cast<uint8_t*>(foreignData.data()), sizeof(foreignData)}),
			"fresh backend accepted old ownership");
		std::cout << "[gs-pool] old_foreign=1" << std::endl;
		old.reset();
		Require(witness.expired(), "released old wrapper stayed alive");
		std::cout << "[gs-pool] old_expired=1" << std::endl;

		Fixture const rebuilt{*next, fixture.scheduler};
		auto fresh = Input(*next);
		Object("fresh", fresh, 1, sizeof(Record), inputUsage);
		auto const value = Series(3100);
		rebuilt.Done("fresh", rebuilt.Submit("fresh", rebuilt.Upload(fresh, value)));
		rebuilt.Read("fresh", fresh, value);
		fresh.reset();
		next->WaitIdle();
	}
#endif
}

#ifdef CA_SHADER_LIFETIME_PROBES
void TestPooledBuffers(TestContext& ctx, std::string_view mode)
{
	using namespace pooled_buffer_test;
	Require(ctx.backendName == "d3d12" && ctx.headlessFrames > 0, "requires isolated headless D3D12");
	auto const module = GetModuleHandleA("D3D12RenderBackend.dll");
	using BufferInfo = uint64_t (*)(CRenderBackend*, GPUBuffer const*, unsigned) noexcept;
	auto const bufferInfo = reinterpret_cast<BufferInfo>(GetProcAddress(module, "TestPersistentBufferInfo"));
	Require(bufferInfo != nullptr, "missing actual buffer policy probe");
	auto const enabled = bufferInfo(ctx.pGPUBackend, nullptr, 0);
	auto const tightAlignment = bufferInfo(ctx.pGPUBackend, nullptr, 1);
	Require(enabled == uint64_t(mode != "exclusive") && !tightAlignment, "unexpected pooling or alignment policy");
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Fixture const fixture{*ctx.pGPUBackend, scheduler.get()};
	std::cout << "[gs-pool] case=" << mode << std::endl;
	std::cout << "[gs-pool] enabled=" << enabled << " tight_alignment=" << tightAlignment << std::endl;
	if (mode == "native") RunNativeErrors(fixture);
	else if (mode == "mixed") RunMixed(fixture);
	else if (mode == "growth") RunGrowth(fixture);
	else if (mode == "signal") RunSignal(fixture, module);
	else if (mode == "readback-signal" || mode == "readback-wait") RunReadbackFailure(fixture, mode == "readback-wait");
	else if (mode == "rebuild") RunRebuild(ctx, fixture, module);
	else
	{
		Require(mode == "pooled" || mode == "exclusive" || mode == "split", "unknown fixture case");
		auto const action = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		Require(action != nullptr, "missing queue gate probe");
		RunQueues(fixture, action, mode != "exclusive", mode == "split");
	}
	std::cout << "[gs-pool] pass=" << mode << std::endl;
}
#endif
