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
		CA_LOG("ShaderParameters {} mixed offsets=80/96 tex=9 samp=2 all neighbours intact Boundary=16/0/0", mixed.layout->target);
	}
}
