// A separate real Mesh3D project, with the ECS option enabled. The Python driver
// checks the independent entity/parameter and pixel expectations for every stage.
auto* editorInput = dynamic_cast<cawindow::WindowInputEndpoint*>(frameHost.window.get());
if (!editorInput) fail("E_VIEW_INPUT", "missing native editor input endpoint");
auto sendInput = [&](cawindow::WindowEvent e) { editorInput->QueueInput(std::move(e)); };
#include "InspectorControls.inc"
int request = 5800;
auto command = [&](char const* name, std::string args) {
	int id = ++request;
	return sendCommand(id, agentCommandJson(id, name, args.c_str()));
};
auto sceneAction = [&](std::string action, std::string path) {
	auto result = command("scene-asset-action", "{\"action\":\"" + action + "\",\"path\":\"" + path + "\"}");
	if (result.find("\"ok\":true") == result.npos) fail("E_VIEW_ACTION", result);
	runFrames(4);
};
auto open = [&](std::string path) {
	sceneAction("open", path);
	if (readText("scene_document") != path) fail("E_VIEW_DOCUMENT", path);
};
auto pixels = [&](std::string name, ImageHandle image, int w, int h) {
	bool ok = false;
	auto rgba = ReadbackRGBA(ctx, image, w, h, &ok);
	auto path = "test_output/view-" + name + ".png";
	if (!ok || !stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4)) fail("E_VIEW_PNG", path);
};
auto capture = [&](std::string name, bool game = false) {
	runFrames(3);
	auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
	frameHost.RunFrame(target);
	bool found = false;
	for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts()) {
		if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
		auto desc = view.m_ExternalTexture->GetDescriptor();
		pixels(name, ImageHandle(view.m_ExternalTexture), desc.width, desc.height);
		found = true;
		break;
	}
	if (!found) fail("E_VIEW_OUTPUT", name);
	if (game) {
		HostProbeReadings value;
		if (!ReadHostProbeReadings("test_output/TestEditorAgentControl.log", "referenced-mesh", &value))
			fail("E_VIEW_GAME", name);
		auto image = ResolveProbeObjects(value).captureImage;
		if (!image.IsValid()) fail("E_VIEW_GAME_IMAGE", name);
		pixels(name + "-game", image, 320, 240);
	}
	std::ofstream log("test_output/views.tsv", std::ios::app);
	log << name << '\t' << readText("scene_document") << '\t' << readInt("scene_dirty") << '\t' << readInt("scene_play")
		<< '\t' << EnvTextA("CA_VIEW_ROWS") << '\t' << EnvTextA("CA_VIEW_DRAW") << '\t' << EnvTextA("CA_VIEW_SESSION")
		<< '\t' << (game ? EnvTextA("CA_GAME_DRAW") : "-") << '\t' << readText("scene_selection") << '\n';
	CA_LOG("Mesh view {} {} {} {}", name, EnvTextA("CA_VIEW_ROWS"), EnvTextA("CA_VIEW_DRAW"), EnvTextA("CA_VIEW_SESSION"));
	if (!log) fail("E_VIEW_LOG", name);
};
auto play = [&] {
	float button = ImGui::CalcTextSize("保存").x + 2 * style.FramePadding.x + style.ItemSpacing.x;
	clickRow("Inspector", 2 * button + 12, line + control / 2);
	runFrames(3);
	if (readInt("scene_play") != 1) fail("E_VIEW_PLAY", readText("scene_play_error"));
};
auto stop = [&] {
	clickRow("Inspector", 14, line + control / 2);
	runFrames(3);
	if (readInt("scene_play")) fail("E_VIEW_STOP", readText("scene_play_error"));
};
auto compile = [&](std::string name) {
	std::ofstream source(content / "ViewVersion.cs");
	source << "internal static class ViewVersion { public static readonly string Name = \"" << name << "\"; }\n";
	if (!source) fail("E_VIEW_FILE", name);
};
auto waitVersion = [&](std::string name) {
	pumpUntil([&] { return EnvTextA("CA_VIEW_ROWS").starts_with(name + "|") &&
		readText("script_compile_status").find("已生效") != std::string::npos; }, 90000, name.c_str());
};
SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "cached");
SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
pumpUntil([&] { return readText("script_compile_status").find("已生效") != std::string::npos; }, 90000, "Mesh3D bootstrap");
open("Level.scene");
waitVersion("A");
if (EnvTextA("CASCADED_MESH_VIEWS") == "materials") {
#include "MeshMaterialsTest.inc"
} else {
SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", "1");
SetEnvironmentVariableA("CASCADED_TEST_VIEWPORT_PURPOSE", "game");
capture("idle");
if (EnvTextA("CA_VIEW_GAME_IDLE") != "1") fail("E_VIEW_IDLE", "no Game viewport observed");
SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", nullptr);
SetEnvironmentVariableA("CASCADED_TEST_VIEWPORT_PURPOSE", nullptr);
selectFirstEntity();
setCoordinate(0,"0.375");
capture("moved");
const float componentTop = line + 4 * control + 2 * section;
auto row = [&](int index, float x = 14) { clickRow("Inspector", x, componentTop + (index + .5f) * control); };
row(1);
row(4, 90); replaceInput("1");
capture("magenta");
row(5);
capture("removed");
row(0);
clickRow("Inspector", 14, componentTop + control + line / 2);
capture("added");
row(3, 90); replaceInput("0");
capture("edited");
for (std::string round : {"1", "2"}) {
	play(); capture("play" + round, true);
	stop(); capture("stop" + round);
}
compile("Reject");
pumpUntil([&] { return readText("script_compile_status").find("view-trial-rejected") != std::string::npos; },
	90000, "view candidate reached projection");
CA_LOG("Candidate refusal {}", readText("script_compile_status"));
capture("rejected");
setCoordinate(0,"0.25");
capture("after-failure");
compile("B"); waitVersion("B"); capture("accepted");
sceneAction("add-mesh", "Models/Diamond.obj");
capture("mesh");
clickClose(); clickConfirmation(1);
if (readText("scene_document") != "-") fail("E_VIEW_CLOSE", readText("scene_document"));
open("Other.scene"); capture("other");
open("Legacy.scene"); capture("legacy");
}
