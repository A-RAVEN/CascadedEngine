static void TestShaderLibraryMounts(TestContext& ctx)
{
	namespace fs = std::filesystem;
	auto* backend = ctx.pGPUBackend;
	auto& mounts = dynamic_cast<IShaderLibraryMounts&>(*backend);
	auto root = cacore::CascadedTemp::Root() / ("shader-mounts-" + std::to_string(GetCurrentProcessId()) +
		"-" + std::to_string(GetTickCount64()));
	bool vulkan = ctx.backendName == "vulkan";
	std::string fileName = vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib";
	HMODULE module = GetModuleHandleW(vulkan ? L"VulkanRenderBackend.dll" : L"D3D12RenderBackend.dll");
	using Compile = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
	auto compile = reinterpret_cast<Compile>(GetProcAddress(module, "CompileShaderLibrary"));
	auto* compiler = ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	if (!compile || !compiler) throw std::runtime_error("Missing shader compiler");
	auto build = [&](std::string const& name) {
		auto dir = root / name;
		return compile(compiler, (dir / "src").string().c_str(), (dir / "bin").string().c_str());
	};
	auto product = [&](std::string const& name) { return root / name / "bin" / fileName; };
	auto mount = [&](std::string const& name, fs::path const& file) {
		auto result = mounts.MountShaderLibrary(name, file, ShaderManifestPath(file));
		if (!result) throw std::runtime_error(result.error);
		return result.digest;
	};
	for (int index = 0; index < 2; ++index)
	{
		std::string name = index ? "Green" : "Red";
		auto sources = root / name / "src";
		fs::create_directories(sources);
		std::ofstream(sources / "Raster.slang") <<
			"struct Paint { " << (index ? "float4 padding; " : "") << "float value; }; ParameterBlock<Paint> paint;\n"
			"[shader(\"vertex\")] float4 vert(uint id:SV_VertexID):SV_Position {"
			"float2 p[3]={float2(-1,-1),float2(0,1),float2(1,-1)};return float4(p[id],0.5,1);}\n"
			"[shader(\"fragment\")] float4 frag():SV_Target {return float4(" <<
			(index ? "0,paint.value" : "paint.value,0") << ",0,1);}\n";
		std::ofstream(sources / "Compute.slang") <<
			"struct Output { RWStructuredBuffer<uint> values; }; ParameterBlock<Output> outputBlock;\n"
			"[shader(\"compute\")][numthreads(1,1,1)] void main(){outputBlock.values[0]=" << (index ? 83 : 37) << ";}\n";
		if (!build(name)) throw std::runtime_error("Fixture compilation failed: " + name);
	}
	const bool reverse = std::getenv("CASCADED_TEST_REVERSE_MOUNTS") != nullptr;
	mount(reverse ? "Green" : "Red", product(reverse ? "Green" : "Red"));
	mount(reverse ? "Red" : "Green", product(reverse ? "Red" : "Green"));
	auto reject = [&](std::string const& name, fs::path const& file, fs::path const& manifest, std::string_view why) {
		auto result = mounts.MountShaderLibrary(name, file, manifest);
		if (result || result.error.find(why) == std::string::npos)
			throw std::runtime_error("Unexpected mount result for " + name + ": " + result.error);
	};
	auto red = product("Red");
	auto const digest = mount("Twin", red);
	auto manifest = ShaderManifestPath(red);
	reject("Red", red, manifest, "Duplicate");
	reject("Absent", root / "missing", manifest, "Missing");
	reject("NoManifest", red, root / "missing", "Reimport");
	auto bad = root / "bad.manifest";
	auto rejectHeader = [&](std::string const& name, std::string const& header, std::string_view reason) {
		std::ofstream file(bad);
		file << header << '\n';
		file.close();
		if (!file.good()) throw std::runtime_error("Failed to create test manifest");
		reject(name, red, bad, reason);
	};
	if (digest.size() != 64) throw std::runtime_error("Missing mounted SHA-256");
	auto const target = std::string(ctx.backendName.c_str());
	auto const headerPrefix = "shLib-v2 " + target + " ";
	auto changed = digest;
	changed[0] = changed[0] == '0' ? '1' : '0';
	rejectHeader("Version", "shLib-unknown " + target + " " + digest, "Invalid shader manifest");
	rejectHeader("ShortHeader", headerPrefix, "Invalid shader manifest");
	rejectHeader("LongHeader", headerPrefix + digest + " extra", "Invalid shader manifest");
	rejectHeader("Target", (vulkan ? "shLib-v2 d3d12 " : "shLib-v2 vulkan ") + digest, "Manifest targets");
	rejectHeader("Digest", headerPrefix + changed, "SHA-256 mismatch");
	wchar_t executable[MAX_PATH]{};
	GetModuleFileNameW(nullptr, executable, MAX_PATH);
	auto foreign = fs::path(executable).parent_path() / "EditorShaders" /
		(vulkan ? "D3D12ShaderLibrary.shLib" : "VulkanShaderLibrary.shLib");
	reject("Foreign", foreign, ShaderManifestPath(foreign), "targets");
	reject("Swapped", foreign, manifest, "SHA-256");
	fs::remove(manifest);
	reject("Legacy", red, manifest, "Reimport");
	if (!build("Red")) throw std::runtime_error("Legacy reimport");
	mount("Legacy", red);
	auto previous = HashFileHex(red);
	auto previousManifest = HashFileHex(manifest);
	std::ofstream(root / "Red/src/Broken.slang") << "this module is broken";
	if (build("Red") || HashFileHex(red) != previous || HashFileHex(manifest) != previousManifest)
		throw std::runtime_error("Failed compilation modified a published artifact");

	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto graph = castl::make_shared<GPUGraph>();
	std::array<ImageHandle, 2> images;
	std::array<BufferHandle, 2> buffers;
	std::array<castl::shared_ptr<ShaderStruct>, 2> paint, output;
	for (int i = 0; i < 2; ++i)
	{
		std::string prefix = i ? "Green::" : "Red::";
		images[i] = CreateCaptureRT(ctx, 32, 32);
		buffers[i] = BufferHandle(backend->CreateGPUBuffer(GPUBufferDescriptor::Create(1, 4),
			EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc));
		paint[i] = backend->CreateShaderStruct(prefix + "Paint");
		output[i] = backend->CreateShaderStruct(prefix + "Output");
		if (!paint[i] || !output[i]) throw std::runtime_error("Missing fixture block: " + prefix);
		paint[i]->SetValue("value", 1.f);
		output[i]->SetBuffer("values", buffers[i]);
		graph->Rast(RenderPass::New(images[i], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)))
			.SetShaderInfo({prefix + "Raster"}).SetParam("paint", paint[i])
			.Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
		graph->Comp(ComputeBatch::New(false).Dispatch(ComputeDispatch::Create({prefix + "Compute"}, 1, 1, 1)
			.SetParam("outputBlock", output[i])));
	}
	for (int repeat = 0; repeat < 2; ++repeat)
	{
		backend->ExecuteGraph(scheduler.get(), graph);
		backend->WaitIdle();
		for (int i = 0; i < 2; ++i)
		{
			std::vector<uint8_t> pixels(32 * 32 * 4);
			std::array<uint8_t, 4> bytes{};
			auto color = backend->Readback(images[i], pixels);
			auto value = backend->Readback(buffers[i], bytes);
			if (!color || !value) throw std::runtime_error("Missing readback");
			color->Wait();
			value->Wait();
			size_t center = (16 * 32 + 16) * 4;
			if (pixels[center + i] < 250 || pixels[center + 1 - i] > 5 || bytes[0] != (i ? 83 : 37))
				throw std::runtime_error("Mounted shader readback differs: " + std::to_string(i) + " RGB=" +
					std::to_string(pixels[center]) + "," + std::to_string(pixels[center + 1]) + " compute=" + std::to_string(bytes[0]));
		}
		// Both identical and different layouts must keep the last valid red frame.
		for (auto const* foreign : {"Twin::Paint", "Green::Paint"})
		{
			auto wrongPaint = backend->CreateShaderStruct(foreign);
			wrongPaint->SetValue("value", .1f);
			auto rejected = castl::make_shared<GPUGraph>();
			rejected->Rast(RenderPass::New(images[0], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,0,1)))
				.SetShaderInfo({"Red::Raster"}).SetParam("paint", wrongPaint)
				.Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
			backend->ExecuteGraph(scheduler.get(), rejected);
			backend->WaitIdle();
			std::vector<uint8_t> pixels(32 * 32 * 4);
			auto read = backend->Readback(images[0], pixels);
			if (!read) throw std::runtime_error("Missing rejected draw readback");
			read->Wait();
			if (pixels[(16 * 32 + 16) * 4] < 250) throw std::runtime_error("Cross-library draw reached GPU");
		}
		// A misplaced green block must never receive Red's write. Both Output layouts are identical.
		auto wrong = castl::make_shared<GPUGraph>();
		wrong->Comp(ComputeBatch::New(false).Dispatch(ComputeDispatch::Create({"Red::Compute"}, 1, 1, 1)
			.SetParam("outputBlock", output[1])));
		backend->ExecuteGraph(scheduler.get(), wrong);
		backend->WaitIdle();
		std::array<uint8_t, 4> bytes{};
		auto value = backend->Readback(buffers[1], bytes);
		if (!value) throw std::runtime_error("Missing negative control readback");
		value->Wait();
		if (bytes[0] != 83) throw std::runtime_error("Cross-library dispatch reached the GPU");
	}
}
