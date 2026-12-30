// Continue on the document that had no registered zone when it was opened.
row(2);
input(3, "86");
shot("zone");
compile("SceneLost", false);
waitStatus("missing component fixture.zone v3");
verifyDocument("SceneFixed");
SetEnvironmentVariableA("CA_SCENE_COLLECT", "zone");
pumpUntil([&] { return EnvTextA("CA_ZONE_CONTEXT") == "False" &&
    EnvTextA("CA_SCENE_CONTEXTS") == "False,False,True"; }, 10000, "second rejected context");
shot("rejected");
playComponents("component-preserved", "SceneFixed,4.25,11,33,86");
stop();
verifyDocument("SceneFixed");
row(2);
input(3, "87");
playComponents("component-resumed", "SceneFixed,4.25,11,33,87");
stop();
verifyDocument("SceneFixed");
clickClose(); clickConfirmation(1);
if (readText("scene_document") != "-") fail("E_COMPONENT_CLOSE", readText("scene_document"));

auto openLevel = [&](std::string const& name) {
    int id = ++request;
    auto response = sendCommand(id, agentCommandJson(id, "scene-asset-action",
        ("{\"action\":\"open\",\"path\":\"" + name + "\"}").c_str()));
    if (response.find("\"ok\":true") == response.npos || readText("scene_document") != name)
        fail("E_COMPONENT_OPEN", response);
    runFrames(3); selectFirstEntity();
    if (readText("scene_selection") != first || readInt("scene_dirty")) fail("E_COMPONENT_REOPEN", name);
};
auto selectSecond = [&] {
    clickRow("Hierarchy", 14, section + line + ImGui::GetFontSize() / 2);
    if (readText("scene_selection") != "bd318ac9-93db-4f23-a322-1fcb7f2b0021")
        fail("E_COMPONENT_SECOND", readText("scene_selection"));
};
auto const source = products / "Editing.scene";
auto const target = products / "Editing.scene";
auto saveEvidence = [&](std::string const& name) {
    if (!readInt("scene_dirty") || readText("scene_selection") != first)
        fail("E_COMPONENT_DIRTY", name + " " + readText("scene_edit_error"));
    clickSave();
    if (readInt("scene_dirty") || !ReadWholeFileBytes(source, &saved) ||
        !ReadWholeFileBytes(target, &check) || saved != check)
        fail("E_COMPONENT_FILES", name + " " + readText("scene_edit_error"));
    std::filesystem::copy_file(source, "test_output/" + name + ".scene", std::filesystem::copy_options::overwrite_existing);
    openLevel("Editing.scene");
};
openLevel("Editing.scene");
auto addDefault = [&] {
    row(0);
    clickRow("Inspector", 16, componentTop + control + ImGui::GetFontSize() / 2);
};
addDefault(); // Body
shot("body");
addDefault(); // Box
shot("box");
selectSecond();
addDefault(); addDefault();
row(2);
shot("mismatch");
selectFirstEntity();
saveEvidence("defaults");
std::filesystem::copy_file(source, products / "Other.scene", std::filesystem::copy_options::overwrite_existing);
row(1);
input(3, "8");
input(4, "5.50");
input(3, "12345", false);
shot("draft");
press(CA_KEY_ESCAPE);
input(3, "888", false);
selectSecond(); row(1); press(CA_KEY_ENTER);
selectFirstEntity(); row(1);
input(3, "777", false);
openLevel("Other.scene");
row(1); press(CA_KEY_ENTER);
if (readInt("scene_dirty")) fail("E_COMPONENT_DRAFT", "stale entity or document input");
openLevel("Editing.scene"); row(1);
input(3, "-");
shot("invalid");
if (readInt("scene_dirty")) fail("E_COMPONENT_INVALID", "invalid integer committed");
input(3, "16777217");
row(2); // Awake
input(4, "7.25");
row(5); // Mode
clickRow("Inspector", 16, componentTop + 6 * control + ImGui::GetFontSize() / 2);
shot("edited");
row(1); row(2); // Collapse Body, expand Box
input(3, "9.5");
input(4, "1e200");
shot("bad-vector");
input(4, "2");
shot("vector");
auto verifyPending = [&] {
    if (readText("scene_selection") != first || !readInt("scene_dirty") ||
        !ReadWholeFileBytes(source, &check) || check != saved || !ReadWholeFileBytes(target, &check) || check != saved)
        fail("E_COMPONENT_PENDING", readText("scene_selection"));
};
verifyPending();
phase("body-play");
SetEnvironmentVariableA("CA_BODY_PLAY", first.c_str());
play();
shot("playing");
verifyPending();
auto const bodyValue = EnvTextA("CA_BODY_VALUE");
CA_LOG("Component Inspector play {}", bodyValue);
if (bodyValue != first + ",16777217,-64,84") fail("E_COMPONENT_BODY", bodyValue);
stop();
verifyPending();
saveEvidence("edited");
row(1);
shot("reopened");
row(1); row(2);
shot("before-removal");
row(7); // remove the expanded Box below its fields
saveEvidence("removed");
shot("removed");
