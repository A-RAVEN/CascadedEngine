void TestBufferSplit(TestContext& ctx)
{
	auto require = [](bool ok, char const* message) { if (!ok) throw std::runtime_error(message); };
	auto module = GetModuleHandleA("D3D12RenderBackend.dll");
	auto begin = reinterpret_cast<void(*)(BufferHandle const*)>(GetProcAddress(module, "BeginBufferSplitProbe"));
	auto end = reinterpret_cast<bool(*)(bool)>(GetProcAddress(module, "EndBufferSplitProbe"));
	auto eligible = reinterpret_cast<bool(*)()>(GetProcAddress(module, "TestBufferSplitEligibility"));
	require(ctx.backendName == "d3d12" && begin && end && eligible && eligible(), "split eligibility/probe failed");
	std::cout << "[split] queue and submission boundary controls passed" << std::endl;
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	for (bool gap : {true, false})
	{
		auto graph = castl::make_shared<GPUGraph>();
		struct Vertex { float pos[3], data[3]; };
		std::array<Vertex,3> verts{{
			{{-.8f,-.8f,.5f},{.5f,.5f,0}}, {{.8f,-.8f,.5f},{.5f,.5f,0}}, {{0,.8f,.5f},{.5f,.5f,0}}
		}};
		auto create = [&] { return backend.CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eVertexBuffer, 3, sizeof(Vertex)); };
		BufferHandle t(create());
		auto y = backend.CreateGPUTexture(GPUTextureDescriptor::Create(64,64,ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eRT | ETextureAccessType::eSampled | ETextureAccessType::eTransferDst);
		auto target = CreateCaptureRT(ctx, 64, 64);
		auto draw = [](BufferHandle const& buffer, bool color) {
			auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
				VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
				VertexAttribute::Create(offsetof(Vertex,data), color ? VertexInputFormat::eR32G32B32_SFloat :
					VertexInputFormat::eR32G32_SFloat, color ? CANAME("COLOR") : CANAME("TEXCOORD")) }, false);
			return DrawCallBatch::New().VertexStream(CANAME("v"), layout)
				.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), buffer).Draw(3));
		};
		graph->ScheduleData(t, verts);
		if (gap)
		{
			BufferHandle x(create());
			graph->ScheduleData(x, verts)
				.Rast(RenderPass::New(ImageHandle(y), AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,0,0)))
					.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") }).Batch(draw(x, true)));
		}
		else
		{
			std::vector<uint8_t> opaque(64*64*4, 255);
			graph->ScheduleData(ImageHandle(y), opaque);
		}
		auto params = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
		params->SetImage(CANAME("testTexture"), y);
		params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
		graph->Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
			.SetParam(CANAME("textureData"), params).Batch(draw(t, false)));

		begin(&t);
		auto result = graphics_backend::ExecuteGraphTracked(backend, scheduler.get(), graph);
		bool const valid = end(gap);
		require(valid && result.status == GraphStatus::Success && result.submissions == 1 &&
			result.submittedMask == static_cast<uint32_t>(EGPUQueueType::eDirect) &&
			result.signaledMask == result.submittedMask, "unexpected split submission");
		backend.WaitIdle();
		bool ok = false;
		auto bytes = ReadbackRGBA(ctx, target, 64, 64, &ok);
		require(ok, "split readback failed");
		auto center = CenterPixelRGBA(bytes, 64, 64);
		require((center[0] == 127 || center[0] == 128) && (center[1] == 127 || center[1] == 128) &&
			center[2] == 255 && center[3] == 255 &&
			PixelAtRGBA(bytes,64,64,1,1) == std::array<uint8_t,4>{0,255,0,255}, "split pixels mismatch");
		std::cout << "[split] gap=" << gap << " center=" << int(center[0]) << ',' << int(center[1])
			<< ",255,255 background=green PASS" << std::endl;
	}
}
