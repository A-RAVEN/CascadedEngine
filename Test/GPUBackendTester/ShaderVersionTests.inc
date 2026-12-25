namespace shader_version_tests
{
	namespace fs = std::filesystem;
	namespace tl = ShaderCompilerSlang::target_layout;
	using nested_draw::Pixel;
	using nested_draw::Block;
	constexpr char mainLibrary[] = "Versioned";
	constexpr char sideLibrary[] = "VersionSide";
	constexpr char stale[] = "Stale or foreign expected shader version";
	constexpr uint64_t timeoutNs = 10000000000ull;

	void Require(bool ok, std::string const& detail)
	{
		if (!ok) throw std::runtime_error("TestShaderVersions: " + detail);
	}

	void WriteModules(fs::path const& source, bool b)
	{
		fs::create_directories(source);
		auto write = [&](char const* file, std::string const& text) {
			std::ofstream out(source / file);
			out.exceptions(std::ios::failbit | std::ios::badbit);
			out << text;
			out.close();
		};
		write("Raster.slang", std::string(R"(
			struct Paint { float value; };
			ParameterBlock<Paint> scene;
			[shader("vertex")] float4 vert(uint id:SV_VertexID):SV_Position {
				float2 p[3]={float2(-1,-1),float2(0,1),float2(1,-1)};
				return float4(p[id],0.5,1);
			}
			[shader("fragment")] float4 frag():SV_Target {return float4()") +
			(b ? "0,scene.value" : "scene.value,0") + ",0,1);}\n");
		write("Compute.slang", std::string(R"(
			struct Output { RWStructuredBuffer<uint> values; };
			ParameterBlock<Output> outputBlock;
			[shader("compute")][numthreads(1,1,1)] void main(){outputBlock.values[0]=)") +
			(b ? "0xff00ffffu" : "0xffff0000u") + ";}\n");

		write("Solid.slang", std::string(R"(
			[shader("vertex")] float4 vert(uint id:SV_VertexID):SV_Position {
				return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0.25, 1);
			}
			[shader("fragment")] float4 frag():SV_Target {return float4()") +
			(b ? "0,1,1" : "1,1,0") + ",1);}\n");
		// Red/blue encode the mutable child, green the selected resource,
		// alpha the program generation. Each mismatch is independently visible.
		write("SnapshotDraw.slang", std::string(R"(
			struct DrawTint { float red; float blue; Texture2D<float4> tex; };
			struct SnapshotPaint { DrawTint tint; };
			ParameterBlock<SnapshotPaint> paint;
			[shader("vertex")] float4 vert(uint id:SV_VertexID):SV_Position {
				return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0.75, 1);
			}
			[shader("fragment")] float4 frag():SV_Target {
				return float4(paint.tint.red, paint.tint.tex.Load(int3(0,0,0)).g, paint.tint.blue, )") +
			(b ? "0.2" : "1.0") + ");}\n");
		write("SnapshotCompute.slang", std::string(R"(
			struct ComputeTint { uint color; StructuredBuffer<uint> green; };
			struct SnapshotInput { ComputeTint tint; };
			struct SnapshotOutput { RWStructuredBuffer<uint> result; };
			ParameterBlock<SnapshotInput> source;
			ParameterBlock<SnapshotOutput> destination;
			[shader("compute")][numthreads(1,1,1)] void main() {
				destination.result[0] = source.tint.color | (source.tint.green[0] << 8) | )") +
			(b ? "0x33000000u" : "0xff000000u") + ";}\n");

		// A separate module identifies the source of legacy raw pointers. Both
		// executed programs keep exactly the same layout across the switch.
		std::string tag = b ? "new" : "old";
		write("Metadata.slang", "struct Marker { StructuredBuffer<float> " + tag + "Values; };\n" +
			"ParameterBlock<Marker> " + tag + "Block;\n" +
			"[shader(\"fragment\")] float4 frag():SV_Target { return float4(" +
			tag + "Block." + tag + "Values[0],0,0,1); }\n");
	}

	struct Artifact
	{
		fs::path file;
		std::string digest;
		bool b;
	};

	Artifact Compile(HMODULE module, ShaderCompilerSlang::IShaderCompilerManager* compiler,
		fs::path const& root, bool vulkan, bool b)
	{
		using Build = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
		auto build = reinterpret_cast<Build>(GetProcAddress(module, "CompileShaderLibrary"));
		auto dir = root / (b ? "B" : "A");
		auto assets = dir / (vulkan ? "vk" : "dx");
		Require(build && build(compiler, (dir / "src").string().c_str(), assets.string().c_str()),
			"fixture compilation failed in " + dir.string());
		auto file = assets / (vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
		CheckShaderLibraryVersion(file, "shLib-v4");
		auto digest = HashFileHex(file);
		Require(digest.size() == 64, "missing digest for " + file.string());
		return {file, digest, b};
	}

	using Bytes = std::vector<unsigned char>;
	fs::path WriteDamaged(Artifact const& source, std::string const& target, std::string const& name, Bytes const& bytes)
	{
		auto file = source.file.parent_path() / name;
		std::ofstream out(file, std::ios::binary);
		out.exceptions(std::ios::failbit | std::ios::badbit);
		out.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
		out.close();
		std::ofstream manifest(ShaderManifestPath(file));
		manifest.exceptions(std::ios::failbit | std::ios::badbit);
		manifest << "shLib-v4\n" << target << '\n' << HashFileHex(file) << '\n';
		manifest.close();
		Bytes actual;
		Require(ReadWholeFileBytes(file, &actual) && bytes == actual, "bad sample write");
		CheckShaderLibraryVersion(file, "shLib-v4");
		return file;
	}

	enum class Damage { Reference, Stage, Payload };
	fs::path DamagedProgram(Artifact const& source, std::string const& target, Damage damage)
	{
		Bytes bytes;
		Require(ReadWholeFileBytes(source.file, &bytes), "missing program fixture");
		// Follow the first entry in the common wire prefix. Its 32-byte digest
		// occurs twice in these fixtures, once as a reference, once as a key.
		size_t cursor = 0;
		auto count = [&]() {
			uint64_t n;
			Require(bytes.size() - cursor >= sizeof(n), "short program fixture");
			std::memcpy(&n, bytes.data() + cursor, sizeof(n));
			cursor += sizeof(n);
			Require(n <= bytes.size() - cursor, "invalid program fixture field length");
			return size_t(n);
		};
		auto skipString = [&]() { auto length = count(); cursor += length; };
		Require(count() != 0, "empty library");
		skipString(); // file key
		skipString(); // file path
		Require(count() != 0, "no programs in first file");
		skipString(); // entry name
		Require(count() == 32, "unexpected digest size");
		auto reference = cursor;
		auto begin = bytes.begin() + reference;
		auto key = std::search(begin + 32, bytes.end(), begin, begin + 32);
		Require(key != bytes.end() && std::search(key + 32, bytes.end(), begin, begin + 32) == bytes.end(),
			"expected a single program record");
		cursor = size_t(key - bytes.begin()) - 8;
		Require(count() == 32, "bad program key");
		cursor += 32;
		Require(cursor < bytes.size(), "missing program stage");
		auto stage = cursor++;
		auto words = count();
		size_t stride = target == "vulkan" ? 4 : 1;
		Require(words && words <= (bytes.size() - cursor) / stride, "bad program size");
		auto hash = cahash::getHash<cahash::sha256_hash>(bytes.data() + cursor, words * stride);
		Require(std::equal(begin, begin + 32, hash.data) && bytes[stage] == bytes[reference + 32],
			"fixture does not identify a valid referenced program");
		switch (damage)
		{
		case Damage::Reference:
		{
			hash.data[0] ^= 1;
			Require(std::search(bytes.begin(), bytes.end(), hash.data, hash.data + 32) == bytes.end(),
				"replacement hash must not exist");
			bytes[reference] ^= 1;
			break;
		}
		case Damage::Stage: bytes[stage] = uint8_t(bytes[stage] == uint8_t(ECompileShaderType::eVert)
			? ECompileShaderType::eComp : ECompileShaderType::eVert); break;
		case Damage::Payload: bytes[cursor + words * stride - 1] ^= 1; break;
		}
		return WriteDamaged(source, target, "Program" + std::to_string(int(damage)) + ".shLib", bytes);
	}

	fs::path DamagedCopy(Artifact const& source, std::string const& target, bool conflict)
	{
		Bytes bytes;
		Require(ReadWholeFileBytes(source.file, &bytes) && bytes.size() >= 24, "missing layout extension");
		if (conflict)
		{
			// Keep the real v4 membership records and corrupt only the layout.
			uint64_t size = 0;
			Require(std::memcmp(bytes.data() + bytes.size() - 8, "CAEU0001", 8) == 0, "missing entry footer");
			std::memcpy(&size, bytes.data() + bytes.size() - 16, sizeof(size));
			Require(bytes.size() >= 40 && size <= bytes.size() - 40, "invalid entry size");
			Bytes membership(bytes.end() - 16 - size, bytes.end());
			bytes.resize(bytes.size() - membership.size());
			auto footer = bytes.size() - 16;
			uint64_t length = 0;
			for (int i = 0; i < 8; ++i) length |= uint64_t(bytes[footer + i]) << (8 * i);
			Require(length >= 8 && length < footer, "invalid extension length");
			auto offset = footer - length;
			auto layouts = tl::DecodeLayouts(std::span<unsigned char const>(bytes).subspan(offset));
			auto& nodes = layouts.at("Raster.slang").nodes;
			auto duplicate = nodes.at(0);
			duplicate.stride = 256;
			nodes.push_back(duplicate);
			bytes.resize(offset);
			tl::AppendLayouts(bytes, layouts);
			bytes.insert(bytes.end(), membership.begin(), membership.end());
		}
		else bytes.resize(1);

		return WriteDamaged(source, target, conflict ? "Conflict.shLib" : "Truncated.shLib", bytes);
	}

	void CheckMarker(tl::Layout const* layout, bool b)
	{
		std::string path = b ? "newBlock->.newValues" : "oldBlock->.oldValues";
		Require(layout && std::any_of(layout->nodes.begin(), layout->nodes.end(),
			[&](auto const& n) { return n.path == path; }), "missing marker " + path);
	}

	struct Metadata
	{
		tl::Layout const* layout;
		ShaderCompilerSlang::ShaderStructData const* type;
		ShaderCompilerSlang::ShaderStructData const* root;

		void Check(bool b) const
		{
			CheckMarker(layout, b);
			Require(type && type->m_Buffers.size() == 1 &&
				std::string_view(type->m_Buffers[0].m_Name.c_str()) == (b ? "newValues" : "oldValues"),
				"unexpected Marker buffer");
			Require(root && root->m_SubStructReferences.size() == 1 &&
				std::string_view(root->m_SubStructReferences[0].m_Name.c_str()) == (b ? "newBlock" : "oldBlock"),
				"unexpected Metadata root");
		}
	};

	struct Outputs
	{
		static constexpr int size = 16;
		ImageHandle image;
		BufferHandle buffer;

		explicit Outputs(CRenderBackend& backend)
			: image(backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
				ETextureAccessType::eRT | ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst)),
			  buffer(backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, 4),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc | EBufferUsage::eDataDst))
		{
			Require(image.GetExternalManagedTexture() && buffer.GetExternalManagedBuffer(), "output allocation failed");
		}

		void Read(CRenderBackend& backend, bool b, std::string const& label) const
		{
			Bytes pixels(GetImageByteSize(size, size, ETextureFormat::E_R8G8B8A8_UNORM));
			Pixel compute{}, draw{};
			auto color = backend.Readback(image, pixels);
			Require(bool(color), label + " no image readback");
			color->Wait();
			auto value = backend.Readback(buffer, compute);
			Require(bool(value), label + " no buffer readback");
			value->Wait();
			std::copy_n(pixels.data() + (size / 2 * size + size / 2) * 4, 4, draw.data());
			auto detail = label + " raster=" + nested_draw::Color(draw) + " compute=" + nested_draw::Color(compute);
			CA_LOG("[TestShaderVersions] {}", detail);
			Require(draw == (b ? Pixel{0,255,0,255} : Pixel{255,0,0,255}) &&
				compute == (b ? Pixel{255,255,0,255} : Pixel{0,0,255,255}), detail);
		}
	};

	struct Blocks
	{
		Block paint, output;
		Blocks(CRenderBackend& backend, std::string const& name)
			: Blocks(backend.CreateShaderStruct(name + "::Paint"), backend.CreateShaderStruct(name + "::Output")) {}
		Blocks(Block rasterBlock, Block computeBlock)
			: paint(std::move(rasterBlock)), output(std::move(computeBlock))
		{
			Require(paint && output && paint->Parameters() && output->Parameters(), "missing versioned blocks");
			paint->SetValue("value", 1.f);
		}
	};

	auto Record(Outputs const& out, Blocks const& blocks, std::string const& name, bool draw = true, bool compute = true)
	{
		auto graph = castl::make_shared<GPUGraph>();
		if (draw && compute) graph->ScheduleData(out.buffer, Pixel{17,18,19,20});
		if (draw) nested_draw::Draw(*graph, out.image, {name + "::Raster"}, blocks.paint);
		if (compute)
		{
			blocks.output->SetBuffer("values", out.buffer);
			graph->Comp(ComputeBatch::New(false).Dispatch(ComputeDispatch::Create({name + "::Compute"}, 1, 1, 1)
				.SetParam("outputBlock", blocks.output)));
		}
		return graph;
	}

	struct Device
	{
		CRenderBackend& backend;
		IShaderLibraryMounts& mounts;
		TaskScheduler* scheduler;
		HMODULE module;
		std::string target;
		Artifact a, b;

		Device(CRenderBackend& device, TaskScheduler* tasks, bool vulkan, fs::path const& root,
			ShaderCompilerSlang::IShaderCompilerManager* compiler)
			: backend(device), mounts(dynamic_cast<IShaderLibraryMounts&>(device)), scheduler(tasks),
			  module(GetModuleHandleW(vulkan ? L"VulkanRenderBackend.dll" : L"D3D12RenderBackend.dll")),
			  target(vulkan ? "vulkan" : "d3d12"), a(Compile(module, compiler, root, vulkan, false)),
			  b(Compile(module, compiler, root, vulkan, true))
		{
			Require(a.digest != b.digest, "identical A and B");
			for (auto name : {mainLibrary, sideLibrary})
			{
				auto result = mounts.MountShaderLibrary(name, a.file, ShaderManifestPath(a.file));
				Require(result && result.digest == a.digest, target + " mount " + name + ": " + result.error);
				Current(name, a);
			}
		}

		Metadata Query() const
		{
			return {mounts.FindTargetLayout(mainLibrary, "Metadata.slang"),
				backend.FindShaderStructData("Versioned::Marker"), backend.FindShaderRootStructData("Versioned::Metadata")};
		}

		ShaderLibraryVersion Current(std::string const& name, Artifact const& expected) const
		{
			auto version = mounts.AcquireShaderLibrary(name);
			Require(version && version->name == name && version->digest == expected.digest &&
				mounts.OwnsShaderLibrary(version), target + " wrong version of " + name);
			CheckMarker(mounts.FindTargetLayoutAt(version, "Metadata.slang"), expected.b);
			CA_LOG("[TestShaderVersions] {} {} id={} {} {}", target, name, version->id,
				expected.b ? "B" : "A", version->digest);
			return version;
		}

		ShaderLibraryVersion Replace(ShaderLibraryVersion const& expected, Artifact const& next)
		{
			auto result = mounts.ReplaceShaderLibrary(mainLibrary, expected, next.file, ShaderManifestPath(next.file));
			Require(result && result.digest == next.digest, target + " replacement failed: " + result.error);
			auto now = Current(mainLibrary, next);
			Require(now != expected && now->id != expected->id, "reused generation");
			return now;
		}

		void Rejected(ShaderMountResult const& result, std::string const& name, std::string const& reason) const
		{
			Require(!result && result.error.starts_with(name + " [" + target + "] ") &&
				result.error.find(reason) != std::string::npos, target + " expected " + reason + ", got " + result.error);
			CA_LOG("[TestShaderVersions] rejected {}", result.error);
		}

		GPUCompletionSet Submit(castl::shared_ptr<GPUGraph> const& graph)
		{
			auto result = ExecuteGraphDeferred(backend, scheduler, graph);
			Require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
				result.deferred && result.points.Value(EGPUQueueType::eDirect),
				target + " missing deferred submission, error=" + std::to_string(int(result.error)));
			return result.points;
		}

		void Run(ShaderLibraryVersion const& expected, Artifact const& artifact, Blocks const* old = nullptr)
		{
			auto const& name = expected->name;
			if (!old) Require(Current(name, artifact) == expected, target + " changed identity " + name);
			Outputs out(backend);
			auto graph = old ? Record(out, *old, name) : Record(out, Blocks(backend, name), name);
			if (old) graph->UseShaderLibrary(expected);
			auto points = Submit(graph);
			Require(WaitGraphPoints(backend, points, timeoutNs) == GPUWaitStatus::Complete, target + " incomplete graph");
			out.Read(backend, artifact.b, target + " " + name + (old ? " pinned" : " current") +
				" id=" + std::to_string(expected->id) + " direct=" + std::to_string(points.Value(EGPUQueueType::eDirect)));
		}
	};

	#include "ShaderSnapshotTests.inc"

	void CheckOldBlocks(Device& d, ShaderLibraryVersion const& a, ShaderLibraryVersion const& b, Blocks const& old)
	{
		auto& mounts = d.mounts;
		auto layout = [&](ShaderLibraryVersion const& v) {
			tl::Modules modules;
			for (auto path : {"Raster.slang", "Compute.slang"})
			{
				auto* info = mounts.FindTargetLayoutAt(v, path);
				Require(info != nullptr, std::string("missing layout ") + path);
				modules.emplace(path, *info);
			}
			Bytes bytes;
			tl::AppendLayouts(bytes, modules);
			return bytes;
		};
		Require(layout(a) == layout(b), "A/B program layouts differ");
		CheckMarker(mounts.FindTargetLayoutAt(a, "Metadata.slang"), false);
		auto paint = mounts.ResolveShaderLayoutAt(a, "Paint", "Raster.slang", "scene->");
		auto output = mounts.ResolveShaderLayoutAt(a, "Output", "Compute.slang", "outputBlock->");
		Require(paint.generation == a && output.generation == a && !mounts.IsCurrent(paint) &&
			!mounts.IsCurrent(output), "old block layout identity");
		old.paint->Parameters()->CheckUse(paint);
		old.output->Parameters()->CheckUse(output);
		d.Run(a, d.a, &old);
		Blocks rebuilt(mounts.CreateShaderStructAt(paint), mounts.CreateShaderStructAt(output));
		d.Run(a, d.a, &rebuilt);
		d.Run(b, d.b);

		// Isolate each invalid operation. No upload or unrelated work can submit.
		for (bool draw : {true, false})
		{
			auto current = mounts.ResolveShaderLayout(mainLibrary, draw ? "Paint" : "Output");
			Require(current.generation == b && mounts.IsCurrent(current), "missing current block layout");
			shader_object_tests::Reject([&] {
				(draw ? old.paint : old.output)->Parameters()->CheckUse(current);
			}, {mainLibrary, "stale or foreign"});
			Outputs out(d.backend);
			auto graph = Record(out, old, mainLibrary, draw, !draw);
			auto result = ExecuteGraphDeferred(d.backend, d.scheduler, graph);
			Require(result.status == GraphStatus::Rejected && result.error == GraphError::Validation &&
				!result.submissions && !result.submittedMask && result.points.Empty(),
				d.target + " expected pre-submit rejection of old " + (draw ? "paint" : "output"));
			CA_LOG("[TestShaderVersions] {} stale {} block rejected before submission", d.target, draw ? "draw" : "dispatch");
		}
	}

	ShaderLibraryVersion Race(Device& d, ShaderLibraryVersion const& expected)
	{
		std::atomic<int> ready{0}, finished{0};
		std::atomic<bool> start{false};
		std::array<ShaderMountResult, 2> results;
		std::array<std::exception_ptr, 2> errors;
		std::array<std::jthread, 2> writers;
		for (int i = 0; i < 2; ++i)
		{
			writers[i] = std::jthread([&, i](std::stop_token stop) {
				++ready;
				while (!start.load())
				{
					if (stop.stop_requested()) return;
					std::this_thread::yield();
				}
				try
				{
					results[i] = d.mounts.ReplaceShaderLibrary(mainLibrary, expected, d.b.file, ShaderManifestPath(d.b.file));
				}
				catch (...) { errors[i] = std::current_exception(); }
				++finished;
			});
		}
		while (ready != 2) std::this_thread::yield();
		ShaderLibraryVersion winner;
		size_t aReads = 0, bReads = 0;
		auto observe = [&] {
			// Both lookups are relative to a single acquisition. A publication
			// between unrelated by-name lookups would be legal.
			auto version = d.mounts.AcquireShaderLibrary(mainLibrary);
			Require(version && version->name == mainLibrary, "publication exposed a missing library");
			bool b = version != expected;
			Require(version->digest == (b ? d.b.digest : d.a.digest), "inconsistent digest during publication");
			CheckMarker(d.mounts.FindTargetLayoutAt(version, "Metadata.slang"), b);
			auto ref = d.mounts.ResolveShaderLayoutAt(version, "Marker", "Metadata.slang");
			Require(ref.generation == version && ref.Root().path == (b ? "newBlock->" : "oldBlock->"),
				"inconsistent pinned layout during publication");
			if (b && !winner) winner = version;
			Require(!winner || winner == version, "publication exposed multiple winners or reverted");
			++(b ? bReads : aReads);
		};
		observe();
		start = true;
		do { observe(); std::this_thread::yield(); } while (finished != 2);
		for (auto& writer : writers) writer.join();
		for (auto const& error : errors) if (error) std::rethrow_exception(error);
		observe();
		Require(bool(results[0]) != bool(results[1]) && winner && winner->id != expected->id,
			"expected one winning replacement");
		auto success = results[0] ? 0 : 1;
		Require(results[success].digest == d.b.digest, "wrong winner digest");
		d.Rejected(results[1 - success], mainLibrary, stale);
		CA_LOG("[TestShaderVersions] {} one winner id={} A reads={} B reads={}", d.target, winner->id, aReads, bReads);
		return winner;
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	struct Gate
	{
		using Action = bool (*)(CRenderBackend*, int) noexcept;
		CRenderBackend& backend;
		Action action;
		std::atomic<bool> timedOut{false};
		bool armed = false, signaled = false;
		std::jthread watchdog;

		void Arm()
		{
			armed = action && action(&backend, 0);
			Require(armed, "could not arm graphics gate");
			watchdog = std::jthread([this](std::stop_token stop) {
				auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
				while (!stop.stop_requested() && std::chrono::steady_clock::now() < end)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				if (!stop.stop_requested())
				{
					timedOut = true;
					signaled = action(&backend, 1);
				}
			});
		}

		bool Open()
		{
			if (watchdog.joinable())
			{
				watchdog.request_stop();
				watchdog.join();
			}
			if (!signaled) signaled = action(&backend, 1);
			return signaled;
		}

		bool Release()
		{
			if (armed && Open() && action(&backend, 2)) armed = false;
			return !armed;
		}
		~Gate() { Release(); }
	};
#endif

	void Lifetime(Device& d, ShaderLibraryVersion const& previous)
	{
		auto old = d.Replace(previous, d.a);
		auto metadata = d.Query();
		metadata.Check(false);
		auto id = old->id;
		std::weak_ptr<ShaderLibraryGeneration const> lease(old);
		d.Run(old, d.a);
		Outputs unused(d.backend);
		auto discard = [&] {
			Blocks blocks(d.backend, mainLibrary);
			blocks.paint->SetValue("value", 0.25f);
			return Record(unused, blocks, mainLibrary);
		}();
		snapshots::Leases unsubmitted(discard);
#ifdef CA_SHADER_LIFETIME_PROBES
		using Mask = uint32_t (*)(CRenderBackend*, uint64_t) noexcept;
		auto mask = reinterpret_cast<Mask>(GetProcAddress(d.module, "TestShaderPipelineMask"));
		Require(mask && mask(&d.backend, id) == 3, d.target + " did not warm both pipelines");
		Outputs out(d.backend);
		auto graph = Record(out, Blocks(d.backend, mainLibrary), mainLibrary);
		snapshots::Leases snapshotsInFlight(graph);
		Gate gate{d.backend, reinterpret_cast<Gate::Action>(GetProcAddress(d.module, "TestGraphQueueGate"))};
		gate.Arm();
		auto points = d.Submit(graph);
		graph.reset();
#endif
		auto current = d.Replace(old, d.b);
		old.reset();
		Require(unsubmitted.Held(), "discarded snapshots were missing before graph release");
		discard.reset();
		Require(unsubmitted.Released(), "unsubmitted graph retained snapshots");
		CA_LOG("[TestShaderVersions] {} unsubmitted snapshots released after replacement", d.target);
#ifdef CA_SHADER_LIFETIME_PROBES
		auto pending = WaitGraphPoints(d.backend, points, 0);
		auto held = mask(&d.backend, id);
		auto alive = !lease.expired();
		auto frozen = snapshotsInFlight.Held();
		Require(gate.Open(), "failed to open queue gate");
		Require(WaitGraphPoints(d.backend, points, timeoutNs) == GPUWaitStatus::Complete && gate.Release(),
			"failed to drain gated submission");
		CA_LOG("[TestShaderVersions] {} id={} direct={} pending={} mask={} alive={} timeout={} then complete",
			d.target, id, points.Value(EGPUQueueType::eDirect), pending == GPUWaitStatus::Pending, held, alive,
			gate.timedOut.load());
		Require(!gate.timedOut && pending == GPUWaitStatus::Pending && held == 3 && alive,
			d.target + " old generation and GPU pipelines not held behind gate");
		Require(frozen, d.target + " pending submission lost frozen draw or dispatch");
		out.Read(d.backend, false, d.target + " gated A");
#else
		CA_LOG("[TestShaderVersions] {} queue gate and GPU pipeline lifetime unverified (CA_SHADER_LIFETIME_PROBES off)", d.target);
#endif
		for (int i = 0; i < 12; ++i)
		{
			d.Run(current, d.b);
			if (lease.expired()
#ifdef CA_SHADER_LIFETIME_PROBES
				&& mask(&d.backend, id) == 0 && snapshotsInFlight.Released()
#endif
			) break;
		}
#ifdef CA_SHADER_LIFETIME_PROBES
		Require(mask(&d.backend, id) == 0, d.target + " retained retired pipelines");
		Require(snapshotsInFlight.Released(), d.target + " retained completed snapshots");
		CA_LOG("[TestShaderVersions] {} frozen draw and dispatch held pending, released after completion", d.target);
		CA_LOG("[TestShaderVersions] {} id={} retired mask=0", d.target, id);
#endif
		Require(lease.expired(), d.target + " retained old generation");
		d.Query().Check(true);
		metadata.Check(false);
		CA_LOG("[TestShaderVersions] {} id={} expired, old raw layout, type and root remain readable", d.target, id);
	}

	void Exercise(Device& d, Device& peer)
	{
		auto a = d.Current(mainLibrary, d.a);
		auto side = d.Current(sideLibrary, d.a);
		auto foreign = peer.Current(mainLibrary, peer.a);
		auto foreignSide = peer.Current(sideLibrary, peer.a);
		Require(!d.mounts.OwnsShaderLibrary(foreign), "accepted foreign owner");
		auto owned = d.backend.CreateRecordingGraph();
		try
		{
			owned->UseShaderLibrary(foreign);
			throw std::runtime_error("accepted foreign recording version");
		}
		catch (std::invalid_argument const& ex)
		{
			Require(std::string_view(ex.what()).find("foreign recording context") != std::string_view::npos, ex.what());
			CA_LOG("[TestShaderVersions] rejected {}", ex.what());
		}
		owned->UseShaderLibrary(a);
		owned.reset();
		auto controls = [&] {
			d.Run(side, d.a);
			peer.Run(foreign, peer.a);
			peer.Run(foreignSide, peer.a);
		};
		auto checkA = [&] {
			d.Run(a, d.a);
			controls();
		};
		checkA();
		auto const& file = d.b.file;
		auto manifest = ShaderManifestPath(file);
		d.Rejected(d.mounts.MountShaderLibrary(mainLibrary, file, manifest), mainLibrary, "Duplicate library name");
		checkA();
		d.Rejected(d.mounts.ReplaceShaderLibrary("NotMounted", a, file, manifest), "NotMounted", "Shader library not mounted");
		Require(!d.mounts.AcquireShaderLibrary("NotMounted"), "failed replacement created a library");
		checkA();
		for (auto const& invalid : {side, foreign})
		{
			d.Rejected(d.mounts.ReplaceShaderLibrary(mainLibrary, invalid, file, manifest), mainLibrary, stale);
			checkA();
		}
		auto invalidFile = [&](fs::path const& candidate, fs::path const& meta, char const* why) {
			d.Rejected(d.mounts.ReplaceShaderLibrary(mainLibrary, a, candidate, meta), mainLibrary, why);
			checkA();
		};
		invalidFile(peer.b.file, ShaderManifestPath(peer.b.file), "Manifest targets ");
		invalidFile(file, ShaderManifestPath(d.a.file), "SHA-256 mismatch");
		auto truncated = DamagedCopy(d.b, d.target, false);
		auto conflict = DamagedCopy(d.b, d.target, true);
		invalidFile(truncated, ShaderManifestPath(truncated), "Invalid serialized shader library");
		invalidFile(conflict, ShaderManifestPath(conflict), "duplicate or missing layout path");
		auto damaged = [&](Damage damage, char const* why) {
			auto candidate = DamagedProgram(d.b, d.target, damage);
			invalidFile(candidate, ShaderManifestPath(candidate), why);
		};
		damaged(Damage::Reference, "Missing shader program for entry");
		damaged(Damage::Stage, "Shader program stage mismatch");
		damaged(Damage::Payload, "Shader program content mismatch");

		ShaderLibraryVersion winner;
		{
			Blocks retained(d.backend, mainLibrary);
			snapshots::BeforeSwitch recorded(d);
			auto b = d.Replace(a, d.b);
			recorded.AfterSwitch(d);
			d.Run(b, d.b);
			controls();
			CheckOldBlocks(d, a, b, retained);
			d.Rejected(d.mounts.ReplaceShaderLibrary(mainLibrary, a, d.a.file, ShaderManifestPath(d.a.file)),
				mainLibrary, stale);
			d.Run(b, d.b);
			controls();

			auto again = d.Replace(b, d.a);
			recorded.late.Check(d, true, "unowned replay B after restoring A");
			Require(again != a && again->id != a->id && again->digest == a->digest, "A-B-A reused old generation");
			d.Rejected(d.mounts.ReplaceShaderLibrary(mainLibrary, a, file, manifest), mainLibrary, stale);
			d.Run(again, d.a);
			controls();
			winner = Race(d, again);
		}
		a.reset();
		d.Run(winner, d.b);
		controls();
		Lifetime(d, winner);
		controls();
		auto restored = d.Replace(d.Current(mainLibrary, d.b), d.a);
		d.Run(restored, d.a);
		controls();
	}
}

static void TestShaderVersions(TestContext& ctx)
{
	using namespace shader_version_tests;
	auto* first = ShaderObjectBackend(ctx, ctx.backendName == "vulkan");
	auto* second = ShaderObjectBackend(ctx, ctx.backendName != "vulkan");
	auto* compiler = ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	Require(first && second && first != second && compiler, "missing named backends or shader compiler");
	auto root = cacore::CascadedTemp::Root() / ("shader-versions-" + std::to_string(GetCurrentProcessId()) +
		"-" + std::to_string(GetTickCount64()));
	WriteModules(root / "A/src", false);
	WriteModules(root / "B/src", true);
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Device primary(*first, scheduler.get(), ctx.backendName == "vulkan", root, compiler);
	Device other(*second, scheduler.get(), ctx.backendName != "vulkan", root, compiler);
	Exercise(primary, other);
	Exercise(other, primary);
	CA_LOG("[TestShaderVersions] {} then {} verified independent shader replacements", primary.target, other.target);
}
