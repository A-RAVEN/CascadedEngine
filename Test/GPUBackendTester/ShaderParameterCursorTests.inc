// Exercise both linked layouts without publishing mixed's invalid Vulkan program.
static void TestShaderParameterCursors(TestContext& ctx)
{
	using namespace ShaderCompilerSlang;
	auto* manager = ctx.pModuleManager->GetInstance<IShaderCompilerManager>();
	if (!manager) throw std::runtime_error("Missing shader compiler");
	auto root = std::filesystem::path(ctx.resourcePath).parent_path() / "Test/ShaderParameters";
	auto require = [](bool value, char const* message) {
		if (!value) throw std::runtime_error(message);
	};
	auto reject = [](auto action, std::string_view field) {
		try { action(); }
		catch (std::invalid_argument const& error)
		{
			if (std::string_view(error.what()).find(field) != std::string_view::npos) return;
			throw;
		}
		throw std::runtime_error("Invalid write accepted for " + std::string(field));
	};
	for (auto target : {EShaderTargetType::eSpirV, EShaderTargetType::eDXIL})
	{
		auto reflect = [&](std::filesystem::path const& file) {
			auto compiler = manager->AquireShaderCompilerShared();
			compiler->BeginCompileTask();
			compiler->AddInlcudePath(file.parent_path().generic_string().c_str());
			compiler->AddSourceFile(file.generic_string().c_str());
			compiler->EnableDebugInfo();
			compiler->SetTarget(target);
			compiler->CompileLayout();
			auto layout = std::make_shared<target_layout::Layout>(compiler->GetTargetLayout(target));
			compiler->EndCompileTask();
			for (size_t i = 0; i < layout->nodes.size(); ++i)
				if (layout->nodes[i].path == "scene->")
					return ShaderLayoutRef{"CPU", file.filename().string(), layout, i, {}};
			throw std::runtime_error("Missing root layout");
		};
		auto mixed = reflect(root / "Cases/mixed.slang");
		ShaderParameters object(nullptr, mixed);
		auto scene = object.Root();
		auto mats = scene.Field("mats");
		scene.Field("lead").Set(-1.f);
		scene.Field("end").Set(-2.f);
		auto image = [](int i) { return ImageHandle(cacore::NameHash(("img" + std::to_string(i)).c_str())); };
		auto sampler = [](int i) {
			return TextureSamplerDescriptor::Create(ETextureSamplerFilterMode::eLinear,
				static_cast<ETextureSamplerAddressMode>(i));
		};
		for (int i = 0; i < 3; ++i)
		{
			auto mat = mats.Element(i);
			mat.Field("tint").Set(std::array<float,4>{float(i), 1.f, 2.f, 3.f});
			mat.Field("rough").Set(float(i + 5));
			mat.Field("samp").SetSampler(sampler(i));
			for (int j = 0; j < 4; ++j)
				mat.Field("tex").Element(j).SetImage(image(i * 4 + j), GPUTextureView::Create());
		}
		auto last = mats.Element(2);
		require(last.Field("tint").Offset() == 80 && last.Field("rough").Offset() == 96, "mixed byte address");
		require(scene.Field("end").Offset() == (target == EShaderTargetType::eSpirV ? 112 : 100), "mixed.end");
		reject([&] { mats.Element(-1); }, "mats");
		reject([&] { mats.Element(1ull << 32); }, "mats");
		reject([&] { mats.Element(0).Field("tex").Element(4).SetImage(image(50), GPUTextureView::Create()); }, "tex");
		reject([&] { last.Field("rough").Set(uint32_t(5)); }, "rough");
		reject([&] { last.Field("tint").Set(4.f); }, "tint");
		require(scene.Field("lead").Read<float>() == -1.f && scene.Field("end").Read<float>() == -2.f, "adjacent uniform");
		for (int i = 0; i < 3; ++i)
		{
			auto mat = mats.Element(i);
			require(mat.Field("tint").Read<std::array<float,4>>() == std::array<float,4>{float(i),1,2,3} &&
				mat.Field("rough").Read<float>() == float(i+5), "adjacent material");
			auto s = mat.Field("samp");
			require(s.Range() == 1 && s.Index() == i && s.Sampler() == sampler(i), "sampler address");
			for (int j = 0; j < 4; ++j)
			{
				auto t = mat.Field("tex").Element(j);
				require(t.Range() == 0 && t.Index() == i*4+j && t.Image().GetName() == image(i*4+j).GetName(), "texture address");
			}
		}
		// Deliberately corrupt the pitch to exercise checked arithmetic before access.
		auto invalid = std::make_shared<target_layout::Layout>(*mixed.layout);
		ShaderLayoutRef bad = mixed;
		bad.layout = invalid;
		for (auto& n : invalid->nodes) if (n.path == "scene->.mats") n.elementStride = UINT64_MAX - 1;
		ShaderParameters malformed(nullptr, bad);
		reject([&] { malformed.Root().Field("mats").Element(2); }, "mats");

		ShaderParameters boundary(nullptr, reflect(root / "Content/Shaders/Boundary.slang"));
		auto parent = boundary.Root();
		std::array children{parent.Field("value"), parent.Field("cb"), parent.Field("nested")};
		for (int i = 0; i < 3; ++i)
		{
			auto child = children[i];
			child.Field("scale").Set(float(11+i));
			child.Field("tex").SetImage(image(20+i), GPUTextureView::Create());
			child.Field("samp").SetSampler(sampler(i));
		}
		for (int i = 0; i < 3; ++i)
		{
			auto child = children[i];
			require(child.Field("scale").Offset() == (i ? 0 : 16) && child.Field("scale").Read<float>() == 11+i &&
				child.Field("tex").Image().GetName() == image(20+i).GetName() &&
				child.Field("samp").Sampler() == sampler(i), "Boundary origins or aliasing");
		}
		// The same plan drives actual native descriptor allocation and writes.
		bool vk = target == EShaderTargetType::eSpirV;
		auto bind = [](ShaderParameters& params) {
			return ResolveShaderBindings(*params.Layout().layout, [&](std::string const& name) {
				if (name != "scene") throw std::runtime_error("Wrong block name " + name);
				return &params;
			});
		};
		auto ranges = bind(object);
		using Kind = ShaderBindingKind;
		auto at = [&](ShaderBindingPlan const& plan, Kind kind, uint32_t space, uint32_t slot, uint32_t count)
			-> ShaderBindingRange const& {
			for (auto const& range : plan)
				if (range.kind == kind && range.space == space && range.slot == slot &&
					range.count == count && range.elements.size() == count) return range;
			throw std::runtime_error("Expected binding not found " + std::to_string(space) + "/" + std::to_string(slot));
		};
		require(ranges.size() == 3, "mixed physical range count");
		auto const& images = at(ranges, Kind::Image, 0, vk ? 1 : 0, 12);
		auto const& samplers = at(ranges, Kind::Sampler, 0, vk ? 2 : 0, 3);
		auto const& constants = at(ranges, Kind::Constant, 0, 0, 1).elements[0].bytes;
		require(images.tableOffset == (vk ? 0u : 1u) && samplers.tableOffset == 0 &&
			at(ranges, Kind::Constant, 0, 0, 1).tableOffset == 0, "mixed table bases");
		require(images.dimensions == std::vector<uint32_t>{3,4} && samplers.dimensions == std::vector<uint32_t>{3},
			"mixed local widths");
		for (int i = 0; i < 12; ++i)
			require(images.elements[i].image.GetName() == image(i).GetName(), "wrong mixed texture position");
		for (int i = 0; i < 3; ++i)
			require(samplers.elements[i].sampler == sampler(i), "wrong mixed sampler position");
		// Test the exact intervals consumed by the backends before descriptor writes.
		for (auto range : {&images, &samplers})
		{
			auto first = range->tableOffset;
			auto capacity = first + range->count;
			CheckShaderBindingCapacity(*range, first, capacity);
			reject([&] {
				CheckShaderBindingCapacity(*range, first, capacity - 1);
			}, range->path);
			reject([&] { CheckShaderBindingCapacity(*range, UINT64_MAX, 3); }, range->path);
		}
		std::array<unsigned char, 86> staged;
		staged.fill(0xa5);
		auto src = std::span<unsigned char const>(constants).subspan(16, 84);
		auto dst = std::span<unsigned char>(staged).subspan(1, 84);
		auto original = staged;
		CopyShaderBytes("mats", {}, {}, 0, 0, 0);
		reject([&] { CopyShaderBytes("scene->.mats", dst.first(83), src, 3, 32, 20); }, "scene->.mats");
		reject([&] { CopyShaderBytes("scene->.mats", dst, src.first(83), 3, 32, 20); }, "scene->.mats");
		reject([&] { CopyShaderBytes("scene->.mats", dst, src, UINT64_MAX, 32, 20); }, "scene->.mats");
		require(staged == original, "partial constant publication");
		CopyShaderBytes("scene->.mats", dst, src, 3, 32, 20);
		for (int i = 0; i < 3; ++i)
		{
			float rough;
			std::memcpy(&rough, dst.data()+32*i+16, 4);
			require(rough == 5.f+i && !std::memcmp(dst.data()+32*i, src.data()+32*i, 20), "short final element");
		}
		float end;
		std::memcpy(&end, constants.data()+(vk ? 112 : 100), 4);
		require(end == -2.f && staged.front() == 0xa5 && staged.back() == 0xa5 && dst[20] == 0xa5, "tail overwrite");

		ShaderParameters buffers(nullptr, reflect(root / "Plan/Buffers.slang"));
		for (int i = 0; i < 5; ++i)
			buffers.Field(i < 3 ? "inputs" : "outputs", i < 3 ? i : i-3).SetBuffer(
				BufferHandle(cacore::NameHash(("buf" + std::to_string(i)).c_str())));
		auto bufPlan = bind(buffers);
		auto const& read = at(bufPlan, Kind::Buffer, 0, 0, 3);
		auto const& write = at(bufPlan, Kind::Buffer, 0, vk ? 1 : 0, 2);
		require(bufPlan.size() == 2 && !read.writable && write.writable, "buffer array access");
		for (int i = 0; i < 5; ++i)
			require((i < 3 ? read.elements[i] : write.elements[i-3]).buffer.GetName() ==
				cacore::NameHash(("buf" + std::to_string(i)).c_str()).Get(), "buffer element index");
		auto bound = bind(boundary);
		require(bound.size() == 9, "Boundary physical range count");
		for (int i = 0; i < 3; ++i)
		{
			auto space = i == 2 ? 1u : 0u;
			auto local = i == 1 ? 1u : 0u;
			auto const& uniform = at(bound, Kind::Constant, space, vk ? 3*local : local, 1);
			auto const& texture = at(bound, Kind::Image, space, vk ? 3*local+1 : local, 1);
			auto const& filter = at(bound, Kind::Sampler, space, vk ? 3*local+2 : local, 1);
			float scale;
			std::memcpy(&scale, uniform.elements[0].bytes.data() + (i == 0 ? 16 : 0), 4);
			require(scale == float(11+i) && texture.elements[0].image.GetName() == image(20+i).GetName() &&
				filter.elements[0].sampler == sampler(i), "Boundary physical slot");
		}
		CA_LOG("[S8] {} physical mixed=12+3 arrays=3 read/2 write Boundary=9 bytes=84 short intervals rejected before writes", mixed.layout->target);
		CA_LOG("ShaderParameters {} mixed offsets=80/96 tex=9 samp=2 all neighbours intact Boundary=16/0/0", mixed.layout->target);
	}
}
