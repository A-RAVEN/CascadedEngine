// Opt-in dual-backend GPU pixel readback test for Packages/RuntimeUI (UI-01).
// Zero compile-time coupling to Packages/RuntimeUI; dynamically loads RuntimeUiGpuFixture via CASCADED_GAME_ASSEMBLY.
void TestRuntimeUiGpu(TestContext& ctx)
{
	struct UiGpuEnvGuard
	{
		~UiGpuEnvGuard()
		{
			SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", nullptr);
			SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", nullptr);
			SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr);
		}
	} guard;

	SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", "1");
	SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "320x240");
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");

	auto* host = ctx.pModuleManager ? ctx.pModuleManager->GetInstance<cs_script::IScriptHost>() : nullptr;
	if (!host || !host->IsAvailable())
		throw std::runtime_error("TestRuntimeUiGpu: IScriptHost unavailable");

	auto captureFrame = [&](int expectedTick, char const* tag) -> std::vector<uint8_t> {
		if (host->Tick(.016) != expectedTick)
			throw std::runtime_error(std::string("TestRuntimeUiGpu: unexpected tick for ") + tag);
		HostProbeReadings state;
		if (!ReadHostProbeReadings("test_output/TestRuntimeUiGpu.log", "project-output", &state))
			throw std::runtime_error(std::string("TestRuntimeUiGpu: missing project-output log for ") + tag);
		auto* tex = reinterpret_cast<graphics_backend::GPUTexture*>(static_cast<uintptr_t>(state.U64("captureSelf")));
		if (!tex)
			throw std::runtime_error(std::string("TestRuntimeUiGpu: missing captureSelf for ") + tag);
		auto image = ImageHandle(castl::shared_ptr<GPUTexture>(tex, [](GPUTexture*) {}));
		auto desc = tex->GetDescriptor();
		if (desc.width != 320 || desc.height != 240)
			throw std::runtime_error("TestRuntimeUiGpu: unexpected target size");
		std::vector<uint8_t> pixels(size_t(desc.width) * desc.height * 4);
		auto read = ctx.pGPUBackend->Readback(image, pixels);
		if (!read)
			throw std::runtime_error(std::string("TestRuntimeUiGpu: readback failed for ") + tag);
		read->Wait();
		std::filesystem::create_directories("test_output");
		auto png = std::string("test_output/runtimeui-gpu-") + tag + "-" + ctx.backendName.c_str() + ".png";
		stbi_write_png(png.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4);
		return pixels;
	};

	auto checkRgba = [&](std::vector<uint8_t> const& px, uint32_t x, uint32_t y,
		int rMin, int rMax, int gMin, int gMax, int bMin, int bMax, char const* label) {
		size_t off = (size_t(y) * 320 + x) * 4;
		int r = px[off + 0], g = px[off + 1], b = px[off + 2], a = px[off + 3];
		if (r < rMin || r > rMax || g < gMin || g > gMax || b < bMin || b > bMax || a < 250)
		{
			throw std::runtime_error(std::string("TestRuntimeUiGpu [") + ctx.backendName.c_str() + "] " + label +
				" at (" + std::to_string(x) + "," + std::to_string(y) + ") got RGBA=(" +
				std::to_string(r) + "," + std::to_string(g) + "," + std::to_string(b) + "," + std::to_string(a) + ")");
		}
	};

	// Frame 1: initial layout verification (top-left red, bottom-right blue, 50% alpha white, scissor clip + post-scissor magenta, cyan button, CJK text)
	auto f1 = captureFrame(1, "frame1");
	checkRgba(f1, 160, 210, 0, 20, 145, 190, 0, 20, "background_green");
	checkRgba(f1, 40, 40, 225, 255, 0, 25, 0, 25, "top_left_red_no_yflip");
	checkRgba(f1, 280, 200, 0, 25, 0, 25, 225, 255, "bottom_right_blue_no_yflip");
	checkRgba(f1, 130, 40, 100, 165, 180, 240, 100, 165, "premul_alpha_white_over_green");
	checkRgba(f1, 40, 130, 225, 255, 225, 255, 0, 25, "inside_scissor_yellow");
	checkRgba(f1, 95, 130, 0, 20, 145, 190, 0, 20, "outside_scissor_remains_green");
	checkRgba(f1, 220, 120, 225, 255, 0, 25, 225, 255, "post_scissor_magenta_no_vulkan_sticky_scissor");
	checkRgba(f1, 145, 120, 0, 25, 225, 255, 225, 255, "button_initial_cyan");

	// Verify CJK text rendered bright white/light glyph pixels inside (10..120, 185..215)
	int glyphBrightPixels = 0;
	for (uint32_t y = 185; y < 215; ++y)
	{
		for (uint32_t x = 10; x < 120; ++x)
		{
			size_t off = (size_t(y) * 320 + x) * 4;
			if (f1[off + 0] > 170 && f1[off + 2] > 170) ++glyphBrightPixels;
		}
	}
	if (glyphBrightPixels < 15)
		throw std::runtime_error("TestRuntimeUiGpu: CJK text region had too few bright glyph pixels: " + std::to_string(glyphBrightPixels));

	// Frame 2: fixture injects mouse click on #toggle-btn -> must change color from cyan to orange!
	auto f2 = captureFrame(2, "clicked");
	checkRgba(f2, 145, 120, 225, 255, 110, 175, 0, 25, "button_clicked_orange");

	// Frame 3: RenderToTarget onto offscreen texture (clearTransparent: true) then composited over green background
	auto f3 = captureFrame(3, "offscreen");
	checkRgba(f3, 160, 210, 0, 20, 145, 190, 0, 20, "offscreen_bg_green");
	checkRgba(f3, 40, 40, 225, 255, 0, 25, 0, 25, "offscreen_top_left_red");
	checkRgba(f3, 280, 200, 0, 25, 0, 25, 225, 255, "offscreen_bottom_right_blue");
	checkRgba(f3, 145, 120, 225, 255, 110, 175, 0, 25, "offscreen_button_orange");
	checkRgba(f3, 40, 130, 225, 255, 225, 255, 0, 25, "offscreen_scissor_yellow");
	checkRgba(f3, 95, 130, 0, 20, 145, 190, 0, 20, "offscreen_outside_scissor_green");

	// Frame 4: document hidden (DrawCmdCount == 0) -> RenderToTarget(clearTransparent: true) MUST clear stale Frame 3 pixels
	auto f4 = captureFrame(4, "offscreen_empty_clear");
	checkRgba(f4, 40, 40, 0, 20, 145, 190, 0, 20, "empty_clear_top_left_green");
	checkRgba(f4, 145, 120, 0, 20, 145, 190, 0, 20, "empty_clear_button_green");
	checkRgba(f4, 280, 200, 0, 20, 145, 190, 0, 20, "empty_clear_bottom_right_green");

	// Frame 5 (UI-PERF warmup): 220 tiles rendered at (4 + col*15, 4 + row*16), size 12x12; even=blue (#2299ff), odd=orange-red (#ff4422)
	auto f5 = captureFrame(5, "batch220_warmup");
	checkRgba(f5, 8, 8, 20, 50, 135, 175, 225, 255, "batch220_tile0_blue");
	checkRgba(f5, 23, 8, 225, 255, 50, 85, 20, 50, "batch220_tile1_red");
	// Tile 219 -> col=19, row=10 -> x=4+285=289..301, y=4+160=164..176 (odd -> red)
	checkRgba(f5, 294, 170, 225, 255, 50, 85, 20, 50, "batch220_tile219_red");

	// Frame 6 (UI-PERF steady-state dynamic): all 220 tiles shifted by (+8, +6) via transform; asserts draws>=200, batches<=4, extraUploads==0, shaderStructAllocs==0
	auto f6 = captureFrame(6, "batch220_shifted");
	// Old tile 0 top-left (6, 6) is now background green; shifted tile 0 is at (12..24, 10..22) -> check (16, 14) blue!
	checkRgba(f6, 6, 6, 0, 20, 145, 190, 0, 20, "batch220_shifted_old_tile0_green");
	checkRgba(f6, 16, 14, 20, 50, 135, 175, 225, 255, "batch220_shifted_tile0_blue");
	// Shifted tile 219 is at (297..309, 170..182) -> check (302, 176) red!
	checkRgba(f6, 302, 176, 225, 255, 50, 85, 20, 50, "batch220_shifted_tile219_red");
	// Negative-origin scissor regression: .neg-clip is left=-50, width=100 -> visible strictly in [0, 50), y=192..224!
	// .offscreen-clip is left=-120, width=80 -> completely culled (must NOT overwrite yellow at x=10)!
	checkRgba(f6, 25, 208, 225, 255, 225, 255, 0, 25, "neg_scissor_visible_half_yellow");
	checkRgba(f6, 10, 208, 225, 255, 225, 255, 0, 25, "offscreen_neg_scissor_culled_keeps_yellow");
	checkRgba(f6, 75, 208, 0, 20, 145, 190, 0, 20, "neg_scissor_right_edge_clamped_at_50_stays_green");

	CA_LOG("TestRuntimeUiGpu PASSED ({}): overlay, premul-alpha, scissor+post-scissor recovery, CJK glyphs ({} px), click state transition, RenderToTarget offscreen & empty-frame clear, and 220-widget UI-PERF batching OK",
		ctx.backendName.c_str(), glyphBrightPixels);
}
