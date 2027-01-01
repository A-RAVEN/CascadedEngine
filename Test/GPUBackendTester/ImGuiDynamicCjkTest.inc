namespace imgui_dynamic_cjk_test
{
	static void Require(bool cond, std::string const& msg)
	{
		if (!cond)
		{
			throw std::runtime_error("TestImGuiDynamicCjk: " + msg);
		}
	}

	static void RunImGuiDynamicCjk(TestContext& ctx)
	{
		Require(ctx.pIMGUIContext != nullptr, "IMGUIContext module instance is null");
		Require(ctx.pWindowSystem != nullptr, "WindowSystem module instance is null");
		Require(ctx.pGPUBackend != nullptr, "GPUBackend module instance is null");

		::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");

		auto* imgui = ctx.pIMGUIContext;
		auto* windowSystem = ctx.pWindowSystem;
		auto* backend = ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ShaderInfo const uiShader = ctx.PrepareUiShader();

		constexpr int kW = 320;
		constexpr int kH = 160;
		auto mainWin = windowSystem->NewWindow(kW, kH, "ImGui Dynamic CJK Test", false).lock();
		Require(bool(mainWin), "failed to create hidden window");
		windowSystem->UpdateSystem();

		auto initGraph = castl::make_shared<GPUGraph>();
		imgui->Initialize(ctx.editorConfigPath, mainWin, initGraph.get(), uiShader);
		backend->ExecuteGraph(scheduler.get(), initGraph);

		// Verify target rare CJK codepoints are NOT in the initial pre-baked atlas (red baseline proof).
		// U+9955 = 饕, U+992E = 餮, U+938F = 鎏
		constexpr ImWchar kRareCodepoints[3] = { 0x9955, 0x992E, 0x938F };
		char const* const kRareUtf8 = "\xE9\xA5\x95\xE9\xA4\xAE\xE9\x8E\x8F"; // 饕餮鎏
		{
			ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
			Require(font != nullptr, "default font is null");
			for (ImWchar cp : kRareCodepoints)
			{
				Require(font->FindGlyphNoFallback(cp) == nullptr,
					"expected rare CJK codepoint to be absent from initial atlas");
			}
		}

		auto makeCaptureTarget = [&]() {
			auto tex = backend->CreateGPUTexture(
				GPUTextureDescriptor::Create(kW, kH, ETextureFormat::E_R8G8B8A8_UNORM),
				ETextureAccessType::eRT | ETextureAccessType::eTransferSrc);
			Require(bool(tex), "failed to create capture RT");
			return tex;
		};
		auto renderTextFrame = [&](char const* text, bool registerGlyphs,
			castl::shared_ptr<GPUTexture> const& captureTex, std::vector<uint8_t>* outPixels) {
			imgui->BeginFrameForTest(kW, kH);
			ImGuiViewport* mainVp = ImGui::GetMainViewport();
			ImVec2 const vpPos = mainVp ? mainVp->Pos : ImVec2(0.0f, 0.0f);
			ImGui::SetNextWindowPos(ImVec2(vpPos.x + 8.0f, vpPos.y + 8.0f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(304.0f, 144.0f), ImGuiCond_Always);
			ImGui::Begin("DynamicCJK", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			if (registerGlyphs)
			{
				imgui->EnsureUtf8Glyphs(text);
			}
			ImGui::SetCursorPos(ImVec2(24.0f, 48.0f));
			ImGui::TextUnformatted(text);
			ImGui::End();
			imgui->EndFrameForTest();

			auto graph = castl::make_shared<GPUGraph>();
			imgui->PrepareDrawData(graph.get());
			ImageHandle capHandle = captureTex ? ImageHandle(captureTex) : ImageHandle();
			imgui->Draw(graph.get(), capHandle);
			std::unique_ptr<IReadbackToken> rb;
			if (captureTex && outPixels)
			{
				outPixels->assign(static_cast<size_t>(kW) * static_cast<size_t>(kH) * 4u, 0u);
				rb = backend->Readback(capHandle, std::span<uint8_t>(outPixels->data(), outPixels->size()));
				Require(bool(rb), "failed to schedule capture RT readback");
			}
			backend->ExecuteGraph(scheduler.get(), graph);
			if (rb)
			{
				rb->Wait();
				Require(rb->IsReady(), "capture RT readback did not complete");
			}
		};

		// Frame 1: draw rare CJK string -> registers 3 codepoints, schedules rebuild for next frame.
		renderTextFrame(kRareUtf8, true, nullptr, nullptr);
		Require(imgui->GetDynamicGlyphCount() == 3u,
			"expected GetDynamicGlyphCount()==3 after frame 1, got " + std::to_string(imgui->GetDynamicGlyphCount()));
		Require(imgui->GetFontAtlasRebuildCount() == 0u,
			"atlas must not rebuild mid-frame on frame 1");

		// Frame 2: auto-rebuilds before NewFrame() and uploads new RGBA32 font texture in PrepareDrawData().
		auto rtRare = makeCaptureTarget();
		auto rtFallback = makeCaptureTarget();
		std::vector<uint8_t> pixelsRare;
		std::vector<uint8_t> pixelsFallback;
		renderTextFrame(kRareUtf8, true, rtRare, nullptr);
		Require(imgui->GetFontAtlasRebuildCount() == 1u,
			"expected exactly 1 rebuild on frame 2, got " + std::to_string(imgui->GetFontAtlasRebuildCount()));

		// Frame 3: steady frame (0 extra rebuilds) + verify all 3 glyphs exist + capture rare CJK pixels.
		renderTextFrame(kRareUtf8, true, rtRare, &pixelsRare);
		Require(imgui->GetFontAtlasRebuildCount() == 1u,
			"steady frame must not trigger extra atlas rebuild");
		{
			ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
			Require(font != nullptr, "rebuilt font is null");
			for (ImWchar cp : kRareCodepoints)
			{
				ImFontGlyph const* g = font->FindGlyphNoFallback(cp);
				Require(g != nullptr && g != font->FallbackGlyph,
					"rare CJK codepoint missing after dynamic rebuild");
			}
		}

		// Frame 4: control frame rendering "???" at exact same position for pixel diff oracle.
		renderTextFrame("???", false, rtFallback, &pixelsFallback);
		Require(imgui->GetFontAtlasRebuildCount() == 1u,
			"ASCII control frame must not trigger atlas rebuild");

		// Pixel verification inside the text region [20..220, 40..100].
		int brightRare = 0;
		int diffVsQuestion = 0;
		int totalSampled = 0;
		for (int y = 40; y < 100; ++y)
		{
			for (int x = 20; x < 220; ++x)
			{
				size_t const idx = (static_cast<size_t>(y) * kW + static_cast<size_t>(x)) * 4u;
				int const rA = pixelsRare[idx + 0];
				int const gA = pixelsRare[idx + 1];
				int const bA = pixelsRare[idx + 2];
				int const rB = pixelsFallback[idx + 0];
				int const gB = pixelsFallback[idx + 1];
				int const bB = pixelsFallback[idx + 2];
				++totalSampled;
				if (rA > 140 && gA > 140 && bA > 140) ++brightRare;
				if (std::abs(rA - rB) + std::abs(gA - gB) + std::abs(bA - bB) > 60) ++diffVsQuestion;
			}
		}
		Require(brightRare >= 25,
			"rare CJK render has too few foreground glyph pixels (brightRare=" + std::to_string(brightRare) + ")");
		Require(brightRare < totalSampled / 3,
			"rare CJK render looks like a solid whitebox (brightRare=" + std::to_string(brightRare) + ")");
		Require(diffVsQuestion >= 20,
			"rare CJK render did not differ from '???' fallback (diffVsQuestion=" + std::to_string(diffVsQuestion) + ")");

		std::cout << "[TestImGuiDynamicCjk:" << ctx.backendName << "] PASS (rebuilds="
			<< imgui->GetFontAtlasRebuildCount()
			<< ", dynamicGlyphs=" << imgui->GetDynamicGlyphCount()
			<< ", atlas=" << imgui->GetFontAtlasWidth() << "x" << imgui->GetFontAtlasHeight()
			<< ", brightRare=" << brightRare
			<< ", diffVsQuestion=" << diffVsQuestion << ")" << std::endl;

		backend->WaitIdle();
		rtRare.reset();
		rtFallback.reset();
		imgui->Release();
		mainWin->CloseWindow();
		mainWin.reset();
		windowSystem->UpdateSystem();
	}
}

void TestImGuiDynamicCjk(TestContext& ctx)
{
	imgui_dynamic_cjk_test::RunImGuiDynamicCjk(ctx);
}
