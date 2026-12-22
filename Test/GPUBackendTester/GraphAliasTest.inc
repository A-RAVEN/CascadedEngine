void TestGraphAlias(TestContext& ctx)
{
	auto require = [](bool ok, char const* why) { if (!ok) throw std::runtime_error(why); };
	auto mode = EnvTextA("CASCADED_ALIAS_CASE");
	if (mode.empty()) mode = "forward";
	auto module = GetModuleHandleA("D3D12RenderBackend.dll");
	auto begin = reinterpret_cast<void(*)(char const*)>(GetProcAddress(module, "BeginAliasProbe"));
	auto planner = reinterpret_cast<bool(*)()>(GetProcAddress(module, "TestAliasPlans"));
	require(ctx.backendName == "d3d12" && begin && planner && planner(), "alias planner controls failed");
	std::cout << "[alias] controls intervals=1 queues=1 split=1 depthStencil=1 history=1 discardDraw=1" << std::endl;
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto graph = castl::make_shared<GPUGraph>();
	auto target = CreateCaptureRT(ctx,64,64);
	BufferHandle a(CANAME("alias-old")), b(CANAME("alias-new"));
	constexpr unsigned count = 65536;
	std::vector<float> bytes(count, -5.f);
	bool const depthOnly = mode == "depthLoad" || mode == "depthDiscard";
	bool const invalid = depthOnly || mode == "invalid" || mode == "discard";
	bool const texture = mode == "texture" || invalid;
	bool const reverse = mode == "reverse";
	bool const same = mode == "same";
	graph->AllocBuffer(a, GPUBufferDescriptor::Create(count, sizeof(float)));
	if (!reverse) graph->ScheduleData(a, bytes);

	if (texture)
	{
		ImageHandle color(CANAME("alias-color")), depth(CANAME("alias-depth"));
		graph->AllocImage(color, GPUTextureDescriptor::Create(64,64,ETextureFormat::E_R8G8B8A8_UNORM));
		graph->AllocImage(depth, GPUTextureDescriptor::Create(64,64,ETextureFormat::E_D32_SFLOAT));
		struct Vertex { float position[3], color[3]; };
		auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex,color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")) }, false);
		auto create = [&](float r, float z, float red) {
			std::array<Vertex,3> v{{
				{{-r,-r,z},{red,1-red,0}}, {{r,-r,z},{red,1-red,0}}, {{0,r,z},{red,1-red,0}}
			}};
			BufferHandle buffer(backend.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst,3,sizeof(Vertex)));
			graph->ScheduleData(buffer, v);
			return buffer;
		};
		auto nearBuffer = create(.25f,.25f,1);
		auto farBuffer = create(.9f,.5f,0);
		struct BlitVertex { float pos[3], uv[2]; };
		std::array<BlitVertex,3> quad{{
			{{-1,-1,.5f},{0,1}}, {{3,-1,.5f},{2,1}}, {{-1,3,.5f},{0,-1}}
		}};
		BufferHandle screen(backend.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst,3,sizeof(BlitVertex)));
		graph->ScheduleData(screen, quad);
		CPipelineStateObject pipeline{};
		pipeline.depthStencilStates = DepthStencilStates::NormalOpaque();
		for (unsigned i = 0; i != 2; ++i)
		{
			bool const load = i || mode == "invalid";
			auto store = !i && mode == "discard" ? EAttachmentStoreOp::eDontCare : EAttachmentStoreOp::eStore;
			auto depthStore = !i && mode == "depthDiscard" ? EAttachmentStoreOp::eDontCare : EAttachmentStoreOp::eStore;
			graph->Rast(RenderPass::New(color, depth,
				load ? AttachmentConfig::Create() : AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1),store),
				(i || mode == "depthLoad") ? AttachmentConfig::Create() : AttachmentConfig::ClearDepthStencil(1,0,depthStore))
				.SetShaderInfo({CAPATH("Shaders/Test/TestSimpleTriangle")})
				.Batch(DrawCallBatch::New().SetPipelineState(pipeline).VertexStream(CANAME("v"),layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), i ? farBuffer : nearBuffer).Draw(3))));
		}
		auto sample = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
		sample->SetImage(CANAME("testTexture"),color,GPUTextureView::CreateDefaultForRenderTarget());
		sample->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
		auto blit = VertexInputsDescriptor::Create(sizeof(BlitVertex), {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(BlitVertex,uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD")) }, false);
		graph->Rast(RenderPass::New(target,AttachmentConfig::Clear())
			.SetShaderInfo({CAPATH("Shaders/Test/TestBlitToScreenPass")}).SetParam(CANAME("textureData"),sample)
			.Batch(DrawCallBatch::New().VertexStream(CANAME("v"),blit)
				.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"),screen).Draw(3))));
	}
	else
	{
		BufferHandle x(backend.CreateGPUBuffer(EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer |
			EBufferUsage::eDataDst, 9, sizeof(float)));
		graph->AllocBuffer(b, GPUBufferDescriptor::Create(9, sizeof(float)));
		auto dispatch = [&](ComputeBatch& batch, BufferHandle const& output, float shift) {
			auto params = backend.CreateShaderStruct(CANAME("GraphKernelParams"));
			params->SetBuffer(CANAME("outputVertices"), output);
			params->SetValue(CANAME("shift"), shift);
			ShaderStructDic blocks;
			blocks[CANAME("kernelParams")] = params;
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphKernels") }, "rightKernel", 3, 1, 1, blocks);
		};
		auto first = ComputeBatch::New(!same);
		if (reverse)
		{
			std::array<float,9> data{};
			graph->ScheduleData(x,data);
		}
		dispatch(first, reverse ? a : x, -.25f);
		graph->Comp(first);
		auto second = ComputeBatch::New(!reverse && !same);
		dispatch(second,x,0.f);
		dispatch(second,b,.25f);
		graph->Comp(second);
		auto layout = VertexInputsDescriptor::Create(12, {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
		graph->Rast(RenderPass::New(target,AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1)))
			.SetShaderInfo({CAPATH("Shaders/Test/TestNaiveTriangle")})
			.Batch(DrawCallBatch::New().VertexStream(CANAME("v"),layout)
				.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"),b).Draw(3))));
	}
	if (mode == "tail")
	{
		auto fail = reinterpret_cast<void(*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest"));
		require(fail != nullptr, "missing tail injection");
		fail();
	}
	auto before = QueryGPUMemory(backend, gpu_memory::Mode::Summary, "alias.before");
	bool const stats = EnvTextA("CASCADED_GPU_MEMORY_STATS") == "1";
	require(before.status == (stats ? gpu_memory::Status::Ready : gpu_memory::Status::Disabled),
		"unexpected diagnostics status");
	printf("[alias] stats enabled=%d\n", stats);
	begin(mode.c_str());
	auto submit = [&]{ return graphics_backend::ExecuteGraphDeferred(backend, scheduler.get(), graph); };
	auto result = submit();
	begin("");
	std::cout << "[alias] result mode=" << mode << " status=" << int(result.status) << " error=" << int(result.error)
		<< " submits=" << result.submissions << " mask=" << result.submittedMask << " signaled=" << result.signaledMask << std::endl;
	if (mode == "allocation" || mode == "commitFailure")
	{
		require(result.status == GraphStatus::Failed && result.error == GraphError::Acquire &&
			!result.submissions && !result.submittedMask && !result.signaledMask && !result.completedMask &&
			result.points.Empty(), "failed allocation produced work or a false point");
	}
	else if (invalid || mode == "record")
	{
		require(!result.submissions && !result.submittedMask && result.points.Empty() &&
			result.error == (mode == "record" ? GraphError::Recording : GraphError::Validation), "expected zero submission rejection");
	}
	else if (mode == "signal" || mode == "tail")
	{
		require(result.status == GraphStatus::Partial && result.error == GraphError::Signal && result.submissions &&
			(mode != "tail" || result.signaledMask != result.submittedMask), "unexpected alias failure prefix");
		auto snapshot = upload_page_probe::Capture(backend, "alias.partial");
		auto const& held = upload_page_probe::NewCycle(before, snapshot);
		if (mode == "tail") require(held.state == "unknown", "missing quarantine");
		auto retry = submit();
		require(retry.status == GraphStatus::Rejected && retry.error == GraphError::Signal &&
			!retry.submissions && retry.points.Empty(), "failed slot was reused");
		auto after = upload_page_probe::Capture(backend, "alias.retry");
		auto const& stillHeld = upload_page_probe::Slot(after, held.slot);
		require(stillHeld.current.sequence == held.current.sequence && held.current.aliasBytes &&
			stillHeld.current.aliasBytes == held.current.aliasBytes && (mode != "tail" || stillHeld.state == "unknown"),
			"unproved memory was reclaimed");
		std::cout << "[alias] retry rejected=1 held=" << stillHeld.state
			<< " bytes=" << stillHeld.current.aliasBytes << std::endl;
	}
	else
	{
		require(result.status == GraphStatus::Success && result.submissions && result.submittedMask == result.signaledMask,
			"alias graph submission failed");
		if (stats)
		{
			auto snapshot = upload_page_probe::Capture(backend, "alias.submitted");
			auto const& cycle = upload_page_probe::NewCycle(before, snapshot).current;
			std::cout << "[alias] memory bytes=" << cycle.aliasBytes << " bindings=" << cycle.aliasBindings
				<< " reused=" << cycle.aliasReusedBindings << std::endl;
		}
		backend.WaitIdle();
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx,target,64,64,&ok);
		require(ok,"alias readback failed");
		auto pixel = [&](int x, int y, int r, int g, int b) {
			auto p = PixelAtRGBA(pixels,64,64,x,y);
			printf("[alias] pixel x=%d y=%d rgba=%d,%d,%d,%d\n", x,y,p[0],p[1],p[2],p[3]);
			return p[0]==r && std::abs(int(p[1])-g)<=1 && std::abs(int(p[2])-b)<=1 && p[3]==255;
		};
		if (texture)
			require(pixel(32,32,255,0,0) && pixel(42,32,0,26,0) && pixel(2,32,0,0,26), "depth Load or color mismatch");
		else require(pixel(48,32,255,0,0) && pixel(16,32,0,0,255), "alias kernel mismatch");
	}
	std::cout << "[alias] PASS mode=" << mode << std::endl;
}
