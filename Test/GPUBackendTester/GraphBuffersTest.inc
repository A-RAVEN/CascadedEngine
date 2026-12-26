// Real graph-local objects only. Transfer graphs deliberately have no consumers:
// the companion trace checks submitted copies, while the read cases verify content.
namespace graph_buffers_test
{
	using Words = std::vector<uint32_t>;
	using Block = castl::shared_ptr<ShaderStruct>;

	void Require(bool ok, std::string const& why)
	{
		if (!ok) throw std::runtime_error("TestGraphBuffers: " + why);
	}

	uint32_t Word(uint32_t id, uint32_t j) { return id * 100000u + j + 16u; }

	Words Contents(uint32_t id, uint32_t count)
	{
		Words words(count);
		for (uint32_t j = 0; j < count; ++j) words[j] = Word(id, j);
		return words;
	}

	struct Output
	{
		BufferHandle target;
		Words expected;

		void Check(CRenderBackend& backend, size_t id) const
		{
			Words actual(expected.size(), UINT32_MAX);
			auto token = backend.Readback(target,
				{reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)});
			Require(bool(token), "readback token missing");
			token->Wait();
			Require(token->IsReady(), "readback incomplete");
			uint64_t hash = 14695981039346656037ull;
			for (size_t i = 0; i < actual.size(); ++i)
			{
				if (actual[i] != expected[i])
					throw std::runtime_error("buffer " + std::to_string(id) + " word " + std::to_string(i) +
						" expected " + std::to_string(expected[i]) + " got " + std::to_string(actual[i]));
				hash = (hash ^ actual[i]) * 1099511628211ull;
			}
			std::cout << "[buf-test] output=" << id << " words=" << actual.size() << " hash=" << hash << '\n';
		}
	};

	struct Work
	{
		TestContext& ctx;
		CRenderBackend& backend;
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		std::vector<Output> outputs;
		ImageHandle capture;
		uint32_t objects = 0, copies = 0;
		uint64_t uploadBytes = 0, uploadHash = 14695981039346656037ull;

		BufferHandle Local(uint32_t count, uint32_t stride, std::string const& custom = {})
		{
			auto const name = custom.empty() ? "item" + std::to_string(objects) : custom;
			BufferHandle handle(cacore::NameHash(name.c_str()));
			graph->AllocBuffer(handle, GPUBufferDescriptor::Create(count, stride));
			std::cout << "[buf-test] obj=" << handle.GetKey().GetHash() << " id=" << objects++
				<< " count=" << count << " stride=" << stride << " name=" << name << '\n';
			return handle;
		}

		template<class T>
		void Upload(BufferHandle const& target, T const& data, uint64_t offset = 0)
		{
			auto const bytes = data.size() * sizeof(data[0]);
			auto const* src = reinterpret_cast<uint8_t const*>(data.data());
			for (size_t j = 0; j < bytes; ++j) uploadHash = (uploadHash ^ src[j]) * 1099511628211ull;
			uploadBytes += bytes;
			graph->ScheduleData(target, src, bytes, offset);
			std::cout << "[buf-test] copy=" << copies++ << " obj=" << target.GetKey().GetHash()
				<< " offset=" << offset << " size=" << bytes << '\n';
		}

		BufferHandle OutputBuffer(Words expected)
		{
			auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(expected.size(), sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			Require(bool(resource), "output allocation failed");
			outputs.push_back({BufferHandle(resource), std::move(expected)});
			return outputs.back().target;
		}

		Block Params(BufferHandle const& input, BufferHandle const& output, uint32_t increment) const
		{
			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			Require(bool(params), "GraphSyncParams missing");
			params->SetBuffer(CANAME("inputValues"), input).SetBuffer(CANAME("outputValues"), output)
				.SetValue(CANAME("increment"), increment);
			return params;
		}

		void Consume(ComputeBatch& batch, BufferHandle const& input, Words expected)
		{
			auto const count = static_cast<uint32_t>(expected.size());
			auto const increment = 17u + static_cast<uint32_t>(outputs.size());
			for (auto& x : expected) x += increment;
			auto block = Params(input, OutputBuffer(std::move(expected)), increment);
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphSync") }, "syncKernel", count, 1, 1,
				{{CANAME("syncParams"), block}});
		}

		void Transfers(std::string const& name)
		{
			if (name == "odd")
			{
				for (uint32_t i = 0; i < 73; ++i)
				{
					std::array<uint8_t, 137> data{};
					for (uint32_t j = 0; j < data.size(); ++j) data[j] = uint8_t(i * 31 + j + 7);
					Upload(Local(137, 1, "reverse" + std::to_string(72-i)), data);
				}
				return;
			}
			bool const one = name.starts_with("one");
			Require(one || name.starts_with("copy"), "unrecognized workload");
			auto const suffix = name.substr(one ? 3 : 4);
			Require(suffix == "80" || suffix == "124" || suffix == "256" || suffix == "1028", "unknown size");
			auto const words = static_cast<uint32_t>(std::stoul(suffix)) / 4;
			uint32_t const count = suffix == "124" ? 257 : 1000;
			Words combined;
			for (uint32_t i = 0; i < count; ++i)
			{
				auto const data = Contents(i, words);
				if (one) combined.insert(combined.end(), data.begin(), data.end());
				else Upload(Local(words, 4), data);
			}
			if (one) Upload(Local(words * count, 4), combined);
		}

		void Dense(bool compactInput, bool invalid)
		{
			auto batch = ComputeBatch::New(false);
			auto const words = compactInput ? 19u : 257u;
			BufferHandle first;
			for (uint32_t i = 0; i < (compactInput ? 3u : 65u); ++i)
			{
				auto const input = Local(words, 4);
				if (!i) first = input;
				auto const data = Contents(i, words);
				Upload(input, data);
				Consume(batch, input, data);
			}
			// This overrun fits an adjacent slice, but never the declared input.
			if (invalid) Upload(first, Words{91, 92}, (words - 1u) * 4);
			graph->Comp(batch);
		}

		void Mixed(bool stagger, uint32_t phase, BufferHandle& marker)
		{
			std::array<BufferHandle, 4> input;
			std::array<Words, 4> data;
			auto block = backend.CreateShaderStruct(CANAME("GraphBufferMixed"));
			Require(bool(block), "GraphBufferMixed missing");
			std::array<cacore::NameHash, 4> fields{CANAME("firstTriples"), CANAME("secondTriples"), CANAME("firstQuads"), CANAME("secondQuads")};
			for (uint32_t i = 0; i < input.size(); ++i)
			{
				uint32_t const stride = i < 2 ? 12 : 16;
				Require(block->GetBufferStride(fields[i]) == stride, "mixed reflected stride");
				data[i] = Contents(phase ? (i ? i + 3 : 7) : i, 5 * stride / 4);
				input[i] = phase && !i ? marker : Local(5, stride);
				if (!phase && !i) marker = input[i];
				Upload(input[i], data[i]);
				block->SetBuffer(fields[i], input[i]);
			}
			if (!stagger)
			{
				Upload(input[0], Words{901, 902}, 4);
				Upload(input[1], Words{903, 904}, 8);
				Upload(input[0], Words{905}, 8);
				Require(graph->GetDataTransfers().size() == 1, "mixed uploads split between passes");
				data[0][1] = 901;
				data[0][2] = 905;
				data[1][2] = 903;
				data[1][3] = 904;
			}
			Words all;
			for (auto const& src : data) all.insert(all.end(), src.begin(), src.end());
			block->SetBuffer(CANAME("result"), OutputBuffer(std::move(all)));
			graph->Comp(ComputeBatch::New(false).Dispatch({CAPATH("Shaders/Test/TestGraphBufferMixed")},
				"readMixedInputs", 5, 1, 1, {{CANAME("inputBlocks"), block}}));
		}

		void Queues()
		{
			std::array<BufferHandle, 7> handles;
			std::array<Words, 7> data;
			for (uint32_t i = 0; i < handles.size(); ++i)
			{
				auto const count = i == 6 ? 16388u : 31u;
				data[i] = Contents(i, count);
				handles[i] = Local(count, 4);
				Upload(handles[i], data[i]);
			}
			auto direct = ComputeBatch::New(false);
			auto compute = ComputeBatch::New(true);
			for (int i : {0, 1, 4, 5, 6}) Consume(direct, handles[i], data[i]);
			for (int i : {2, 3, 4, 5}) Consume(compute, handles[i], data[i]);
			graph->Comp(direct).Comp(compute);
		}

		void Dual()
		{
			auto const a = Local(29, 4), b = Local(29, 4), x = Local(29, 4), y = Local(29, 4);
			auto left = Contents(0, 29), right = Contents(1, 29);
			Upload(a, left);
			Upload(b, right);
			auto block = backend.CreateShaderStruct(CANAME("GraphBufferDual"));
			Require(bool(block), "GraphBufferDual missing");
			block->SetBuffer(CANAME("left"), a).SetBuffer(CANAME("right"), b)
				.SetBuffer(CANAME("firstOutput"), x).SetBuffer(CANAME("secondOutput"), y);
			graph->Comp(ComputeBatch::New(false).Dispatch({CAPATH("Shaders/Test/TestGraphBufferDual")},
				"readAndWriteTwo", 29, 1, 1, {{CANAME("dualBlocks"), block}}));
			auto read = ComputeBatch::New(false);
			// The inherited block conflicts. Both real Dispatches override it.
			read.SetParam(CANAME("syncParams"), Params(a, a, 999));
			for (auto& v : left) v += 101;
			for (auto& v : right) v += 103;
			Consume(read, x, std::move(left));
			Consume(read, y, std::move(right));
			graph->Comp(read);
		}

		void Draw(bool invalid)
		{
			// Skip a poison index twice, once in bytes and once in elements.
			auto const left = Local(4, 12), right = Local(4, 12);
			auto const ib16 = Local(8, 2), ib32 = Local(8, 4);
			auto const red = Local(1, 12), blue = Local(1, 12);
			Upload(left, std::array<float, 12>{-1,-1,0.5f, 0,-1,0.5f, -1,1,0.5f, 0,1,0.5f});
			Upload(right, std::array<float, 12>{0,-1,0.5f, 1,-1,0.5f, 0,1,0.5f, 1,1,0.5f});
			Upload(ib16, std::array<uint16_t, 8>{2,1, 0,1,2, 2,1,3});
			Upload(ib32, std::array<uint32_t, 8>{1,3, 0,1,3, 0,3,2});
			Upload(red, std::array<float, 3>{1,0,0});
			Upload(blue, std::array<float, 3>{0,0,1});
			auto color = [&](BufferHandle const& input) {
				auto block = backend.CreateShaderStruct(CANAME("StructuredColor"));
				Require(block && block->GetBufferStride(CANAME("colorStructuredBuffer")) == 12, "float3 stride");
				block->SetBuffer(CANAME("colorStructuredBuffer"), input);
				return block;
			};
			auto const stream = VertexInputsDescriptor::Create(12, {
				VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
			capture = CreateCaptureRT(ctx, 64, 64);
			CPipelineStateObject pso;
			pso.rasterizationStates = RasterizerStates::CullOff();
			graph->Rast(RenderPass::New(capture, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithStructuredBufferColor") })
				.SetPipelineState(pso)
				.SetParam(CANAME("structuredColorBlock"), color(red))
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), stream)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), left)
						.SetIndexBuffer(EIndexBufferType::e16, ib16, 2).DrawIndexed(6, 1, 1)))
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), stream)
					.SetParam(CANAME("structuredColorBlock"), color(blue))
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), right)
						.SetIndexBuffer(EIndexBufferType::e32, ib32, 4).DrawIndexed(6, 1, invalid ? 2 : 1))));
		}

		void Verify() const
		{
			for (size_t i = 0; i < outputs.size(); ++i) outputs[i].Check(backend, i);
			if (!capture.IsValid()) return;
			bool ok = false;
			auto const pixels = ReadbackRGBA(ctx, capture, 64, 64, &ok);
			Require(ok && pixels.size() == 64*64*4, "capture readback");
			uint32_t red = 0, green = 0, blue = 0;
			for (uint32_t y = 0; y < 64; ++y)
				for (uint32_t x = 0; x < 64; ++x)
				{
					auto const offset = (y*64 + x)*4;
					auto const* p = pixels.data() + offset;
					red += p[0] == 255;
					green += p[1] == 255;
					blue += p[2] == 255;
					if (p[0] != (x < 32 ? 255 : 0) || p[1] != 0 || p[2] != (x < 32 ? 0 : 255) || p[3] != 255)
						throw std::runtime_error("geometry or color mismatch at " + std::to_string(x) + "," + std::to_string(y));
				}
			std::cout << "[buf-test] pixels=" << pixels.size()/4 << " red=" << red << " green=" << green
				<< " blue=" << blue << '\n';
		}

		void Record(std::string const& name, bool invalid)
		{
			if (name == "dense" || name == "badcopy") Dense(name == "badcopy", invalid);
			else if (name == "mixed" || name == "stagger")
			{
				BufferHandle marker;
				Mixed(name == "stagger", 0, marker);
				if (name == "stagger")
				{
					// The second upload of the marker depends on the first read.
					// The remaining two sets of inputs can alias after their readers.
					Mixed(true, 1, marker);
					Require(graph->GetDataTransfers().size() == 2, "missing second upload phase");
				}
			}
			else if (name == "queues") Queues();
			else if (name == "dual") Dual();
			else if (name == "draw" || name == "badindex") Draw(invalid);
			else Transfers(name);
			std::cout << "[buf-test] uploadBytes=" << uploadBytes << " uploadHash=" << uploadHash << std::endl;
		}
	};

	void Memory(gpu_memory::Snapshot const& before, gpu_memory::Snapshot const& after, bool failed)
	{
		Require(before.status == gpu_memory::Status::Ready && after.status == gpu_memory::Status::Ready &&
			before.instance == after.instance && before.generation == after.generation &&
			!before.contexts.empty() && before.contexts.size() == after.contexts.size(), "memory context unavailable");
		unsigned changed = 0;
		for (auto const& slot : after.contexts)
		{
			auto old = std::find_if(before.contexts.begin(), before.contexts.end(),
				[&](auto const& context) { return context.slot == slot.slot; });
			Require(old != before.contexts.end(), "unknown slot");
			auto const& c = slot.current;
			if (c.sequence == old->current.sequence) continue;
			Require(!changed && slot.slot && c.sequence > old->current.sequence, "unexpected slot sequence");
			++changed;
			uint64_t allocations = 0, allocated = 0;
			for (auto const& domain : after.domains)
				if (domain.allocator == "slot-" + std::to_string(slot.slot))
				{
					allocations += domain.allocations;
					allocated += domain.allocated;
				}
			std::cout << "[buf-test] slot=" << slot.slot << " sequence=" << c.sequence
				<< " allocations=" << allocations << " allocated=" << allocated
				<< " capacity=" << slot.capacity << " pages=" << slot.pages
				<< " temporaryBytes=" << c.temporaryBytes << " requests=" << c.requests << " payload=" << c.payload
				<< " occupied=" << c.occupied << " pagesUsed=" << c.pagesUsed << " createdPages=" << c.createdPages
				<< " reusedPages=" << c.reusedPages << " temporaryRequests=" << c.temporaryRequests
				<< " temporaryRequested=" << c.temporaryRequested << " aliasBindings=" << c.aliasBindings
				<< " aliasAllocations=" << c.aliasAllocations << " aliasBytes=" << c.aliasBytes
				<< " aliasVirtualBytes=" << c.aliasVirtualBytes << " aliasRequested=" << c.aliasRequested << std::endl;
			if (!failed) Require(c.aliasBindings && c.aliasAllocations && c.aliasBytes &&
				allocated == slot.capacity + c.temporaryBytes, "memory ledger mismatch");
		}
		Require(failed || changed == 1, "no new graph cycle");
	}
}

void TestGraphBuffers(TestContext& ctx)
{
	using namespace graph_buffers_test;
	auto const name = EnvTextA("CA_GRAPH_BUFFER_CASE");
	auto const fault = EnvTextA("CA_GRAPH_BUFFER_FAULT");
	bool const invalid = name == "badcopy" || name == "badindex";
	Require(ctx.backendName == "d3d12" && ctx.headlessFrames > 0, "requires offscreen D3D12");
	Require(fault.empty() || (name == "dual" && (fault == "overlap" || fault == "aliaswrite")), "invalid injection");
#ifndef CA_SHADER_LIFETIME_PROBES
	Require(fault.empty() && !EnvFlagA("CA_GRAPH_BUFFER_EXCLUSIVE"), "probe control on ordinary build");
#endif
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto const adapter = QueryExternalTextures(backend);
	Require(adapter.vendorId && adapter.adapterLuid, "missing adapter identity");
	std::cout << "[buf-test] case=" << name << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId
		<< " luid=" << adapter.adapterLuid << std::endl;
	bool const retry = invalid || !fault.empty();
	for (unsigned i = 0; i <= unsigned(retry); ++i)
	{
		bool const failed = retry && !i;
		std::cout << "[buf-test] begin=" << i << " fault=" << unsigned(failed) << std::endl;
		Work work{ctx, backend};
		work.Record(name, invalid && failed);
		auto const before = QueryGPUMemory(backend, gpu_memory::Mode::Summary, "buffers.before");
		auto const r = ExecuteGraphDeferred(backend, scheduler.get(), work.graph);
		std::cout << "[buf-test] status=" << int(r.status) << " error=" << int(r.error)
			<< " submits=" << r.submissions << " mask=" << r.submittedMask << " signaled=" << r.signaledMask
			<< " completed=" << r.completedMask << " points=" << int(!r.points.Empty())
			<< " present=" << r.presentAttempts << std::endl;
		auto const after = QueryGPUMemory(backend, gpu_memory::Mode::Summary, "buffers.after");
		Memory(before, after, failed);
		Require(!r.presentAttempts && !r.presentSuccesses, "unexpected present");
		if (failed)
		{
			Require(r.status == (invalid ? GraphStatus::Failed : GraphStatus::Rejected) &&
				r.error == (invalid ? GraphError::Recording : GraphError::Validation) &&
				!r.submissions && !r.submittedMask && !r.signaledMask && !r.completedMask && r.points.Empty(),
				"expected rejection before submission");
		}
		else
		{
			auto mask = unsigned(EGPUQueueType::eDirect);
			if (name == "queues") mask |= unsigned(EGPUQueueType::eCompute);
			Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.deferred &&
				r.submissions && r.submittedMask == mask && r.signaledMask == mask &&
				r.points.Value(EGPUQueueType::eDirect) && (name != "queues" || r.points.Value(EGPUQueueType::eCompute)),
				"missing deferred submission");
			Require(WaitGraphPoints(backend, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete, "completion timeout");
			std::cout << "[buf-test] complete=1" << std::endl;
			work.Verify();
		}
		std::cout << "[buf-test] end=" << i << " fault=" << unsigned(failed) << std::endl;
	}
}
