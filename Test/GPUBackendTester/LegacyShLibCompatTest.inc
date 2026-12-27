namespace legacy_shlib_compat_test
{
	static void Require(bool cond, std::string const& msg)
	{
		if (!cond) throw std::runtime_error("TestLegacyShLibCompat: " + msg);
	}

	static void WriteStrippedShLibV2(std::filesystem::path const& v4File,
		std::filesystem::path const& outV2File, std::string const& backendTarget)
	{
		std::vector<unsigned char> bytes;
		Require(ReadWholeFileBytes(v4File, &bytes), "failed to read v4 shLib bytes: " + v4File.string());

		// 1. Strip shLib-v4 CAEU0001 membership footer
		Require(bytes.size() >= 16 && std::memcmp(bytes.data() + bytes.size() - 8, "CAEU0001", 8) == 0,
			"expected CAEU0001 footer in v4 shLib");
		uint64_t extLen = 0;
		std::memcpy(&extLen, bytes.data() + bytes.size() - 16, sizeof(extLen));
		Require(extLen <= bytes.size() - 16, "invalid CAEU0001 length");
		bytes.resize(bytes.size() - 16 - static_cast<size_t>(extLen));

		// 2. Strip CALT0001 target_layout footer
		Require(bytes.size() >= 16 && std::memcmp(bytes.data() + bytes.size() - 8, "CALT0001", 8) == 0,
			"expected CALT0001 footer in v4 shLib");
		uint64_t caltLen = 0;
		std::memcpy(&caltLen, bytes.data() + bytes.size() - 16, sizeof(caltLen));
		Require(caltLen <= bytes.size() - 16, "invalid CALT0001 length");
		bytes.resize(bytes.size() - 16 - static_cast<size_t>(caltLen));

		// 3. Write authentic shLib-v2 payload + manifest
		std::filesystem::create_directories(outV2File.parent_path());
		{
			std::ofstream out(outV2File, std::ios::binary);
			out.exceptions(std::ios::failbit | std::ios::badbit);
			out.write(reinterpret_cast<char const*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
		auto manifest = ShaderManifestPath(outV2File);
		std::filesystem::create_directories(manifest.parent_path());
		{
			std::ofstream meta(manifest);
			meta.exceptions(std::ios::failbit | std::ios::badbit);
			meta << "shLib-v2\n" << backendTarget << '\n' << HashFileHex(outV2File) << '\n';
		}
	}

	static void RunLegacyShLibCompat(TestContext& ctx)
	{
		namespace fs = std::filesystem;
		namespace tl = ShaderCompilerSlang::target_layout;
		auto* backend = ctx.pGPUBackend;
		auto& mounts = dynamic_cast<IShaderLibraryMounts&>(*backend);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		bool const vulkan = ctx.backendName == "vulkan";
		std::string const target = vulkan ? "vulkan" : "d3d12";
		std::string const fileName = vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib";

		HMODULE module = GetModuleHandleW(vulkan ? L"VulkanRenderBackend.dll" : L"D3D12RenderBackend.dll");
		using Compile = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
		auto compile = reinterpret_cast<Compile>(GetProcAddress(module, "CompileShaderLibrary"));
		auto* compiler = ctx.pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
		Require(compile && compiler, "missing CompileShaderLibrary or IShaderCompilerManager");

		auto root = cacore::CascadedTemp::Root() / ("legacy-shlib-compat-" +
			std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
		struct CleanupDir
		{
			fs::path path;
			~CleanupDir() { std::error_code ec; fs::remove_all(path, ec); }
		} cleanup{root};

		// Build minimal Texture2D<float4> and Texture2D<uint4> libraries with identical block/field names.
		auto writeAndBuild = [&](std::string const& dirName, std::string const& slangName, char const* texType, char const* fsBody) {
			auto srcDir = root / dirName / "src";
			auto binDir = root / dirName / "bin";
			fs::create_directories(srcDir);
			std::ofstream(srcDir / slangName)
				<< "struct TexBlock { Texture2D<" << texType << "> srcTex; };\n"
				<< "ParameterBlock<TexBlock> texBlock;\n"
				<< "[shader(\"vertex\")] float4 vsMain(uint vid : SV_VertexID) : SV_Position {\n"
				<< "    float2 p[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };\n"
				<< "    return float4(p[vid], 0.0, 1.0);\n"
				<< "}\n"
				<< "[shader(\"fragment\")] float4 fsMain() : SV_Target0 {\n"
				<< "    " << fsBody << "\n"
				<< "}\n";
			Require(compile(compiler, srcDir.string().c_str(), binDir.string().c_str()),
				"failed to compile fixture " + dirName);
			return binDir / fileName;
		};

		fs::path const floatV4 = writeAndBuild("FloatLib", "TexFloat.slang", "float4",
			"return texBlock.srcTex.Load(int3(0, 0, 0));");
		fs::path const uintV4 = writeAndBuild("UintLib", "TexUint.slang", "uint4",
			"uint4 v = texBlock.srcTex.Load(int3(0, 0, 0)); return float4(float(v.x) / 255.0, 100.0 / 255.0, 200.0 / 255.0, 1.0);");
		fs::path const legacyV2 = root / "LegacyV2" / "bin" / fileName;
		WriteStrippedShLibV2(floatV4, legacyV2, target);

		// Mount v4 reference libraries first to capture their authentic logical declarations.
		{
			auto rF = mounts.MountShaderLibrary("RefFloatV4", floatV4, ShaderManifestPath(floatV4));
			Require(bool(rF), "mount RefFloatV4 failed: " + rF.error);
			auto rU = mounts.MountShaderLibrary("UintLib", uintV4, ShaderManifestPath(uintV4));
			Require(bool(rU), "mount UintLib failed: " + rU.error);
		}
		auto floatRef = mounts.ResolveShaderLayout("RefFloatV4", "TexBlock", "TexFloat.slang", "texBlock->");
		auto uintRef = mounts.ResolveShaderLayout("UintLib", "TexBlock", "TexUint.slang", "texBlock->");
		Require(bool(floatRef) && bool(uintRef), "failed to resolve v4 layouts");
		auto const floatDecl = tl::Describe(*floatRef.layout, floatRef.Root().parent).logical;
		auto const uintDecl = tl::Describe(*uintRef.layout, uintRef.Root().parent).logical;
		Require(floatDecl != uintDecl, "expected Texture2D<float4> and Texture2D<uint4> logical declarations to differ");

		// 1. Mount authentic shLib-v2: named lookup works, strongly-typed binding & RequireTargetLayout give explicit migration diagnostics.
		Require(mounts.MountedLibraryFormatVersion("LegacyV2").empty(),
			"unmounted library should report empty formatVersion");
		auto rLegacy = mounts.MountShaderLibrary("LegacyV2", legacyV2, ShaderManifestPath(legacyV2));
		Require(bool(rLegacy), "mount LegacyV2 (shLib-v2) failed: " + rLegacy.error);
		auto legacyGen = mounts.AcquireShaderLibrary("LegacyV2");
		Require(bool(legacyGen), "AcquireShaderLibrary(LegacyV2) returned null");
		Require(legacyGen->formatVersion == "shLib-v2" && mounts.MountedLibraryFormatVersion("LegacyV2") == "shLib-v2",
			"expected LegacyV2 formatVersion == shLib-v2, got: " + mounts.MountedLibraryFormatVersion("LegacyV2"));
		Require(mounts.MountedLibraryFormatVersion("RefFloatV4") == "shLib-v4",
			"expected RefFloatV4 formatVersion == shLib-v4");

		Require(backend->FindShaderStructData("LegacyV2::TexBlock") != nullptr,
			"legacy shLib-v2 FindShaderStructData compatibility broken");
		auto namedStruct = backend->CreateShaderStruct("LegacyV2::TexBlock");
		Require(bool(namedStruct), "legacy shLib-v2 CreateShaderStruct named lookup broken");

		auto checkDiag = [](std::string const& msg, std::string const& lib, std::string const& item) {
			bool const hasLib = msg.find(lib) != std::string::npos;
			bool const hasItem = msg.find(item) != std::string::npos;
			bool const hasVer = msg.find("shLib-v2") != std::string::npos;
			bool const hasAction = msg.find("Reimport") != std::string::npos || msg.find("reimport") != std::string::npos;
			Require(hasLib && hasItem && hasVer && hasAction,
				"migration diagnostic missing required info (lib=" + std::to_string(hasLib) +
				" item=" + std::to_string(hasItem) + " ver=" + std::to_string(hasVer) +
				" action=" + std::to_string(hasAction) + "): " + msg);
		};

		bool caughtDeclared = false;
		try
		{
			(void)backend->CreateDeclaredShaderStruct("LegacyV2::TexBlock", "TexFloat.slang", "texBlock->",
				floatDecl.data(), floatDecl.size());
		}
		catch (std::exception const& ex)
		{
			caughtDeclared = true;
			checkDiag(ex.what(), "LegacyV2", "TexBlock");
		}
		Require(caughtDeclared, "CreateDeclaredShaderStruct on shLib-v2 must throw");

		bool caughtRequire = false;
		try
		{
			(void)mounts.RequireTargetLayout("LegacyV2", "TexFloat.slang");
		}
		catch (std::exception const& ex)
		{
			caughtRequire = true;
			checkDiag(ex.what(), "LegacyV2", "TexFloat.slang");
		}
		Require(caughtRequire, "RequireTargetLayout on shLib-v2 must throw");
		std::cout << "[legacy-shlib] v2_named_compat_and_migration_diag=PASS" << std::endl;

		// 2. Corrupt migration reload fails and preserves the existing LegacyV2 mount.
		{
			fs::path const badFile = root / "Corrupt" / fileName;
			fs::create_directories(badFile.parent_path());
			{
				std::ofstream out(badFile, std::ios::binary);
				char const garbage[] = "CORRUPT_SHLIB_DATA";
				out.write(garbage, sizeof(garbage));
			}
			fs::path const badMeta = ShaderManifestPath(badFile);
			{
				std::ofstream meta(badMeta);
				meta << "shLib-v4\n" << target << '\n' << HashFileHex(badFile) << '\n';
			}
			auto badRes = mounts.ReplaceShaderLibrary("LegacyV2", legacyGen, badFile, badMeta);
			Require(!badRes, "corrupt replacement unexpectedly succeeded");
			Require(legacyGen->Current(), "failed replacement displaced active legacy library");
			Require(bool(backend->CreateShaderStruct("LegacyV2::TexBlock")),
				"legacy library stopped responding after failed replacement");
		}
		std::cout << "[legacy-shlib] corrupt_reload_preserves_old_lib=PASS" << std::endl;

		// 3. Upgrade LegacyV2 to shLib-v4 and verify float4 vs uint4 declaration & runtime format isolation.
		{
			auto upRes = mounts.ReplaceShaderLibrary("LegacyV2", legacyGen, floatV4, ShaderManifestPath(floatV4));
			Require(bool(upRes), "upgrade LegacyV2 to v4 failed: " + upRes.error);
			Require(!legacyGen->Current(), "old legacy generation remained current after upgrade");
			Require(mounts.MountedLibraryFormatVersion("LegacyV2") == "shLib-v4",
				"upgraded LegacyV2 formatVersion should be shLib-v4, got: " + mounts.MountedLibraryFormatVersion("LegacyV2"));

			// Cross-declaration mismatch must be rejected
			bool threwFloatWithUint = false;
			try
			{
				(void)backend->CreateDeclaredShaderStruct("LegacyV2::TexBlock", "TexFloat.slang", "texBlock->",
					uintDecl.data(), uintDecl.size());
			}
			catch (std::invalid_argument const& ex)
			{
				threwFloatWithUint = std::string(ex.what()).find("mismatch") != std::string::npos;
			}
			Require(threwFloatWithUint, "uint4 declaration was not rejected against Texture2D<float4> block");

			bool threwUintWithFloat = false;
			try
			{
				(void)backend->CreateDeclaredShaderStruct("UintLib::TexBlock", "TexUint.slang", "texBlock->",
					floatDecl.data(), floatDecl.size());
			}
			catch (std::invalid_argument const& ex)
			{
				threwUintWithFloat = std::string(ex.what()).find("mismatch") != std::string::npos;
			}
			Require(threwUintWithFloat, "float4 declaration was not rejected against Texture2D<uint4> block");
		}

		// Create RGBA8_UNORM (float4) and D24_UNORM_S8_UINT (stencil -> uint4) source textures + 32x32 RT
		auto floatTex = backend->CreateGPUTexture(
			GPUTextureDescriptor::Create(4, 4, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
		auto dsTex = backend->CreateGPUTexture(
			GPUTextureDescriptor::Create(32, 32, ETextureFormat::E_D24_UNORM_S8_UINT),
			ETextureAccessType::eDepthStencil | ETextureAccessType::eSampled);
		auto rtTex = backend->CreateGPUTexture(
			GPUTextureDescriptor::Create(32, 32, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eRT | ETextureAccessType::eTransferSrc);
		Require(bool(floatTex) && bool(dsTex) && bool(rtTex), "failed to create test textures");

		auto const floatView = GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM);
		auto const uintView = GPUTextureView::Create(0, 1, 0, 1, ETextureAspect::eStencil,
			GPUTextureSwizzle::SingleChannel(vulkan ? EColorChannel::eR : EColorChannel::eG));

		{
			std::vector<uint8_t> floatPixels(4 * 4 * 4);
			for (size_t i = 0; i < 16; ++i)
			{
				floatPixels[i * 4 + 0] = 40;
				floatPixels[i * 4 + 1] = 180;
				floatPixels[i * 4 + 2] = 90;
				floatPixels[i * 4 + 3] = 255;
			}
			auto up = castl::make_shared<GPUGraph>();
			up->ScheduleData(ImageHandle(floatTex), floatPixels.data(), floatPixels.size());
			up->Finalize(ImageHandle(floatTex), ETextureAccessType::eSampled);
			up->Rast(RenderPass::New(ImageHandle(rtTex), ImageHandle(dsTex),
				AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)),
				AttachmentConfig::ClearDepthStencil(1.0f, 173u, EAttachmentStoreOp::eStore)));
			up->Finalize(ImageHandle(dsTex), ETextureAccessType::eSampled);
			auto res = ExecuteGraphDeferred(*backend, scheduler.get(), up);
			Require(res.status == GraphStatus::Success, "source texture upload/stencil clear failed");
		}

		auto runDraw = [&](std::string const& lib, std::string const& shaderStem, std::string const& modFile,
			std::vector<unsigned char> const& decl, castl::shared_ptr<GPUTexture> const& boundTex,
			GPUTextureView const& view) {
			auto block = backend->CreateDeclaredShaderStruct((lib + "::TexBlock").c_str(),
				modFile.c_str(), "texBlock->", decl.data(), decl.size());
			Require(bool(block), "CreateDeclaredShaderStruct returned null");
			block->SetImage(CANAME("srcTex"), ImageHandle(boundTex), view);

			auto graph = castl::make_shared<GPUGraph>();
			graph->Rast(RenderPass::New(ImageHandle(rtTex), AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)))
				.SetShaderInfo({lib + "::" + shaderStem}).SetParam("texBlock", block)
				.Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
			return ExecuteGraphDeferred(*backend, scheduler.get(), graph);
		};

		// Wrong texture format bindings MUST be rejected (at SetImage or before GPU submission, with 0 submissions)
		{
			auto requireRejected = [&](std::string const& lib, std::string const& shaderStem, std::string const& modFile,
				std::vector<unsigned char> const& decl, castl::shared_ptr<GPUTexture> const& boundTex,
				GPUTextureView const& view, char const* desc) {
				try
				{
					auto r = runDraw(lib, shaderStem, modFile, decl, boundTex, view);
					Require(r.status == GraphStatus::Rejected && r.submissions == 0,
						std::string(desc) + " was not rejected before submission");
				}
				catch (std::invalid_argument const&)
				{
					// Rejected immediately at SetImage / validation before any GPU submission.
				}
			};
			requireRejected("LegacyV2", "TexFloat", "TexFloat.slang", floatDecl, dsTex, uintView,
				"UINT stencil view bound to Texture2D<float4>");
			requireRejected("UintLib", "TexUint", "TexUint.slang", uintDecl, floatTex, floatView,
				"UNORM texture bound to Texture2D<uint4>");
		}
		std::cout << "[legacy-shlib] float4_uint4_mismatch_rejected=PASS" << std::endl;

		// Valid bindings MUST draw and readback exact expected pixels
		{
			auto ok1 = runDraw("LegacyV2", "TexFloat", "TexFloat.slang", floatDecl, floatTex, floatView);
			Require(ok1.status == GraphStatus::Success && ok1.submissions > 0, "valid float4 draw failed");
			std::vector<uint8_t> px1(32 * 32 * 4, 0);
			auto t1 = backend->Readback(ImageHandle(rtTex), px1);
			Require(bool(t1), "float4 readback returned null");
			t1->Wait();
			size_t const center = (16 * 32 + 16) * 4;
			Require(px1[center] == 40 && px1[center + 1] == 180 && px1[center + 2] == 90 && px1[center + 3] == 255,
				"float4 draw pixel mismatch");

			auto ok2 = runDraw("UintLib", "TexUint", "TexUint.slang", uintDecl, dsTex, uintView);
			Require(ok2.status == GraphStatus::Success && ok2.submissions > 0, "valid uint4 draw failed");
			std::vector<uint8_t> px2(32 * 32 * 4, 0);
			auto t2 = backend->Readback(ImageHandle(rtTex), px2);
			Require(bool(t2), "uint4 readback returned null");
			t2->Wait();
			Require(px2[center] == 173 && px2[center + 1] == 100 && px2[center + 2] == 200 && px2[center + 3] == 255,
				"uint4 draw pixel mismatch: got (" + std::to_string(px2[center]) + "," +
				std::to_string(px2[center + 1]) + "," + std::to_string(px2[center + 2]) + "," +
				std::to_string(px2[center + 3]) + ")");
		}
		std::cout << "[legacy-shlib] upgraded_v4_float4_uint4_draw=PASS" << std::endl;
	}
}

void TestLegacyShLibCompat(TestContext& ctx)
{
	legacy_shlib_compat_test::RunLegacyShLibCompat(ctx);
}
