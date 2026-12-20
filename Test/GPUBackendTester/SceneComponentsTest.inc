// Extend the two-package editor fixture only after the original module acceptance sequence.
auto* editorInput = dynamic_cast<cawindow::WindowInputEndpoint*>(frameHost.window.get());
if (!editorInput) fail("E_SCENE_INPUT", "no window input endpoint");
auto sendInput = [&](cawindow::WindowEvent e) { editorInput->QueueInput(std::move(e)); };
#include "InspectorControls.inc"

SetEnvironmentVariableA("CA_SCENE_STORAGE", "1");
pumpUntil([&] { return EnvTextA("CA_SCENE_STORED") == "v4,11,22,77,v3"; }, 5000, "scene storage");
CA_LOG("Component asset storage: {}", EnvTextA("CA_SCENE_STORED"));
compile("SceneA", false);
pumpUntil([&] { return EnvTextA("CA_SCENE_VERSION") == "SceneA"; }, 90000, "load project without zone");
auto customScene = [&](int id) {
	return sendCommand(id, agentCommandJson(id, "scene-asset-action", R"({"action":"open","path":"Custom.scene"})"));
};
if (customScene(2011).find("\"ok\":true") == std::string::npos || readText("scene_document") != "Custom.scene")
	fail("E_COMPONENT_DOCUMENT", readText("script_compile_status"));
runFrames(5);
selectFirstEntity();
std::string const first = readText("scene_selection");
if (first != "6cca24a1-2c8b-4da4-a36d-5542538c9c61") fail("E_COMPONENT_SELECTION", first);
auto const file = content / "Custom.scene";
auto const product = products / "Custom.scene";
std::vector<unsigned char> saved;
if (!ReadWholeFileBytes(file,&saved)) fail("E_COMPONENT_IO", file.string());
auto registeredScene = ctx.pResourceManagingSystem->GetResource("Custom.scene");
auto bytesOf = [](const auto& resource) {
	ReverseRecordingBatch batch;
	resource->Serialize(&batch);
	return batch.Bytes;
};
if (!registeredScene || bytesOf(registeredScene) != saved) fail("E_COMPONENT_REGISTRY", "missing scene");
std::string broken(saved.begin(),saved.end());
broken.replace(broken.find("Extents"), 7, "Corrupt");
std::ofstream(file,std::ios::binary) << broken;
auto invalid = customScene(2012);
std::vector<unsigned char> check;
if (JsonErrorCode(invalid) != "E_SCENE_EDIT" || invalid.find("Corrupt") == invalid.npos ||
	readText("scene_selection") != first || readInt("scene_dirty") ||
	!ReadWholeFileBytes(file,&check) || std::string(check.begin(),check.end()) != broken ||
	!ReadWholeFileBytes(product,&check) || check != saved ||
	ctx.pResourceManagingSystem->GetResource("Custom.scene") != registeredScene || bytesOf(registeredScene) != saved)
	fail("E_COMPONENT_BAD_REOPEN", invalid);
std::ofstream(file,std::ios::binary).write(reinterpret_cast<char const*>(saved.data()), saved.size());
setCoordinate(0,"2.25");
if (!readInt("scene_dirty")) fail("E_COMPONENT_EDIT", readText("scene_edit_error"));
clickSave();
if (readInt("scene_dirty") || !ReadWholeFileBytes(file,&saved) ||
	!ReadWholeFileBytes(product,&check) || check != saved) fail("E_COMPONENT_SAVE", readText("scene_edit_error"));
setCoordinate(0,"4.25");
auto verifyDocument = [&](char const* version) {
	if (readText("scene_selection") != first || !readInt("scene_dirty") || EnvTextA("CA_SCENE_VERSION") != version ||
		!ReadWholeFileBytes(file,&check) || check != saved || !ReadWholeFileBytes(product,&check) || check != saved)
		fail("E_COMPONENT_PRESERVE", readText("scene_selection") + " " + EnvTextA("CA_SCENE_VERSION"));
};
auto playComponents = [&](char const* name, char const* expected) {
	phase(name);
	SetEnvironmentVariableA("CA_SCENE_VALUE", nullptr);
	SetEnvironmentVariableA("CA_SCENE_PLAY", "1");
	play();
	if (EnvTextA("CA_SCENE_VALUE") != expected) fail("E_COMPONENT_PLAY", EnvTextA("CA_SCENE_VALUE"));
	CA_LOG("Scene play {}: {}", name, expected);
};
verifyDocument("SceneA");
playComponents("component-play", "SceneA,4.25,11,33,missing");
compile("SceneBad", false);
waitStatus("停止试玩后生效");
verifyDocument("SceneA");
stop();
waitStatus("missing component fixture.box v2");
CA_LOG("Document rejected candidate: {}", readText("script_compile_status"));
verifyDocument("SceneA");
playComponents("component-rollback", "SceneA,4.25,11,33,missing");
stop();
compile("SceneFixed", false);
pumpUntil([&] { return EnvTextA("CA_SCENE_VERSION") == "SceneFixed"; }, 90000, "restore zone package");
verifyDocument("SceneFixed");
SetEnvironmentVariableA("CA_SCENE_COLLECT","1");
pumpUntil([&] { return EnvTextA("CA_SCENE_CONTEXTS") == "False,False,True"; }, 10000, "scene script collection");
CA_LOG("Scene contexts: {}", EnvTextA("CA_SCENE_CONTEXTS"));
playComponents("component-fixed", "SceneFixed,4.25,11,33,84");
stop();
verifyDocument("SceneFixed");
