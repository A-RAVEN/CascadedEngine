// Isolated scene and real PNG importer. Page evaluation locates rows, never substitutes for pointer events.
pumpUntil([&] { return EnvTextA("RELOAD_ACTIVE") == "1"; }, 90000, "reference script activation");
auto refShot = [&](std::string const& name) {
    runFrames(2);
    int id = ++editRequest;
    auto result = sendCommand(id, agentCommandJson(id, "ui-screenshot", R"({"target":"panel:Inspector"})"));
    auto png = JsonStringField(result, "path");
    if (!std::filesystem::is_regular_file(png)) fail("E_REF_SHOT", result);
    std::filesystem::copy_file(png, "test_output/ref-" + name + ".png", std::filesystem::copy_options::overwrite_existing);
};
auto fileValue = [&](auto path) {
    std::vector<unsigned char> bytes;
    if (!ReadWholeFileBytes(path, &bytes)) fail("E_REF_FILE", path.string());
    return std::string(bytes.begin(),bytes.end());
};
for (auto dir : {"Models", "Other"}) {
    std::vector<unsigned char> bytes;
    auto color = std::string(dir) == "Models" ? std::vector<unsigned char>{41,51,61,255} :
        std::vector<unsigned char>{141,151,161,255};
    if (!ReadWholeFileBytes(products / dir / "Tile.tex", &bytes) || bytes != ExpectedTextureBytes(color,1,1))
        fail("E_REF_PRODUCT",dir);
}
auto probeRef = [&](char const* op, std::string expected) {
    SetEnvironmentVariableA("RELOAD_REF", nullptr);
    SetEnvironmentVariableA("RELOAD_REF_CHECK", op);
    pumpUntil([&]{ return !EnvTextA("RELOAD_REF").empty(); }, 8000, op);
    auto result = EnvTextA("RELOAD_REF");
    CA_LOG("Reference probe {} = {}", op, result);
    if (result != expected) fail("E_REF_PROBE", result);
};
auto openInk = [&] {
    pageEval("document.querySelector('#refresh-assets').click()");
    runFrames(10);
    pumpUntil([&] {
        if (readText("asset_document") == "Models/Ink.mat") return true;
        pageEval("document.querySelector('.tree-file[data-path=\"Models/Ink.mat\"]').click()");
        runFrames(6);
        return readText("asset_document") == "Models/Ink.mat";
    }, 10000, "Ink.mat selection");
    runFrames(3);
};
auto verifyRef = [&](std::string value, long long changes, int dirty, bool scene = false) {
    runFrames(3);
    auto actual = readText("reference_key");
    auto touched = readInt(scene ? "scene_dirty" : "asset_dirty");
    CA_LOG("Reference {} changes={} dirty={} target={} error={}",actual,readInt("reference_changes"),
        touched,readText("asset_document"),readText("reference_error"));
    if (actual != value || touched != dirty || readInt("reference_changes") != changes ||
        (scene ? readText("scene_selection") != firstEntity || readText("asset_document") != "-" :
            readText("asset_document") != "Models/Ink.mat"))
        fail("E_REF_VALUE", actual + " expected " + value + " " + readText("reference_error"));
};
#include "ReferenceDrag.inc"
const float pickRow = line + 2*control + section + control/2;
auto refButton = [&](int n) {
    float width = ImGui::CalcTextSize("保存").x + style.FramePadding.x*2 + style.ItemSpacing.x;
    clickRow("Inspector",14 + n*width,line + control/2);
};
auto checkInk = [&](std::string value, int order = 1) {
    for (auto const& root : {content, products}) {
        auto actual = fileValue(root / "Models/Ink.mat");
        auto expected = R"({"type":"fixture.ink","version":1,"data":{"Map":)" + value +
            R"(,"Order":)" + std::to_string(order) + "}}";
        if (actual != expected) fail("E_REF_INK",actual);
    }
};
const std::string tile = "Models/Tile.png";
openInk(); refShot("empty"); verifyRef("-",0,0);
clickRow("Inspector", 21, pickRow); refShot("picker");
clickRow("Inspector", 26, pickRow + control/2 + line*1.5f);
verifyRef(tile,1,1); checkInk("null"); probeRef("preview","preview");
refButton(0); checkInk("\"Models/Tile.png\"");
clickRow("Inspector",100,pickRow);
verifyRef("-",2,1);
clickRow("Inspector",14,line + 1.5f*control); verifyRef(tile,2,0);
clickRow("Inspector",60,line + 1.5f*control); verifyRef("-",2,1);
refButton(0); checkInk("null");
for (auto mode : {"outside","escape","focus","switch"}) {
    dragRef(tile,pickRow,mode);
    if (std::string(mode) == "switch") openInk();
    verifyRef("-",2,0); checkInk("null");
}
dragRef(tile,pickRow); verifyRef(tile,3,1);
dragRef(tile,pickRow); verifyRef(tile,3,1);
refShot("dropped"); refButton(0); checkInk("\"Models/Tile.png\"");
refButton(2);
// A valid key can outlive either side of the import. Editing a sibling never clears it.
auto hideFile = [&](std::filesystem::path path, std::string tag, char const* op) {
    auto away = project / (tag + ".held");
    std::filesystem::rename(path, away);
    probeRef(op, "rejected");
    openInk(); refShot(tag);
    if (readText("reference_status").find(tag == "image" ? "源文件缺失" : "纹理尚未导入") == std::string::npos)
        fail("E_REF_MISSING", readText("reference_status"));
    clickRow("Inspector",100,pickRow + control + line*2);
    replaceInput(tag == "image" ? "62" : "63");
    verifyRef(tile,3,1); refButton(0);
    checkInk("\"Models/Tile.png\"",tag == "image" ? 62 : 63);
    refButton(2);
    std::filesystem::rename(away, path);
};
hideFile(content / tile,"image","missing");
hideFile(products / "Models/Tile.tex","product","unimported");
probeRef("preview","preview");
std::filesystem::copy_file(content / "Level.scene",content / "Refs.scene",std::filesystem::copy_options::overwrite_existing);
assetAction("Refs.scene"); selectFirstEntity();
float add = line+control+section+control*3+section+control/2;
clickRow("Inspector",18,add); refShot("add");
clickRow("Inspector",18,add + control/2 + line/2);
refShot("component");
float dest = add + control*3;
verifyRef("-",3,1,true);
clickSave(); verifyRef("-",3,0,true);
dragRef("Other/Ink.mat",dest); verifyRef("-",3,0,true);
refShot("wrong");
if (readText("reference_error").find("fixture.ink") == std::string::npos ||
    readText("reference_error").find("fixture.grass") == std::string::npos)
    fail("E_REF_TYPE",readText("reference_error"));
dragRef("Models/Ink.mat",dest); verifyRef("Models/Ink.mat",4,1,true); refShot("material");
clickSave(); verifyRef("Models/Ink.mat",4,0,true);
auto inkFile = products / "Models/Ink.mat";
auto goodInk = fileValue(inkFile);
std::ofstream(inkFile) << R"({"type":"fixture.ink","version":41,"data":{"Map":null,"Order":14}})";
probeRef("Unsupported version","rejected");
clickRow("Inspector",99,dest - control);
replaceInput("77");
verifyRef("Models/Ink.mat",4,1,true);
refShot("version");
if (readText("reference_status").find("Unsupported version 41") == std::string::npos)
    fail("E_REF_VERSION",readText("reference_status"));
clickSave(); verifyRef("Models/Ink.mat",4,0,true);
auto sceneBytes = fileValue(content / "Refs.scene");
if (sceneBytes.find(R"("Layer":77)") == sceneBytes.npos) fail("E_REF_SIBLING",sceneBytes);
std::ofstream(inkFile) << goodInk;
if (sceneBytes != fileValue(products / "Refs.scene") ||
    sceneBytes.find(R"("Material":"Models/Ink.mat")") == sceneBytes.npos ||
    sceneBytes.find(firstEntity) == sceneBytes.npos) fail("E_REF_SCENE",sceneBytes);
clickClose();
for (auto const& root : {content, products})
    std::filesystem::copy_file(root / "Models/Ink.mat", root / "Models/Fresh.mat");
probeRef("read","Models/Ink.mat/Models/Tile.png/41/141/retired");
assetAction("Refs.scene"); selectFirstEntity(); clickRow("Inspector",20,add + control);
verifyRef("Models/Ink.mat",4,0,true);
assetAction("Level.scene");
CA_LOG("Reference picker, imported PNG, pointer drag, scene UUID and new scope passed");
