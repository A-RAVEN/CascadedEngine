static void CheckShaderLibraryVersion(std::filesystem::path const& file, std::string_view expected)
{
	std::ifstream manifest(ShaderManifestPath(file));
	std::string version;
	if (!(manifest >> version) || version != expected)
		throw std::runtime_error("Expected " + std::string(expected) + " manifest for " + file.string());
}

static void CheckMeshTargetLayout(ShaderCompilerSlang::target_layout::Layout const& layout, bool vulkan)
{
	std::set<std::string> entries(layout.entries.begin(), layout.entries.end());
	if (layout.version != 1 || layout.target != (vulkan ? "spirv" : "dxil") ||
		layout.entries.size() != 2 || entries != std::set<std::string>{"vertex:vert", "fragment:frag"})
		throw std::runtime_error("Wrong MeshV3 layout version, target or entry points");

	auto node = [&](std::string const& path) -> ShaderCompilerSlang::target_layout::Node const& {
		for (auto const& item : layout.nodes)
			if (item.path == path) return item;
		throw std::runtime_error("Missing MeshV3 node " + path);
	};
	auto checkBuffer = [&](std::string const& path, char const* type, std::uint64_t stride, char const* field) {
		auto const& buffer = node(path);
		auto const& record = node(path + "[record]");
		auto const& matrix = node(path + "[record]." + field);
		if (buffer.resource != "structuredBuffer" || buffer.access != "read" || buffer.elementStride != stride ||
			record.typeName != type || record.size != stride || matrix.rows != 4 || matrix.columns != 4 ||
			matrix.major != "row" || matrix.matrixStride != 16)
			throw std::runtime_error("Wrong MeshV3 buffer or matrix layout at " + path);
	};
	checkBuffer("sceneParams->.camera", "CameraData", 64, "viewProjMatrix");
	checkBuffer("sceneParams->.objectData", "SceneObject", 80, "model");
}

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
	auto const headerPrefix = "shLib-v4 " + target + " ";
	CheckShaderLibraryVersion(red, "shLib-v4");
	auto changed = digest;
	changed[0] = changed[0] == '0' ? '1' : '0';
	rejectHeader("Version", "shLib-unknown " + target + " " + digest, "Invalid shader manifest");
	rejectHeader("ShortHeader", headerPrefix, "Invalid shader manifest");
	rejectHeader("LongHeader", headerPrefix + digest + " extra", "Invalid shader manifest");
	rejectHeader("Target", (vulkan ? "shLib-v4 d3d12 " : "shLib-v4 vulkan ") + digest, "Manifest targets");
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

	if (auto const* fixtures = std::getenv("CASCADED_ENTRY_FIXTURES"))
	{
		auto file = [&](char const* kind) { return fs::path(fixtures) / kind / "assets" / fileName; };
		std::string const library = "ManyEntries";
		auto real = file("real");
		auto synthetic = file("synthetic");
		CA_LOG("Entry fixture real");
		auto original = mount(library, real);
		auto generation = mounts.AcquireShaderLibrary(library);
		auto checkActive = [&] {
			if (!generation || !generation->Current() || generation != mounts.AcquireShaderLibrary(library) ||
				mounts.RequireTargetLayout(library, "Heat.slang").entries.at(64) != "fragment:sampleHeat64" ||
				mounts.RequireTargetLayout(library, "Particles.slang").entries.at(66) != "compute:particle66")
				throw std::runtime_error("Lost high-entry shader library");
		};
		checkActive();
		auto rejectVersion = [&](char const* kind, std::string_view why) {
			auto candidate = file(kind);
			auto result = mounts.ReplaceShaderLibrary(library, generation, candidate, ShaderManifestPath(candidate));
			if (result || result.error.find(why) == std::string::npos)
				throw std::runtime_error(std::string("Incorrect replacement result ") + kind + ": " + result.error);
			checkActive();
			CA_LOG("Entry rejection {} {}", kind, result.error);
		};
		rejectVersion("legacy", "Reimport shader sources");
		rejectVersion("tail", "Invalid serialized shader library");
		rejectVersion("offset", "Invalid serialized shader library");
		rejectVersion("count", "Invalid serialized shader library");
		rejectVersion("kind", "Invalid serialized shader library");
		rejectVersion("copy", "Inconsistent shader descriptor membership");
		rejectVersion("order", "Invalid shader layout entry order");
		rejectVersion("native-high", "Inconsistent native shader membership: inputs");
		rejectVersion("native-low", "Inconsistent native shader membership: inputs.samples");
		auto replace = [&](fs::path const& candidate, std::string const& expected) {
			auto result = mounts.ReplaceShaderLibrary(library, generation, candidate, ShaderManifestPath(candidate));
			if (!result || result.digest != expected || generation->Current())
				throw std::runtime_error("High-entry replacement failed: " + result.error);
			generation = mounts.AcquireShaderLibrary(library);
			checkActive();
		};
		CA_LOG("Entry fixture synthetic");
		replace(synthetic, HashFileHex(synthetic));
		CA_LOG("Entry fixture restored");
		replace(real, original);
		CA_LOG("Entry fixture layers");
		mount("LayeredEntries", file("layers"));
		CA_LOG("Entry fixture finished");
	}

	if (auto const* fixtures = std::getenv("CASCADED_LAYOUT_FIXTURES"))
	{
		// SceneColor.g.cs in the original Mesh3D sample supplies the v2 contract.
		constexpr std::uint64_t meshKey = 0x93ceed961c6312d8ULL;
		std::string const scene = "Shaders/SceneColor.slang";
		auto checkParameters = [&](std::string const& library, std::uint64_t key) {
			auto const* data = backend->FindShaderStructData((library + "::SceneParameters").c_str());
			if (!data || data->m_Buffers.size() != 2 || data->m_ParameterLayoutKey != key)
				throw std::runtime_error(library + ": unexpected SceneParameters metadata");
			std::set<std::string> names;
			for (auto const& buffer : data->m_Buffers) names.emplace(buffer.m_Name.c_str());
			if (names != std::set<std::string>{"camera", "objectData"})
				throw std::runtime_error(library + ": missing camera or objectData");
		};
		auto mountMesh = [&](std::string const& library, char const* folder, char const* version, std::uint64_t key) {
			auto file = fs::path(fixtures) / folder / "assets" / fileName;
			CheckShaderLibraryVersion(file, version);
			auto const sha = mount(library, file);
			checkParameters(library, key);
			CA_LOG("[TestShaderLibraryMounts] {} {} {} SHA-256 {}", library, version, target, sha);
			return file;
		};
		mountMesh("MeshV1", "v1", "shLib-v1", 0);
		mountMesh("MeshV2", "v2mesh", "shLib-v2", meshKey);
		auto mesh = mountMesh("MeshV3", "v3mesh", "shLib-v3", meshKey);
		for (auto const& [library, expectedVersion] : std::initializer_list<std::pair<std::string, std::string>>{
			{"MeshV1", "shLib-v1"}, {"MeshV2", "shLib-v2"}})
		{
			if (mounts.MountedLibraryFormatVersion(library) != expectedVersion)
				throw std::runtime_error(library + ": unexpected formatVersion " + mounts.MountedLibraryFormatVersion(library));
			if (mounts.FindTargetLayout(library, scene))
				throw std::runtime_error(library + ": historical library fabricated target layout data");
			try { (void)mounts.RequireTargetLayout(library, scene); }
			catch (std::runtime_error const& error)
			{
				std::string_view msg(error.what());
				if (msg.find("Reimport") == std::string_view::npos || msg.find(expectedVersion) == std::string_view::npos) throw;
				CA_LOG("[TestShaderLibraryMounts] {}", error.what());
				continue;
			}
			throw std::runtime_error(library + ": missing layout did not require reimport");
		}
		if (mounts.MountedLibraryFormatVersion("MeshV3") != "shLib-v3")
			throw std::runtime_error("MeshV3: unexpected formatVersion " + mounts.MountedLibraryFormatVersion("MeshV3"));
		CheckMeshTargetLayout(mounts.RequireTargetLayout("MeshV3", scene), vulkan);
		mountMesh("MeshV4", "v4mesh", "shLib-v4", meshKey);
		if (mounts.MountedLibraryFormatVersion("MeshV4") != "shLib-v4")
			throw std::runtime_error("MeshV4: unexpected formatVersion " + mounts.MountedLibraryFormatVersion("MeshV4"));
		CheckMeshTargetLayout(mounts.RequireTargetLayout("MeshV4", scene), vulkan);

		// Damage the extension only. Rehash each copy so a
		// checksum failure cannot stand in for a structural rejection.
		std::vector<unsigned char> bytes;
		if (!ReadWholeFileBytes(mesh, &bytes) || bytes.size() < 24 ||
			std::memcmp(bytes.data() + bytes.size() - 8, "CALT0001", 8) != 0)
			throw std::runtime_error("Missing MeshV3 layout footer");
		auto const footer = bytes.size() - 16;
		std::uint64_t length = 0;
		for (int i = 0; i < 8; ++i) length |= std::uint64_t(bytes[footer + i]) << (8 * i);
		if (length < 8 || length >= footer) throw std::runtime_error("Invalid MeshV3 layout length");
		auto rejectCopy = [&](std::string const& name, std::string_view reason) {
			auto file = product(name);
			auto meta = ShaderManifestPath(file);
			fs::create_directories(file.parent_path());
			fs::create_directories(meta.parent_path());
			std::ofstream out(file, std::ios::binary);
			out.exceptions(std::ios::failbit | std::ios::badbit);
			out.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
			out.close();
			std::ofstream metadata(meta);
			metadata.exceptions(std::ios::failbit | std::ios::badbit);
			metadata << "shLib-v3\n" << target << '\n' << HashFileHex(file) << '\n';
			metadata.close();
			reject(name, file, meta, reason);
			if (mounts.FindTargetLayout(name, scene) || backend->FindShaderStructData((name + "::SceneParameters").c_str()))
				throw std::runtime_error(name + ": failed mount left a partial library");
		};
		// Contradict an existing physical location, without touching the v2 prefix.
		auto const original = bytes;
		auto const offset = footer - length;
		auto modules = ShaderCompilerSlang::target_layout::DecodeLayouts(
			std::span<unsigned char const>(bytes).subspan(offset));
		auto& nodes = modules.at(scene).nodes;
		auto rejectMutation = [&](auto name, auto reason) {
			bytes.resize(offset);
			ShaderCompilerSlang::target_layout::AppendLayouts(bytes, modules);
			rejectCopy(name, reason);
			bytes = original;
		};
		auto const saved = nodes;
		auto matrix = std::find_if(nodes.begin(), nodes.end(), [](auto const& n) {
			return n.path == "sceneParams->.camera[record].viewProjMatrix";
		});
		if (matrix == nodes.end() || matrix->offsets.empty()) throw std::runtime_error("Missing matrix fixture");
		matrix->matrixStride = 4;
		rejectMutation("ShortRows", "invalid matrix vector spacing");
		matrix->matrixStride = 16;
		auto duplicate = matrix->offsets.front();
		duplicate.index = 4;
		matrix->offsets.push_back(duplicate);
		rejectMutation("AmbiguousOffset", "invalid or duplicate offset category");
		matrix->offsets.pop_back();
		auto findNode = [&](std::string_view path) -> auto& {
			auto found = std::find_if(nodes.begin(), nodes.end(), [&](auto const& n) { return n.path == path; });
			if (found == nodes.end()) throw std::runtime_error("Missing resource fixture");
			return *found;
		};
		auto& field = findNode("sceneParams->.objectData");
		field.fieldRange = 0;
		rejectMutation("FieldAlias", "overlapping field ranges");
		field.fieldRange = 1;
		auto& rootLayout = findNode("sceneParams->");
		auto& secondRange = rootLayout.ranges.at(1);
		secondRange.first = 0;
		rejectMutation("RangeAlias", "duplicate descriptor mapping");
		secondRange.first = 1;
		auto& descriptors = rootLayout.descriptors;
		descriptors.at(1).slot = descriptors.at(0).slot;
		rejectMutation("SlotAlias", "overlapping or invalid descriptor slots");
		descriptors.at(1).slot = 2;
		rejectMutation("SlotDrift", "inconsistent field mapping");
		descriptors.at(1).slot = 1;
		rootLayout.subobjects.at(1).offsets.at(0).index = 2;
		rejectMutation("SubobjectDrift", "inconsistent field mapping");
		nodes.clear();
		rejectMutation("MissingPublicLayout", "missing public layout");
		nodes = saved;
		auto conflict = nodes.front();
		conflict.stride = 256;
		nodes.push_back(conflict);
		rejectMutation("DuplicatePosition", "duplicate or missing layout path");
		nodes.pop_back();
		auto& entry = modules.at(scene).entries.front();
		entry = "compute" + entry.substr(entry.find(':'));
		rejectMutation("WrongStage", "Missing shader layout entry");
		modules.erase(scene);
		bytes.resize(offset);
		ShaderCompilerSlang::target_layout::AppendLayouts(bytes, modules);
		rejectCopy("MissingLayout", "module count mismatch");
		bytes = original;
		bytes[footer] ^= 1;
		rejectCopy("BadLength", "Invalid shader layout length");
		bytes[footer] ^= 1;
		std::fill_n(bytes.data() + (footer - length), 8, 0xff);
		rejectCopy("BadCount", "Invalid layout count");
		checkParameters("MeshV3", meshKey);
		CheckMeshTargetLayout(mounts.RequireTargetLayout("MeshV3", scene), vulkan);
		CA_LOG("[TestShaderLibraryMounts] MeshV3 {} passed after rejecting overlapping matrix rows, duplicate offset, overlapping field ranges and slots, duplicate descriptor mapping, field slot and subobject drift, missing layout, duplicate path, wrong stage, missing module, bad length and count", target);
	}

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
