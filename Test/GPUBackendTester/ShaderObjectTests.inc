#include <ShaderParameters.h>
#include <ShaderLayoutContract.h>
#include "../ShaderParameters/Typed/Typed.g.h"
#include <vector>

static CRenderBackend* ShaderObjectBackend(TestContext& ctx, bool vulkan)
{
	return ctx.pModuleManager->GetInstance<CRenderBackend>(
		vulkan ? CANAME("RenderBackend_Vulkan") : CANAME("RenderBackend_D3D12"));
}

namespace shader_object_tests
{
	namespace fs = std::filesystem;

	using Probe = Tester::Drawing::Probe;
	using Record = Tester::ProbeData;
	using Target = decltype(Probe::CreateObjects(std::declval<CRenderBackend&>(), "Shared", 3));

	template<class Buffer, class Data>
	concept Schedules = requires(GPUGraph& graph, Buffer const& buffer, Data const& data) {
		graph.ScheduleData(buffer, data);
	};
	template<class Buffer, class Data>
	concept AllocatesAndUploads = requires(GPUGraph& graph, Buffer const& buffer, Data const& data) {
		graph.AllocAndUploadBuffer(buffer, data);
	};

	template<class Data>
	constexpr bool TypedOnly = Schedules<Target, Data> && !Schedules<BufferHandle, Data> &&
		!AllocatesAndUploads<Target, Data> && !AllocatesAndUploads<BufferHandle, Data>;
	static_assert(TypedOnly<Record[2]> && TypedOnly<std::array<Record, 2>> && TypedOnly<std::vector<Record>>);
	static_assert(TypedOnly<std::span<Record>> && TypedOnly<std::span<Record const>>);
	static_assert(!Schedules<Target, std::array<Tester::SamplePair, 2>>);
	static_assert(!Schedules<Target, std::span<uint32_t const>>);
	static_assert(!Schedules<ShaderBuffer<uint32_t>, std::vector<Record>>);
	template<class T>
	constexpr bool RejectErased = !Schedules<BufferHandle, T> && !AllocatesAndUploads<BufferHandle, T>;
	static_assert(RejectErased<std::vector<std::array<Record, 2>>> && RejectErased<std::span<Record[2]>>);
	using V4 = ShaderVector<float, 4>;
	using M22 = ShaderMatrix<float, 2, 2>;
	using M23 = ShaderMatrix<float, 2, 3>;
	using M32 = ShaderMatrix<float, 3, 2>;
	static_assert(TypedOnly<std::vector<Record>> && RejectErased<std::vector<M22>>);
	static_assert(Schedules<ShaderBuffer<V4>, std::vector<V4>> && Schedules<ShaderBuffer<M23>, std::vector<M23>>);
	static_assert(!Schedules<ShaderBuffer<V4>, std::vector<M22>> && !Schedules<ShaderBuffer<M22>, std::vector<V4>>);
	static_assert(!Schedules<ShaderBuffer<M23>, std::vector<M32>> && !Schedules<ShaderBuffer<M32>, std::vector<M23>>);
	struct Vertex { float x, y, z; };
	static_assert(Schedules<BufferHandle, std::vector<std::array<Vertex, 2>>>);
	static_assert(Schedules<BufferHandle, std::vector<Vertex>> &&
		AllocatesAndUploads<BufferHandle, std::vector<Vertex>>);
	static_assert(requires(GPUGraph& graph, BufferHandle const& buffer, Record const* records) {
		graph.ScheduleData(buffer, records, 2 * sizeof(Record));
	});

	template<class Action>
	void Reject(Action action, std::initializer_list<std::string_view> details)
	{
		try { action(); }
		catch (std::invalid_argument const& error)
		{
			for (auto detail : details)
				if (std::string_view(error.what()).find(detail) == std::string_view::npos)
					throw std::runtime_error("Missing " + std::string(detail) + " in diagnostic: " + error.what());
			CA_LOG("[TestShaderObjects] rejected {}", error.what());
			return;
		}
		throw std::runtime_error("Expected rejection for " + std::string(*details.begin()));
	}

	void WriteModules(fs::path const& src)
	{
		fs::create_directories(src);
		{
			std::ofstream file(src / "Multi.slang");
			file.exceptions(std::ios::failbit | std::ios::badbit);
			file << R"(
				struct Sub { float value; StructuredBuffer<float> numbers; };
				struct Multi { Sub part; SamplerState filters[2]; Texture2D<float4> tex; };
				ParameterBlock<Multi> multi;
				[shader("fragment")] float4 frag(float4 pos : SV_Position):SV_Target {
					return multi.tex.Sample(multi.filters[0], pos.xy) * multi.part.value
						+ multi.tex.Sample(multi.filters[1], pos.xy) * multi.part.numbers[0];
				}
			)";
			file.close();
		}
		for (std::string major : {"row", "column"})
		{
			// Square matrices deliberately have equal size and stride. Only the
			// target layout's orientation distinguishes the two declarations.
			std::ofstream file(src / (major + ".slang"));
			file.exceptions(std::ios::failbit | std::ios::badbit);
			file << "struct Transform { " << major << "_major float4x4 basis; };\n"
				"ParameterBlock<Transform> " << major << "Block;\n"
				"[shader(\"fragment\")] float4 frag(float4 p:SV_Position):SV_Target {"
				"return mul(" << major << "Block.basis, p); }\n";
			file.close();
		}
		// The three buffer element types have identical fields and stride.
		// Change only the matrix orientation or only the record type name.
		for (std::string variant : {"row", "column", "renamed"})
		{
			std::ofstream file(src / ("Buffer_" + variant + ".slang"));
			file.exceptions(std::ios::failbit | std::ios::badbit);
			auto name = variant == "renamed" ? "AnotherMatrix" : "MatrixRecord";
			auto major = variant == "column" ? "column_major" : "row_major";
			file << "struct " << name << " { " << major << " float4x4 basis; };\n"
				"struct MatrixBindings { StructuredBuffer<" << name << "> source; StructuredBuffer<"
				<< name << "> values; };\nParameterBlock<MatrixBindings> matrices;\n"
				"[shader(\"fragment\")] float4 frag(float4 p:SV_Position):SV_Target {"
				"return mul(matrices.source[0].basis, p) + mul(matrices.values[0].basis, p); }\n";
			file.close();
		}
		for (std::string name : {"First", "Second"})
		{
			std::ofstream file(src / (name + ".slang"));
			file.exceptions(std::ios::failbit | std::ios::badbit);
			file << R"(
				struct Inputs { float gain; StructuredBuffer<float> values; Texture2D<float4> pixels; };
				ParameterBlock<Inputs> inputs;
				[shader("fragment")] float4 frag():SV_Target {
					return inputs.pixels.Load(int3(0,0,0)) * inputs.values[0] * inputs.gain;
				}
			)";
			file.close();
		}
	}

	struct Instance
	{
		CRenderBackend& backend;
		IShaderLibraryMounts& mounts;
		ShaderLayoutRef layout;
		castl::shared_ptr<ShaderStruct> block;
		BufferHandle values;
		ImageHandle pixels;
		float gain;

		Instance(CRenderBackend& device, bool vulkan, fs::path const& root,
			ShaderCompilerSlang::IShaderCompilerManager* compiler)
			: backend(device), mounts(dynamic_cast<IShaderLibraryMounts&>(device)), gain(vulkan ? 17.f : 43.f)
		{
			auto module = GetModuleHandleW(vulkan ? L"VulkanRenderBackend.dll" : L"D3D12RenderBackend.dll");
			using Compile = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
			auto compile = reinterpret_cast<Compile>(GetProcAddress(module, "CompileShaderLibrary"));
			auto assets = root / "assets";
			if (!compile || !compile(compiler, (root / "src").string().c_str(), assets.string().c_str()))
				throw std::runtime_error("Failed to compile TestShaderObjects modules");
			auto file = assets / (vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
			CheckShaderLibraryVersion(file, "shLib-v3");
			for (auto library : {"Shared", "Other"})
			{
				auto result = mounts.MountShaderLibrary(library, file, ShaderManifestPath(file));
				if (!result) throw std::runtime_error(result.error);
				CA_LOG("[TestShaderObjects] {} {} {}", library, file.string(), result.digest);
			}
			auto drift = root / "drift-assets";
			if (!compile(compiler, (root / "drift").string().c_str(), drift.string().c_str()))
				throw std::runtime_error("Failed to compile changed block container");
			auto changed = drift / file.filename();
			auto mounted = mounts.MountShaderLibrary("Drift", changed, ShaderManifestPath(changed));
			if (!mounted) throw std::runtime_error(mounted.error);
			auto original = mounts.ResolveShaderLayout("Shared", "TypedScene", "Shaders/Test/Typed.slang", "scene->");
			auto updated = mounts.ResolveShaderLayout("Drift", "TypedScene", "Shaders/Test/Typed.slang", "scene->");
			if (original.layout->nodes.at(original.Root().parent).kind != "parameterBlock" ||
				updated.layout->nodes.at(updated.Root().parent).kind != "constantBuffer" ||
				shader_layout::Describe(*original.layout, original.node).logical !=
					shader_layout::Describe(*updated.layout, updated.node).logical)
				throw std::runtime_error("Unexpected drift beyond block container");
			Reject([&] { Tester::Typed::Scene::Create(device, "Drift"); },
				{"Drift::Shaders/Test/Typed.slang", "scene->", "declaration mismatch"});
			layout = mounts.ResolveShaderLayout("Shared", "Inputs");
			if (!layout || !layout.generation || layout.layout->target != (vulkan ? "spirv" : "dxil"))
				throw std::runtime_error("Wrong backend layout for Shared::Inputs");
			block = backend.CreateShaderStruct("Shared::Inputs");
			if (!block || !block->Parameters()) throw std::runtime_error("Missing compatible Shared::Inputs");
			for (auto source : {"First.slang", "Second.slang"})
			{
				auto use = mounts.ResolveShaderLayout("Shared", "Inputs", source, "inputs->");
				if (!use || use.module != source) throw std::runtime_error("Missing compatible usage");
				block->Parameters()->CheckUse(use);
			}
			values = BufferHandle(backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, 4),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst));
			pixels = ImageHandle(backend.CreateGPUTexture(GPUTextureDescriptor::Create(4, 4,
				ETextureFormat::E_R8G8B8A8_UNORM), ETextureAccessType::eSampled | ETextureAccessType::eTransferDst));
			if (!values.GetExternalManagedBuffer() || !pixels.GetExternalManagedTexture())
				throw std::runtime_error("Missing external shader resources");
		}

		static_assert(!std::is_move_assignable_v<ShaderStruct> && !std::is_copy_assignable_v<ShaderStruct>);
		static_assert(!std::is_move_constructible_v<ShaderBlockOwner> && !std::is_move_assignable_v<ShaderBlockOwner>);
		static_assert(!std::is_copy_constructible_v<ShaderParameters> && !std::is_copy_assignable_v<ShaderParameters>);
		static_assert(!std::is_move_constructible_v<ShaderParameters> && !std::is_move_assignable_v<ShaderParameters>);
		castl::shared_ptr<ShaderStruct> multi;
		TextureSamplerDescriptor Filter(int i) const
		{
			return TextureSamplerDescriptor::Create(layout.layout->target == "spirv" ?
				ETextureSamplerFilterMode::eLinear : ETextureSamplerFilterMode::eNearest,
				static_cast<ETextureSamplerAddressMode>(i));
		}

		void CheckLinks()
		{
			multi = backend.CreateShaderStruct("Shared::Multi");
			auto first = backend.CreateShaderStruct("Shared::Sub");
			auto next = backend.CreateShaderStruct("Shared::Sub");
			if (!multi || !first || !next) throw std::runtime_error("Missing Multi/Sub");
			multi->SetSampler("filters", Filter(0), 0).SetSampler("filters", Filter(1), 1);
			multi->SetImage("tex", pixels, GPUTextureView::Create(0, 1, 0, 1));
			auto& params = *multi->Parameters();
			auto part = [&] { return params.Field("part"); };
			GPUGraph empty;
			BufferHandle stale(CANAME("Obsolete"));
			part().Field("numbers").SetBuffer(values);
			params.ValidateResources(empty);
			part().Field("numbers").SetBuffer(stale);
			auto checkStale = [&] {
				Reject([&] { params.ValidateResources(empty); }, {"numbers", "Obsolete", "missing"});
			};
			checkStale();
			first->SetBuffer("numbers", values);
			multi->SetStruct("part", first);
			first->SetValue("value", gain + 1);
			if (part().Field("value").Read<float>() != gain + 1) throw std::runtime_error("Stale parent");
			part().Field("value").Set(gain + 2);
			if (first->ReadFloat("value") != gain + 2) throw std::runtime_error("Stale child");
			params.ValidateResources(empty);
			first->SetBuffer("numbers", stale);
			checkStale();
			next->SetBuffer("numbers", values).SetValue("value", gain + 3);
			multi->SetStruct("part", next);
			first->SetValue("value", -5.f);
			params.ValidateResources(empty);
			VerifyLinks();
			CA_LOG("[TestShaderObjects] {} linked child and sampler slots verified", layout.layout->target);
		}
		void VerifyLinks() const
		{
			auto root = multi->Parameters()->Root();
			auto part = root.Field("part");
			float raw = 0;
			std::memcpy(&raw, root.Bytes().data() + part.Offset(), sizeof(raw));
			if (raw != gain + 3 || part.Field("value").Read<float>() != gain + 3 ||
				part.Field("numbers").Buffer().GetExternalManagedBuffer() != values.GetExternalManagedBuffer() ||
				root.Field("tex").Image().GetExternalManagedTexture() != pixels.GetExternalManagedTexture())
				throw std::runtime_error("Rebound object mismatch");
			for (int i = 0; i != 2; ++i)
			{
				auto s = root.Field("filters").Element(i);
				if (s.Index() != i || s.Sampler() != Filter(i)) throw std::runtime_error("Sampler slot mismatch");
			}
		}
		void CheckVariants()
		{
			Reject([&] { backend.CreateShaderStruct("Shared::Transform"); },
				{"Shared::Transform", "ambiguous", "row.slang:rowBlock->", "column.slang:columnBlock->"});
			Reject([&] { mounts.ResolveShaderLayout("Shared", "Transform", "row.slang", "columnBlock->"); },
				{"Shared::Transform", "row.slang", "columnBlock->"});
			for (std::string major : {"row", "column"})
			{
				auto module = major + ".slang";
				auto path = major + "Block->";
				auto ref = mounts.ResolveShaderLayout("Shared", "Transform", module, path);
				if (!ref || ref.module != module || ref.Root().path != path || !mounts.IsCurrent(ref))
					throw std::runtime_error("Wrong explicit layout for " + module);
				auto exact = mounts.CreateShaderStructAt(ref);
				if (!exact || !exact->Parameters() ||
					exact->Parameters()->Root().Field("basis").Type().major != major)
					throw std::runtime_error("Wrong matrix orientation for " + module);
				auto opposite = mounts.ResolveShaderLayout("Shared", "Transform",
					major == "row" ? "column.slang" : "row.slang");
				Reject([&] { exact->Parameters()->CheckUse(opposite); }, {"incompatible", opposite.Root().path});
				exact->Parameters()->CheckUse(ref);
				CA_LOG("[TestShaderObjects] {} {}:{} {} major", ref.layout->target, module, path, major);
			}
		}

		void Verify() const
		{
			auto root = block->Parameters()->Root();
			if (!mounts.IsCurrent(layout) || !mounts.IsCurrent(block->Parameters()->Layout()) ||
				root.Field("gain").Read<float>() != gain ||
				root.Field("values").Buffer().GetExternalManagedBuffer() != values.GetExternalManagedBuffer() ||
				root.Field("pixels").Image().GetExternalManagedTexture() != pixels.GetExternalManagedTexture() ||
				root.Field("pixels").View() != GPUTextureView::Create(0, 1, 0, 1))
				throw std::runtime_error(layout.layout->target + ": shared object changed");
		}

		void CheckFailures(Instance const& other)
		{
			auto reject = [&](auto action, std::initializer_list<std::string_view> details) {
				Reject(action, details);
				Verify();
				other.Verify();
			};
			reject([&] { block->SetBuffer("values", other.values); }, {"inputs->.values", "owner"});
			reject([&] { block->SetImage("pixels", other.pixels, GPUTextureView::Create(0, 1, 0, 1)); },
				{"inputs->.pixels", "owner"});
			reject([&] { block->SetBuffer("pixels", values); }, {"inputs->.pixels", "buffer field"});
			reject([&] { block->SetImage("values", pixels, GPUTextureView::Create(0, 1, 0, 1)); },
				{"inputs->.values", "texture field"});
			reject([&] { block->SetImage("pixels", pixels, GPUTextureView::Create(1, 1, 0, 1)); },
				{"inputs->.pixels", "view"});
			reject([&] { block->SetValue("gain", uint32_t{99}); }, {"inputs->.gain", "float32", "uint32"});

			// These allocations belong to the right instance and have the same
			// byte extent as the originals. Only the stride or usage is wrong.
			auto wide = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(2, 8),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst);
			auto vertex = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, 4),
				EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst);
			auto attachment = backend.CreateGPUTexture(pixels.GetExternalManagedTexture()->GetDescriptor(),
				ETextureAccessType::eRT | ETextureAccessType::eTransferDst);
			if (!wide || !vertex || !attachment) throw std::runtime_error("Failed to allocate negative controls");
			reject([&] { block->SetBuffer("values", BufferHandle(wide)); }, {"inputs->.values", "stride"});
			reject([&] { block->SetBuffer("values", BufferHandle(vertex)); }, {"inputs->.values", "usage"});
			reject([&] { block->SetImage("pixels", attachment); }, {"inputs->.pixels", "usage"});

			auto wrong = layout;
			// Keep the original library, module and layout. Substitute only
			// the generation from another real mount of this exact artifact.
			wrong.generation = mounts.ResolveShaderLayout("Other", "Inputs").generation;
			if (!wrong.generation || mounts.IsCurrent(wrong) || mounts.IsCurrent(other.layout))
				throw std::runtime_error("Foreign or mismatched generation reported current");
			for (auto const& invalid : {other.layout, wrong})
			{
				reject([&] { mounts.CreateShaderStructAt(invalid); }, {"Shared", invalid.module, "stale or foreign"});
				reject([&] { block->Parameters()->CheckUse(invalid); }, {"Shared", layout.module, "stale or foreign"});
			}
		}
	};
	void CheckBufferLayouts(Instance& device)
	{
		auto block = [&](std::string variant) {
			auto layout = device.mounts.ResolveShaderLayout("Shared", "MatrixBindings",
				"Buffer_" + variant + ".slang", "matrices->");
			auto result = device.mounts.CreateShaderStructAt(layout);
			if (!result || !result->Parameters()) throw std::runtime_error("Missing MatrixBindings");
			auto ref = result->Parameters()->Field("values").Layout();
			auto const& nodes = ref.layout->nodes;
			if (ref.Root().elementStride != 64 ||
				nodes.at(ref.node + 1).typeName != (variant == "renamed" ? "AnotherMatrix" : "MatrixRecord") ||
				nodes.at(ref.node + 2).major != (variant == "column" ? "column" : "row"))
				throw std::runtime_error("Unexpected matrix buffer control: " + variant);
			return result;
		};
		auto row = block("row");
		BufferHandle erased(device.backend.CreateShaderBuffer(row, "source", 3));
		row->SetBuffer("values", erased);
		for (auto variant : {"column", "renamed"})
		{
			auto other = block(variant);
			auto original = device.backend.CreateShaderBuffer(other, "source", 3);
			other->SetBuffer("values", BufferHandle(original));
			Reject([&] { other->SetBuffer("values", erased); },
				{"matrices->.values", "incompatible shader buffer element layout"});
			if (other->Parameters()->Field("values").Buffer().GetExternalManagedBuffer() != original)
				throw std::runtime_error("Rejected matrix buffer replaced the prior binding");
			CA_LOG("[TestShaderObjects] {} rejected equal-stride {} buffer", device.layout.layout->target, variant);
		}
	}

	constexpr std::array<unsigned char, 4> prefix{0x12, 0x34, 0x56, 0x78};

	// Check the complete published record as well as the pending and copied data.
	void CheckPrefix(GPUGraph const& graph, BufferHandle const& buffer)
	{
		auto const& uploads = graph.GetDataTransfers();
		auto const& bytes = graph.GetUploadDataHolder().m_Data;
		if (graph.PendingUploadBytes() || graph.GetGraphStages().size() != 1 ||
			graph.GetGraphStages().front() != GPUGraph::EGraphStageType::eTransferPass ||
			graph.GetPassIndices().size() != 1 || graph.GetPassIndices().front() != 0 ||
			uploads.size() != 1 || uploads.front().m_BufferDataUploads.size() != 1 ||
			!uploads.front().m_ImageDataUploads.empty() || !uploads.front().m_ExternalTextureTransfers.empty() ||
			!graph.GetBufferManager().GetHandleNameToDesc().empty() ||
			bytes.size() != prefix.size() || !std::equal(prefix.begin(), prefix.end(), bytes.data()))
			throw std::runtime_error("Unexpected graph changes after empty or rejected upload");
		auto const& [handle, data] = uploads.front().m_BufferDataUploads.front();
		if (handle.GetExternalManagedBuffer() != buffer.GetExternalManagedBuffer() ||
			data.dataIndex || data.dstOffset || !data.copied || data.pData || data.storage || data.dataSize != prefix.size())
			throw std::runtime_error("Existing upload was modified");
	}

	void CheckWriterRollback(Instance& device)
	{
		struct Interrupted {};
		static thread_local GPUGraph const* writing;
		static thread_local unsigned calls;
		auto writer = [](std::span<uint32_t const> records, std::span<unsigned char> bytes) {
			if (records.size() != 2 || bytes.size() != records.size_bytes() ||
				writing->PendingUploadBytes() != bytes.size())
				throw std::runtime_error("Writer did not receive one complete pending batch");
			std::memcpy(bytes.data(), records.data(), sizeof(uint32_t));
			if (++calls == 1) throw Interrupted{};
			std::memcpy(bytes.data() + sizeof(uint32_t), records.data() + 1, sizeof(uint32_t));
		};
		auto block = device.backend.CreateShaderStruct("Shared::TypedScene");
		auto weights = ShaderBuffer<uint32_t>::Create(device.backend, block, "weights", 3, writer);
		BufferHandle erased(weights.Resource());
		auto graph = device.backend.CreateRecordingGraph();
		graph->ScheduleData(erased, prefix.data(), prefix.size());
		CheckPrefix(*graph, erased);
		std::array<uint32_t, 2> values{0x81234567u, 0xfedcba98u};
		Reject([&] { graph->ScheduleData(erased, values); }, {"typed shader buffer"});
		CheckPrefix(*graph, erased);
		Reject([&] { graph->AllocAndUploadBuffer(erased, values); }, {"typed shader buffer"});
		CheckPrefix(*graph, erased);
		writing = graph.get();
		calls = 0;
		try
		{
			graph->ScheduleData(weights, values, 1);
			throw std::runtime_error("Writer exception was swallowed");
		}
		catch (Interrupted const&) {}
		CheckPrefix(*graph, erased);
		graph->ScheduleData(weights, values, 1);
		writing = nullptr;
		auto const& uploads = graph->GetDataTransfers().at(0).m_BufferDataUploads;
		auto const& [handle, data] = uploads.at(1);
		if (calls != 2 || graph->PendingUploadBytes() || graph->GetGraphStages().size() != 1 ||
			uploads.size() != 2 || handle.GetExternalManagedBuffer() != weights.Resource() ||
			!data.storage || data.pData != data.storage.get() || data.copied || data.dstOffset != 4 ||
			data.dataSize != sizeof(values) || std::memcmp(data.pData, values.data(), sizeof(values)))
			throw std::runtime_error("Writer retry did not publish exactly one complete owned batch");
		CA_LOG("[TestShaderObjects] {} interrupted with 8 pending bytes, rolled back and retried",
			device.layout.layout->target);
	}

	void CheckTypedUploads(Instance& device, Instance& other, fs::path const& root, bool vulkan)
	{
		CheckBufferLayouts(device);
		CheckWriterRollback(device);

		auto target = Probe::CreateObjects(device.backend, "Shared", 3);
		auto foreign = Probe::CreateObjects(other.backend, "Shared", 3);
		auto old = Probe::CreateObjects(device.backend, "Other", 3);
		auto graph = device.backend.CreateRecordingGraph();
		auto block = device.backend.CreateShaderStruct("Shared::ProbeParameters");
		BufferHandle erased(target.Resource());
		block->SetBuffer("objects", erased);
		graph->ScheduleData(erased, prefix.data(), prefix.size());
		auto unchanged = [&] {
			CheckPrefix(*graph, erased);
			if (block->Parameters()->Field("objects").Buffer().GetExternalManagedBuffer() != target.Resource())
				throw std::runtime_error("Rejected buffer replaced the current probe");
		};
		auto reject = [&](auto action, std::initializer_list<std::string_view> details) {
			Reject(action, details);
			unchanged();
		};
		auto outside = [&](auto action) {
			try { action(); }
			catch (std::out_of_range const& error)
			{
				if (std::string_view(error.what()).find("capacity") == std::string_view::npos) throw;
				unchanged();
				return;
			}
			throw std::runtime_error("Out-of-range shader upload accepted");
		};

		std::array<Record, 2> records{};
		for (int i = 0; i != 2; ++i)
		{
			records[i].axes[2] = 10.f + i;
			records[i].axes[3] = 20.f + i;
			records[i].samples[2][1] = 30.f + i;
			records[i].pair.weight = 40.f + i;
		}
		std::span<Record const> empty;
		unchanged();
		graph->ScheduleData(target, empty, 3);
		unchanged();
		outside([&] { graph->ScheduleData(target, empty, 4); });
		outside([&] { graph->ScheduleData(target, records, 2); });
		outside([&] { graph->ScheduleData(target, records, UINT64_MAX); });
		// Exercise excessive record counts without constructing an invalid span.
		outside([&] { graph->ReserveShaderUpload(target.Resource(), UINT64_MAX, 1); });
		for (uint64_t capacity : {uint64_t{0}, uint64_t{UINT32_MAX} + 1, uint64_t{UINT64_MAX}})
			reject([&] { Probe::CreateObjects(device.backend, "Shared", capacity); },
				{"probe->.objects", "invalid shader buffer capacity"});
		reject([&] { graph->ReserveShaderUpload(device.values.GetExternalManagedBuffer(), 0, 0); },
			{"shader buffer identity"});
		reject([&] { graph->ScheduleData(foreign, empty); }, {"probe->.objects", "foreign shader buffer"});
		reject([&] { graph->ScheduleData(foreign, records); }, {"probe->.objects", "foreign shader buffer"});
		reject([&] { block->SetBuffer("objects", BufferHandle(foreign.Resource())); }, {"probe->.objects", "owner"});
		reject([&] { block->SetBuffer("objects", BufferHandle(old.Resource())); },
			{"probe->.objects", "shader buffer generation"});

		// Republish the same bytes under the same name. Only the generation changes.
		auto previous = device.mounts.AcquireShaderLibrary("Other");
		auto file = root / "assets" / (vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
		auto replacement = device.mounts.ReplaceShaderLibrary("Other", previous, file, ShaderManifestPath(file));
		auto current = device.mounts.AcquireShaderLibrary("Other");
		if (!replacement || !current || current == previous || current->digest != previous->digest)
			throw std::runtime_error("Expected a new generation of identical bytes: " + replacement.error);
		reject([&] { graph->ScheduleData(old, empty); }, {"probe->.objects", "stale"});
		reject([&] { graph->ScheduleData(old, records); }, {"probe->.objects", "stale"});
		auto updated = device.backend.CreateShaderStruct("Other::ProbeParameters");
		auto fresh = Probe::CreateObjects(device.backend, "Other", 3);
		updated->SetBuffer("objects", BufferHandle(fresh.Resource()));
		reject([&] { updated->SetBuffer("objects", BufferHandle(old.Resource())); },
			{"probe->.objects", "shader buffer generation"});
		if (updated->Parameters()->Field("objects").Buffer().GetExternalManagedBuffer() != fresh.Resource())
			throw std::runtime_error("Stale target replaced the new generation");
		graph->ScheduleData(fresh, empty);
		unchanged();

		graph->ScheduleData(target, records, 1);
		records = {};
		constexpr std::array<unsigned char, 4> suffix{0x90, 0xab, 0xcd, 0xef};
		graph->ScheduleData(erased, suffix.data(), suffix.size(), 4);
		::shader_upload_tests::Check(*graph, vulkan);
		CA_LOG("[TestShaderObjects] {} checked empty, overflow, owner and generation {} -> {}, stride={}",
			device.layout.layout->target, previous->id, current->id, target.Stride());
	}

	void TypedObjects(Instance& vk, Instance& dx)
	{
		using Scene = Tester::Typed::Scene;
		auto create = [](Instance& d) {
			auto source = Scene::Create(d.backend, "Shared");
			auto saved = source.light;
			Scene moved(std::move(source));
			saved.gain = d.gain;
			moved.weights = d.values.GetExternalManagedBuffer();
			return std::pair{std::move(moved), saved};
		};
		auto [first, vkLight] = create(vk);
		auto [second, dxLight] = create(dx);
		vkLight.gain = vk.gain + 2;
		dxLight.gain = dx.gain + 2;

		auto test = [](Instance& d, Scene& scene, Instance& other) {
			auto texture = d.pixels.GetExternalManagedTexture();
			auto make = [&] { return d.backend.CreateGPUTexture(texture->GetDescriptor(),
				ETextureAccessType::eSampled | ETextureAccessType::eTransferDst); };
			auto a = make(), b = make();
			scene.materials[0].albedo = a;
			scene.materials[1].albedo = b;
			auto batch = DrawCallBatch::New();
			Reject([&] { batch.SetParam(CANAME("scene"), scene); }, {"materials[2].albedo"});
			try
			{
				scene.materials[3].albedo = texture;
				throw std::runtime_error("Typed array accepted element 3");
			}
			catch (std::out_of_range const&) {}
			scene.materials[2].albedo = texture;
			Reject([&] { scene.materials[2].albedo = other.pixels.GetExternalManagedTexture(); }, {"owner"});
			castl::shared_ptr<ShaderStruct> direct = scene;
			auto child = d.backend.CreateShaderStruct("Shared::TypedMaterial");
			Reject([&] { direct->SetStruct("#0:materials/2", child); }, {"direct field name"});
			batch.SetParam(CANAME("scene"), scene);
			scene.light.gain = -1.f;
			scene.materials[2].albedo = b;
			auto const& block = batch.FrozenParameters().at(CANAME("scene"));
			auto const& layout = block->Parameters()->Layout();
			auto root = block->Parameters()->Root();
			auto images = root.Field("materials");
			if (!block->IsFrozen() || layout.generation != d.layout.generation || layout.module != "Shaders/Test/Typed.slang" ||
				layout.Root().path != "scene->" || layout.layout->target != d.layout.layout->target ||
				images.Element(0).Field("albedo").Image().GetExternalManagedTexture() != a ||
				images.Element(1).Field("albedo").Image().GetExternalManagedTexture() != b ||
				images.Element(2).Field("albedo").Image().GetExternalManagedTexture() != texture ||
				root.Field("weights").Buffer().GetExternalManagedBuffer() != d.values.GetExternalManagedBuffer() ||
				root.Field("light").Field("gain").Read<float>() != d.gain + 2 || scene.light.gain.Get() != -1.f)
				throw std::runtime_error("Generated object and native snapshot disagree");
			auto plan = ResolveShaderBindings(*layout.layout, [&](std::string const& name) {
				return name == "scene" ? block->Parameters() : nullptr;
			});
			auto found = std::find_if(plan.begin(), plan.end(), [](auto const& r) { return r.kind == ShaderBindingKind::Image; });
			if (found == plan.end() || found->count != 3 ||
				found->elements.at(2).image.GetExternalManagedTexture() != texture)
				throw std::runtime_error("Typed shader image plan mismatch");
			CA_LOG("[TestShaderObjects] typed {} Shared::{} gain={} image slot={} elements=3", layout.layout->target,
				layout.module, d.gain + 2, found->slot);
		};
		test(vk, first, dx);
		test(dx, second, vk);
		if (vkLight.gain.Get() != -1.f || dxLight.gain.Get() != -1.f)
			throw std::runtime_error("Lost moved proxy");
	}
}

static void TestShaderObjects(TestContext& ctx)
{
	TestShaderParameterCursors(ctx);
	using namespace shader_object_tests;
	auto* vulkan = ShaderObjectBackend(ctx, true);
	auto* d3d12 = ShaderObjectBackend(ctx, false);
	auto* compiler = ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	if (!vulkan || !d3d12 || vulkan == d3d12 || !compiler)
		throw std::runtime_error("Missing distinct named rendering instances or shader compiler");
	auto root = cacore::CascadedTemp::Root() / ("shader-objects-" + std::to_string(GetCurrentProcessId()) +
		"-" + std::to_string(GetTickCount64()));
	WriteModules(root / "src");
	fs::create_directories(root / "src/Shaders/Test");
	fs::copy(fs::path(ctx.resourcePath).parent_path() / "Test/ShaderParameters/Typed/Shaders/Test", root / "src/Shaders/Test");
	{
		fs::create_directories(root / "drift/Shaders/Test");
		std::ifstream input(root / "src/Shaders/Test/Typed.slang");
		std::string shader((std::istreambuf_iterator<char>(input)), {});
		std::string pb = "ParameterBlock<TypedScene>";
		shader.replace(shader.find(pb), pb.size(), "ConstantBuffer<TypedScene>");
		std::ofstream output(root / "drift/Shaders/Test/Typed.slang");
		output.exceptions(std::ios::failbit | std::ios::badbit);
		output << shader;
		output.close();
	}
	Instance vk(*vulkan, true, root, compiler);
	vk.block->SetValue("gain", vk.gain);
	Instance dx(*d3d12, false, root, compiler);
	dx.block->SetValue("gain", dx.gain).SetBuffer("values", dx.values);
	vk.block->SetBuffer("values", vk.values).SetImage("pixels", vk.pixels, GPUTextureView::Create(0, 1, 0, 1));
	dx.block->SetImage("pixels", dx.pixels, GPUTextureView::Create(0, 1, 0, 1));
	vk.Verify();
	dx.Verify();
	vk.CheckLinks();
	dx.CheckLinks();
	for (auto* instance : {&vk, &dx})
	{
		Reject([&] { instance->multi->SetSampler("filters", instance->Filter(2), 2); }, {"filters", "index"});
		vk.VerifyLinks();
		dx.VerifyLinks();
	}
	TypedObjects(vk, dx);
	vk.CheckVariants();
	dx.CheckVariants();
	vk.CheckFailures(dx);
	dx.CheckFailures(vk);
	CheckTypedUploads(vk, dx, root, true);
	CheckTypedUploads(dx, vk, root, false);
	vk.block.reset();
	dx.block->SetValue("gain", ++dx.gain);
	dx.Verify();
	CA_LOG("[TestShaderObjects] named Vulkan and D3D12 objects retained independent values and resources");
}
