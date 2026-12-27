namespace imgui_teardown_test
{
	static void Require(bool cond, char const* msg)
	{
		if (!cond)
		{
			throw std::runtime_error(std::string("TestImGuiTeardown: ") + msg);
		}
	}

	static void RunImGuiTeardown(TestContext& ctx)
	{
		Require(ctx.pIMGUIContext != nullptr, "IMGUIContext module instance is null");
		Require(ctx.pWindowSystem != nullptr, "WindowSystem module instance is null");
		Require(ctx.pGPUBackend != nullptr, "GPUBackend module instance is null");

		auto* imgui = ctx.pIMGUIContext;
		auto* windowSystem = ctx.pWindowSystem;
		auto* backend = ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ShaderInfo const uiShader = ctx.PrepareUiShader();
		int const initialWindowCount = windowSystem->GetWindowCount();

		// 1. Uninitialized & double Release(), plus unlinked context (p_WindowSystem == nullptr)
		imgui->Release();
		imgui->Release();
		Require(imgui->IsViewportPoolEmpty(), "viewport pool not empty after uninitialized Release()");
		{
			imgui_display::IMGUIContext unlinked;
			unlinked.Release();
			unlinked.Release();
			unlinked.ReleaseViewportContext(nullptr);
			Require(unlinked.IsViewportPoolEmpty(), "unlinked viewport pool not empty");
		}
		std::cout << "[imgui-teardown] uninitialized_and_double_release=PASS" << std::endl;

		// 2. Partial initialization failures (null main window, null initializeGraph)
		{
			auto initGraph = castl::make_shared<GPUGraph>();
			bool threwNullWin = false;
			try
			{
				imgui->Initialize(ctx.editorConfigPath, nullptr, initGraph.get(), uiShader);
			}
			catch (std::exception const&)
			{
				threwNullWin = true;
			}
			Require(threwNullWin, "Initialize(null mainWindow) must reject invalid argument");
			imgui->Release();
			Require(imgui->IsViewportPoolEmpty(), "viewport pool leaked after null-window Initialize failure");
			windowSystem->UpdateSystem();
			Require(windowSystem->GetWindowCount() == initialWindowCount,
				"OS window count drifted after null-window Initialize failure");

			auto tempWin = windowSystem->NewWindow(320, 240, "ImGui Teardown NullGraph").lock();
			Require(bool(tempWin), "failed to create temp window for null-graph test");
			bool threwNullGraph = false;
			try
			{
				imgui->Initialize(ctx.editorConfigPath, tempWin, nullptr, uiShader);
			}
			catch (std::exception const&)
			{
				threwNullGraph = true;
			}
			Require(threwNullGraph, "Initialize(null initializeGraph) must reject invalid argument");
			imgui->Release();
			Require(imgui->IsViewportPoolEmpty(), "viewport pool leaked after null-graph Initialize failure");
			tempWin->CloseWindow();
			tempWin.reset();
			windowSystem->UpdateSystem();
			Require(windowSystem->GetWindowCount() == initialWindowCount,
				"OS window count drifted after null-graph Initialize failure");
		}
		std::cout << "[imgui-teardown] partial_init_failure_rollback=PASS" << std::endl;

		// 3. Normal main window render + idempotent double Release()
		{
			auto mainWin = windowSystem->NewWindow(640, 480, "ImGui Teardown Main").lock();
			Require(bool(mainWin), "failed to create main window");
			{
				auto initGraph = castl::make_shared<GPUGraph>();
				imgui->Initialize(ctx.editorConfigPath, mainWin, initGraph.get(), uiShader);
				backend->ExecuteGraph(scheduler.get(), initGraph);
			}
			Require(!imgui->IsViewportPoolEmpty(), "viewport pool unexpectedly empty while main viewport is active");

			int w = 0, h = 0;
			mainWin->GetWindowSize(w, h);
			for (int f = 0; f < 2; ++f)
			{
				imgui->BeginFrameForTest(w, h);
				ImGui::Begin("Teardown Main Window");
				ImGui::Text("Frame %d", f);
				ImGui::End();
				imgui->EndFrameForTest();
				auto graph = castl::make_shared<GPUGraph>();
				imgui->PrepareDrawData(graph.get());
				imgui->Draw(graph.get());
				backend->ExecuteGraph(scheduler.get(), graph);
				windowSystem->UpdateSystem();
			}
			backend->WaitIdle();
			imgui->Release();
			imgui->Release();
			mainWin.reset();
			windowSystem->UpdateSystem();
			Require(imgui->IsViewportPoolEmpty(), "viewport pool not empty after normal main-window Release()");
			Require(windowSystem->GetWindowCount() == initialWindowCount,
				"OS window count did not return to baseline after main-window Release()");
		}
		std::cout << "[imgui-teardown] main_window_normal_and_double_release=PASS" << std::endl;

		// 4. Multi-viewport secondary OS platform window direct Release()
		{
			std::error_code ec;
			std::filesystem::remove("imgui.ini", ec);

			auto mainWin = windowSystem->NewWindow(720, 480, "ImGui Teardown MultiMain").lock();
			Require(bool(mainWin), "failed to create multi-viewport main window");
			{
				auto initGraph = castl::make_shared<GPUGraph>();
				imgui->Initialize(ctx.editorConfigPath, mainWin, initGraph.get(), uiShader);
				backend->ExecuteGraph(scheduler.get(), initGraph);
			}
			int w = 0, h = 0;
			mainWin->GetWindowSize(w, h);
			int observedViewports = 0;
			int observedWindows = 0;
			for (int f = 0; f < 4; ++f)
			{
				imgui->BeginFrameForTest(w, h);
				ImGuiViewport* mainVp = ImGui::GetMainViewport();
				ImGui::SetNextWindowPos(
					ImVec2(mainVp->Pos.x + mainVp->Size.x + 80.0f, mainVp->Pos.y + 40.0f),
					ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(260.0f, 180.0f), ImGuiCond_Always);
				ImGui::Begin("Teardown Secondary Float");
				ImGui::Text("Secondary platform viewport probe frame %d", f);
				ImGui::End();
				imgui->EndFrameForTest();
				auto graph = castl::make_shared<GPUGraph>();
				imgui->PrepareDrawData(graph.get());
				imgui->Draw(graph.get());
				backend->ExecuteGraph(scheduler.get(), graph);
				windowSystem->UpdateSystem();
				observedViewports = ImGui::GetPlatformIO().Viewports.Size;
				observedWindows = windowSystem->GetWindowCount();
			}
			Require(observedViewports >= 2, "expected secondary platform viewport (Viewports.Size >= 2)");
			Require(observedWindows >= initialWindowCount + 2, "expected secondary OS window to be created");
			Require(!imgui->IsViewportPoolEmpty(), "viewport pool unexpectedly empty with active multi-viewports");

			backend->WaitIdle();
			imgui->Release();
			imgui->Release();
			mainWin.reset();
			windowSystem->UpdateSystem();
			Require(imgui->IsViewportPoolEmpty(), "viewport pool leaked after multi-viewport Release()");
			Require(windowSystem->GetWindowCount() == initialWindowCount,
				"OS window count did not return to baseline after multi-viewport Release()");
		}
		std::cout << "[imgui-teardown] multi_viewport_direct_release=PASS" << std::endl;
	}
}

void TestImGuiTeardown(TestContext& ctx)
{
	imgui_teardown_test::RunImGuiTeardown(ctx);
}
