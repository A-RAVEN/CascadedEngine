// Opt-in end-to-end dual-backend acceptance test for project-side Samples/PhysicsSandbox3D (3D-14).
void TestPhysicsSandbox3D(TestContext& ctx)
{
	auto fail = [&](char const* code, std::string const& detail) {
		CA_LOG("[TestPhysicsSandbox3D 失败] {}: {}", code, detail.c_str());
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	EditorAgentControlEnvGuard envGuard;
	auto* host = ctx.pModuleManager ? ctx.pModuleManager->GetInstance<cs_script::IScriptHost>() : nullptr;
	if (!host || !host->IsAvailable() || !ctx.pWindowSystem || !ctx.pIMGUIContext)
		fail("E_SANDBOX_HOST", "IScriptHost / IWindowSystem / IMGUIContext unavailable");

	std::filesystem::path const projectRoot = std::filesystem::path(ctx.resourcePath).parent_path();
	std::filesystem::path const scenePath = std::filesystem::path(ctx.resourcePath) / "Scenes" / "Sandbox.scene";
	std::vector<unsigned char> sceneBytesBefore;
	if (!ReadWholeFileBytes(scenePath, &sceneBytesBefore) || sceneBytesBefore.empty())
		fail("E_SANDBOX_SCENE", "cannot read " + scenePath.string());

	std::filesystem::create_directories("test_output");
	std::filesystem::path const readingsPath = "test_output/TestPhysicsSandbox3D_editor.txt";
	std::error_code ignored;
	std::filesystem::remove(readingsPath, ignored);

	int const port = 18499;
	struct SandboxExtraEnv
	{
		SandboxExtraEnv(int p, std::string const& readings, std::string const& root)
		{
			SetEnvironmentVariableA("CASCADED_EDITOR", "1");
			SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(p).c_str());
			SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readings.c_str());
			SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", root.c_str());
			SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
			SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
			SetEnvironmentVariableA("CASCADED_EDITOR_UI", "imgui");
			SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
			SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "480x320");
		}
		~SandboxExtraEnv()
		{
			SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr);
			SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", nullptr);
		}
	} sandboxEnv(port, readingsPath.string(), projectRoot.string());

	EditorImGuiFrameHost frameHost;
	frameHost.ctx = &ctx;
	frameHost.host = host;
	frameHost.readings = readingsPath;
	frameHost.windowTitle = "PhysicsSandbox3D Acceptance";
	frameHost.syntheticMouse = false;
	std::string initError;
	if (!frameHost.Initialize(&initError))
		fail("E_SANDBOX_INIT", initError);

	auto runFrames = [&](int count) {
		for (int i = 0; i < count; ++i)
		{
			frameHost.RunFrame();
		}
	};
	auto readText = [&](char const* key) { return ReadProbeValueTail(readingsPath, key); };
	auto readInt = [&](char const* key) -> int64_t {
		auto s = readText(key);
		if (s.empty() || s == "-") return 0;
		try { return std::stoll(s); } catch (...) { return 0; }
	};
	auto readU64 = [&](char const* key) -> uint64_t {
		auto s = readText(key);
		if (s.empty() || s == "-") return 0;
		try { return std::stoull(s); } catch (...) { return 0; }
	};

	auto pumpUntil = [&](auto&& predicate, int timeoutMs, char const* label) {
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		while (std::chrono::steady_clock::now() < deadline)
		{
			runFrames(1);
			if (predicate()) return;
			std::this_thread::sleep_for(std::chrono::milliseconds(4));
		}
		fail("E_SANDBOX_TIMEOUT", label);
	};

	pumpUntil([&] { return ReadReadingsTail(readingsPath, 262144).find("state=running") != std::string::npos; }, 30000, "editor shell ready");

	// Connect via WsClient and open Scenes/Sandbox.scene through the real scene-asset-action command.
	WsClient client;
	std::string wsErr;
	if (!client.Connect(port, wsErr))
		fail("E_SANDBOX_WS", wsErr);
	if (!client.SendText("{\"type\":\"hello\",\"protocolVersion\":1}", wsErr))
		fail("E_SANDBOX_HELLO", wsErr);
	{
		std::string msg, rerr;
		bool gotWelcome = false;
		for (int i = 0; i < 200 && !gotWelcome; ++i)
		{
			if (client.ReceiveText(msg, 50, rerr))
				gotWelcome = msg.find("\"type\":\"welcome\"") != std::string::npos;
			else
				runFrames(1);
		}
		if (!gotWelcome) fail("E_SANDBOX_WELCOME", "missing welcome");
	}
	{
		std::string cmd = R"({"type":"command","requestId":1,"command":"scene-asset-action","args":{"action":"open","path":"Scenes/Sandbox.scene"}})";
		if (!client.SendText(cmd, wsErr))
			fail("E_SANDBOX_OPEN_SEND", wsErr);
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		bool opened = false;
		while (!opened)
		{
			runFrames(1);
			std::string msg, rerr;
			if (client.ReceiveText(msg, 50, rerr) && JsonIsResult(msg) && JsonRequestId(msg) == 1)
			{
				if (!JsonErrorCode(msg).empty())
					fail("E_SANDBOX_OPEN", msg);
				opened = true;
			}
			if (std::chrono::steady_clock::now() >= deadline)
				fail("E_SANDBOX_OPEN_TIMEOUT", "scene-asset-action open timed out");
		}
	}
	runFrames(6);

	if (readInt("scene_entities") != 9 || readInt("scene_dirty") != 0)
		fail("E_SANDBOX_LOAD", "expected 9 entities and dirty=0, got entities=" +
			std::to_string(readInt("scene_entities")) + " dirty=" + std::to_string(readInt("scene_dirty")));

	auto capturePreview = [&](char const* stage) -> std::vector<uint8_t> {
		runFrames(3);
		for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts())
		{
			if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
			auto desc = view.m_ExternalTexture->GetDescriptor();
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, ImageHandle(view.m_ExternalTexture), desc.width, desc.height, &ok);
			if (!ok || pixels.empty()) fail("E_SANDBOX_PREVIEW_CAPTURE", stage);
			auto png = std::string("test_output/sandbox-") + stage + "-" + ctx.backendName.c_str() + ".png";
			stbi_write_png(png.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4);
			return pixels;
		}
		fail("E_SANDBOX_PREVIEW_TEX", stage);
		return {};
	};

	auto previewBefore = capturePreview("preview");
	int skyPixels = 0, groundPixels = 0, warmPixels = 0, playerCyanPixels = 0;
	for (size_t i = 0; i + 3 < previewBefore.size(); i += 4)
	{
		int r = previewBefore[i], g = previewBefore[i + 1], b = previewBefore[i + 2];
		if (g > 155 && r < 95 && b > 175) ++playerCyanPixels;
		else if (b > r + 35 && b > 150) ++skyPixels;
		else if (g >= r && g >= b && g > 70 && r > 45 && b > 45 && std::abs(g - r) < 40) ++groundPixels;
		else if (r > b + 35 && r > 120) ++warmPixels;
	}
	CA_LOG("TestPhysicsSandbox3D preview pixels ({}): sky={} ground={} warm={} playerCyan={}",
		ctx.backendName.c_str(), skyPixels, groundPixels, warmPixels, playerCyanPixels);
	if (skyPixels < 100 || groundPixels < 200 || warmPixels < 30)
		fail("E_SANDBOX_PREVIEW_PIXELS", "expected lit sky, ground, and warm ramps/crates in Sandbox.scene preview");

	// Enable offscreen play viewport so Play renders to GPU capture RT with zero extra OS windows.
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
	runFrames(2);

	auto panelOrigin = [&](char const* title) -> ImVec2 {
		ImGuiWindow* win = ImGui::FindWindowByName(title);
		if (!win) fail("E_SANDBOX_PANEL", title);
		ImVec2 pos = win->Pos;
		pos.x += win->WindowPadding.x;
		pos.y += win->TitleBarHeight + win->WindowPadding.y;
		return pos;
	};
	auto* editorInput = dynamic_cast<cawindow::WindowInputEndpoint*>(frameHost.window.get());
	if (!editorInput) fail("E_SANDBOX_INPUT", "missing native editor input endpoint");
	auto sendInput = [&](cawindow::WindowEvent ev) {
		editorInput->QueueInput(std::move(ev));
	};
#include "InspectorControls.inc"
	// Always restore original Sandbox.scene bytes even if an edit/save assertion fails.
	struct SceneFileRestoreGuard
	{
		std::filesystem::path path;
		std::vector<unsigned char> const* bytes = nullptr;
		~SceneFileRestoreGuard()
		{
			if (bytes && !bytes->empty())
			{
				std::ofstream out(path, std::ios::binary | std::ios::trunc);
				out.write(reinterpret_cast<char const*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
			}
		}
	} restoreGuard{ scenePath, &sceneBytesBefore };

	auto reopenSandboxScene = [&](int reqId) {
		std::string cmd = "{\"type\":\"command\",\"requestId\":" + std::to_string(reqId) +
			",\"command\":\"scene-asset-action\",\"args\":{\"action\":\"open\",\"path\":\"Scenes/Sandbox.scene\"}}";
		if (!client.SendText(cmd, wsErr))
			fail("E_SANDBOX_REOPEN_SEND", wsErr);
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		bool done = false;
		while (!done)
		{
			runFrames(1);
			std::string msg, rerr;
			if (client.ReceiveText(msg, 50, rerr) && JsonIsResult(msg) && JsonRequestId(msg) == reqId)
			{
				if (!JsonErrorCode(msg).empty())
					fail("E_SANDBOX_REOPEN", msg);
				done = true;
			}
			if (std::chrono::steady_clock::now() >= deadline)
				fail("E_SANDBOX_REOPEN_TIMEOUT", "reopen timed out");
		}
		runFrames(4);
	};

	// Verify selecting CrateForward (row 3 in Hierarchy) displays the RGB TransformGizmo3D overlay,
	// editing its X coordinate via Inspector + Save persists to disk & survives reopen, then restore original file.
	clickRow("Hierarchy", 18, section + 3.5f * line);
	runFrames(4);
	auto previewSelected = capturePreview("preview-selected");
	int gizmoRed = 0, gizmoGreen = 0, gizmoBlue = 0;
	for (size_t i = 0; i + 3 < previewSelected.size(); i += 4)
	{
		int r = previewSelected[i], g = previewSelected[i + 1], b = previewSelected[i + 2];
		if (r > 210 && g < 85 && b < 85) ++gizmoRed;
		else if (g > 210 && r < 85 && b < 85) ++gizmoGreen;
		else if (b > 210 && r < 85 && g < 110) ++gizmoBlue;
	}
	CA_LOG("TestPhysicsSandbox3D gizmo pixels ({}): R={} G={} B={}", ctx.backendName.c_str(), gizmoRed, gizmoGreen, gizmoBlue);
	if (previewSelected == previewBefore || gizmoRed < 8 || gizmoGreen < 8)
		fail("E_SANDBOX_GIZMO", "selecting CrateForward did not display visible RGB TransformGizmo3D overlay");

	setCoordinate(0, "1.5");
	runFrames(3);
	if (readInt("scene_dirty") != 1)
		fail("E_SANDBOX_EDIT_DIRTY", "editing CrateForward X did not mark Sandbox.scene dirty");
	clickSave();
	runFrames(4);
	if (readInt("scene_dirty") != 0)
		fail("E_SANDBOX_SAVE_CLEAN", "saving edited Sandbox.scene did not clear dirty");
	{
		std::vector<unsigned char> savedBytes;
		if (!ReadWholeFileBytes(scenePath, &savedBytes) || savedBytes == sceneBytesBefore)
			fail("E_SANDBOX_SAVE_DISK", "saved Sandbox.scene bytes did not change on disk");
		std::string savedText(savedBytes.begin(), savedBytes.end());
		if (savedText.find("1.5") == std::string::npos)
			fail("E_SANDBOX_SAVE_VALUE", "saved Sandbox.scene missing edited X=1.5");
	}
	reopenSandboxScene(2);
	if (readInt("scene_entities") != 9 || readInt("scene_dirty") != 0)
		fail("E_SANDBOX_REOPEN_STATE", "reopened Sandbox.scene had unexpected entity count or dirty state");

	// Restore exact original Sandbox.scene on disk and reopen before running Play verification.
	{
		std::ofstream out(scenePath, std::ios::binary | std::ios::trunc);
		out.write(reinterpret_cast<char const*>(sceneBytesBefore.data()), static_cast<std::streamsize>(sceneBytesBefore.size()));
	}
	reopenSandboxScene(3);
	previewBefore = capturePreview("preview-restored");

	auto clickPlay = [&]() {
		float buttonWidth = ImGui::CalcTextSize("保存").x + 2 * style.FramePadding.x + style.ItemSpacing.x;
		clickRow("Inspector", 2 * buttonWidth + 12, line + control / 2);
		runFrames(3);
	};
	auto clickStop = [&]() {
		clickRow("Inspector", 14, line + control / 2);
		runFrames(3);
	};

	auto capturePlay = [&](char const* stage) -> std::vector<uint8_t> {
		uint64_t graphSelf = readU64("scene_play_graph");
		if (graphSelf == 0) fail("E_SANDBOX_PLAY_CAPTURE", std::string(stage) + " missing scene_play_graph");
		auto* graph = reinterpret_cast<graphics_backend::GPUGraph*>(static_cast<uintptr_t>(graphSelf));
		ImageHandle captureImage;
		for (auto const& pass : graph->GetRenderPasses())
		{
			for (auto const& att : pass.GetAttachments())
			{
				if (att.GetType() == ImageHandle::ImageType::External && !captureImage.IsValid())
					captureImage = att;
			}
		}
		if (!captureImage.IsValid()) fail("E_SANDBOX_PLAY_CAPTURE", std::string(stage) + " missing external capture image");
		auto desc = captureImage.GetExternalManagedTexture()->GetDescriptor();
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, captureImage, desc.width, desc.height, &ok);
		if (!ok || pixels.empty()) fail("E_SANDBOX_PLAY_READBACK", stage);
		auto png = std::string("test_output/sandbox-") + stage + "-" + ctx.backendName.c_str() + ".png";
		stbi_write_png(png.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4);
		return pixels;
	};

	// Round 1 Play: verify third-person camera renders scene, Jolt simulation advances over 60 frames,
	// pixels change as ball/player settle, and editor preview remains untouched.
	clickPlay();
	pumpUntil([&] { return readInt("scene_play") == 1 && readU64("scene_play_graph") != 0; }, 10000, "play round 1 start");
	if (readText("scene_play_error") != "-")
		fail("E_SANDBOX_PLAY_ERROR", readText("scene_play_error"));
	auto playStart1 = capturePlay("play-start-1");
	int playSky = 0, playNonSky = 0;
	for (size_t i = 0; i + 3 < playStart1.size(); i += 4)
	{
		int r = playStart1[i], b = playStart1[i + 2];
		if (b > r + 35 && b > 150) ++playSky; else ++playNonSky;
	}
	if (playSky < 100 || playNonSky < 200)
		fail("E_SANDBOX_PLAY_PIXELS", "play third-person viewport looks blank");

	runFrames(60);
	auto playAfter60 = capturePlay("play-after60");
	if (playAfter60 == playStart1)
		fail("E_SANDBOX_PLAY_SIM", "Play viewport pixels did not change after 60 physics frames");

	auto previewDuringPlay = capturePreview("preview-during-play");
	if (previewDuringPlay != previewBefore)
		fail("E_SANDBOX_PLAY_ISOLATION", "Play mode altered editor preview rendering");

	clickStop();
	pumpUntil([&] { return readInt("scene_play") == 0; }, 5000, "play round 1 stop");
	if (readInt("scene_dirty") != 0)
		fail("E_SANDBOX_STOP_DIRTY", "Stop Play dirtied editor document");

	std::vector<unsigned char> sceneBytesAfter;
	if (!ReadWholeFileBytes(scenePath, &sceneBytesAfter) || sceneBytesAfter != sceneBytesBefore)
		fail("E_SANDBOX_DISK_ISOLATION", "Play mutated Sandbox.scene on disk");

	// Round 2 Play: repeat Play must restart cleanly from identical initial state.
	clickPlay();
	pumpUntil([&] { return readInt("scene_play") == 1 && readU64("scene_play_graph") != 0; }, 10000, "play round 2 start");
	auto playStart2 = capturePlay("play-start-2");
	if (playStart2 != playStart1)
		fail("E_SANDBOX_REPEAT_PLAY", "Repeat Play initial frame diverged from Round 1");
	clickStop();
	pumpUntil([&] { return readInt("scene_play") == 0; }, 5000, "play round 2 stop");

	CA_LOG("TestPhysicsSandbox3D PASSED ({}): preview lit OK, Play 60-step Jolt+ThirdPersonCamera OK, isolation & repeat-play deterministic OK",
		ctx.backendName.c_str());
}
