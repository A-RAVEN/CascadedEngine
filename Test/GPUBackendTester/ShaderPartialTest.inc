#ifdef CA_SHADER_LIFETIME_PROBES
// Isolated process only. A partially submitted graph intentionally quarantines
// its backend. No other case may reuse it in this invocation.
static void TestShaderPartial(TestContext& ctx)
{
	using namespace shader_version_tests;
	auto& backend = *ctx.pGPUBackend;
	auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
	auto arm = reinterpret_cast<void(*)()>(GetProcAddress(module, "FailAfterShaderSubmissionForTest"));
	Require(arm != nullptr, "missing partial shader probe");
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto graph = backend.CreateRecordingGraph();
	bool const synchronous = EnvTextA("CASCADED_SNAPSHOT_SYNC") == "1";
	auto& mounts = dynamic_cast<IShaderLibraryMounts&>(backend);
	auto file = fs::path(ctx.assetPath) / (ctx.backendName == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
	auto mounted = mounts.MountShaderLibrary("Tail", file, ShaderManifestPath(file));
	Require(bool(mounted), "missing tail " + mounted.error);
	auto tail = mounts.AcquireShaderLibrary("Tail");
	std::weak_ptr<ShaderLibraryGeneration const> generation = tail;
	graph->UseShaderLibrary(tail);
	BufferHandle output(CANAME("vertices"));
	graph->AllocBuffer(output, GPUBufferDescriptor::Create(9, sizeof(float)));
	castl::weak_ptr<ShaderStruct> frozen[3];
	castl::weak_ptr<GPUBuffer> tailBuffer;
	auto slot = CANAME("kernelParams");
	for (unsigned i = 0; i != 2; ++i)
	{
		// The direct prefix and async suffix write the same resource. The
		// second cannot be reordered ahead of the first or merged with it.
		auto block = backend.CreateShaderStruct(i ? "Tail::GraphKernelParams" : "GraphKernelParams");
		block->SetBuffer(CANAME("outputVertices"), output).SetValue(CANAME("shift"), i ? 0.25f : -0.25f);
		auto batch = ComputeBatch::New(i != 0);
		batch.Dispatch({ i ? "Tail::Shaders/Test/TestGraphKernels" : "Shaders/Test/TestGraphKernels" },
			i ? "rightKernel" : "leftKernel", 3, 1, 1, {{slot, block}});
		if (i)
		{
			auto extra = backend.CreateShaderStruct("Tail::GraphKernelParams");
			auto buffer = backend.CreateShaderBuffer(extra, CANAME("outputVertices"), 9);
			tailBuffer = buffer;
			extra->SetBuffer(CANAME("outputVertices"), BufferHandle(buffer)).SetValue(CANAME("shift"), 0.25f);
			batch.Dispatch({ "Tail::Shaders/Test/TestGraphKernels" }, "rightKernel", 3, 1, 1, {{slot, extra}});
		}
		graph->Comp(batch);
		frozen[i] = graph->GetComputePasses()[i].dispatchs.front().FrozenParameters().at(slot);
		Require(!frozen[i].expired() && frozen[i].lock() != block, "missing independent frozen parameter");
	}
	Require(frozen[0].lock() != frozen[1].lock(), "expected two distinct snapshots");
	{
		auto const& dispatches = graph->GetComputePasses().at(1).dispatchs;
		Require(dispatches.size() == 2 && dispatches.back().RecordedProgram() == tail, "missing typed suffix");
		auto block = dispatches.back().FrozenParameters().at(slot);
		auto buffer = tailBuffer.lock();
		Require(buffer && buffer->ShaderStride() == sizeof(float) && block && block->IsFrozen() &&
			block->Version() == tail && block->Parameters() &&
			block->Parameters()->Field("outputVertices").Buffer().GetExternalManagedBuffer() == buffer,
			"incorrect frozen tail binding");
		frozen[2] = block;
	}
	Gate gate{backend, reinterpret_cast<Gate::Action>(GetProcAddress(module, "TestGraphQueueGate"))};
	gate.Arm();
	arm();
	auto result = synchronous ? ExecuteGraphTracked(backend, scheduler.get(), graph) :
		ExecuteGraphDeferred(backend, scheduler.get(), graph);
	graph.reset();
	auto changed = mounts.ReplaceShaderLibrary("Tail", tail, file, ShaderManifestPath(file));
	Require(changed && mounts.AcquireShaderLibrary("Tail") != tail, "failed to replace unsubmitted tail");
	tail.reset();
	CA_LOG("[TestShaderPartial] synchronous={} tailVersionExpired={}", synchronous, generation.expired());
	auto direct = result.points.Value(EGPUQueueType::eDirect);
	auto pending = WaitGraphPoints(backend, result.points, 0);
	bool live = !frozen[0].expired(), dropped = frozen[1].expired();
	CA_LOG("[TestShaderPartial] status={} error={} direct={} compute={} submitted={} signaled={} live={} dropped={} pending={}",
		int(result.status), int(result.error), direct, result.points.Value(EGPUQueueType::eCompute),
		result.submittedMask, result.signaledMask, live, dropped, pending == GPUWaitStatus::Pending);
	CA_LOG("[TestShaderPartial] typedSnapshotExpired={} allocationRetained={}", frozen[2].expired(), !tailBuffer.expired());
	Require(generation.expired(), "unsubmitted shader generation leaked");
	Require(frozen[2].expired(), "typed suffix snapshot leaked");
	Require(gate.Open() && !gate.timedOut, "partial submit gate timeout");
	Require(result.status == GraphStatus::Partial && result.error == GraphError::Submit &&
		result.submissions && result.deferred != synchronous && direct && result.submittedMask == result.signaledMask &&
		!result.points.Value(EGPUQueueType::eCompute), "missing signaled direct prefix");
	Require(pending == GPUWaitStatus::Pending && live && dropped, "wrong partial snapshot retention");
	Require(WaitGraphPoints(backend, result.points, timeoutNs) == GPUWaitStatus::Complete && gate.Release(),
		"prefix did not finish");
	auto retryGraph = backend.CreateRecordingGraph();
	retryGraph->AllocBuffer(output, GPUBufferDescriptor::Create(9, sizeof(float)))
		.ScheduleData(output, std::array<float,9>{});
	auto retry = ExecuteGraphDeferred(backend, scheduler.get(), retryGraph);
	Require(retry.Failed() && !retry.submissions && retry.points.Empty(), "backend reused after partial submission");
	backend.Release();
	Require(tailBuffer.expired(), "tail allocation leaked after safe teardown");
	Require(frozen[0].expired(), "partial prefix leaked after safe teardown");
	CA_LOG("[TestShaderPartial] direct={} pending=true prefix=true suffix=false complete=true retired=true", direct);
}
#endif
