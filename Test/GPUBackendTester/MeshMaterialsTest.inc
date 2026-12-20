auto& editRequest = request;
auto pageEval = [&](std::string const& expression) {
	return command("ui-action", "{\"expression\":" + JsonEscapeForTest(expression) + "}");
};
auto refShot = [&](std::string name) {
	runFrames(2);
	auto result = command("ui-screenshot", R"({"target":"panel:Inspector"})");
	auto png = JsonStringField(result,"path");
	if (!std::filesystem::is_regular_file(png)) fail("E_MAT_SHOT",result);
	std::filesystem::copy_file(png, "test_output/inspector-" + name + ".png", std::filesystem::copy_options::overwrite_existing);
};
#include "CreateMenuAsset.inc"
#include "ReferenceDrag.inc"
const std::string gold = "Models/Gold.mat", white = "Models/Ivory.mat", leaf = "Models/Leaf.mat";
const std::string standard = R"({"type":"material.standard","version":1,"data":{"Albedo":[1,1,1,1],"AlbedoMap":null,"Metallic":0,"Roughness":0.5}})";
const std::string green = R"({"type":"material.foliage","version":1,"data":{"Albedo":[0,1,1,1],"WindStrength":0}})";
createMenuAsset("material.standard","Gold",".mat","M Material/Standard",standard);
createMenuAsset("material.standard","Ivory",".mat","M Material/Standard",standard);
createMenuAsset("material.foliage","Leaf",".mat","F Material/Foliage",green);
auto select = [&](int i) {
	clickRow("Hierarchy",14,section+(i-1)*line+ImGui::GetFontSize()/2);
	runFrames(3);
	if (readText("scene_selection") != "09090909-0404-4404-8404-00000000000" + std::to_string(i) ||
		readText("asset_document") != "-") fail("E_MAT_ENTITY", readText("scene_selection"));
};
auto pickGold = [&] {
	pageEval("document.querySelector('.tree-file[data-path=\"Models/Gold.mat\"]').click()");
	pumpUntil([&] {return readText("asset_document") == gold;}, 6000, "inspecting Gold");
	runFrames(3);
};
auto button = [&](int col, int row = 0) {
	float width = ImGui::CalcTextSize("保存").x + 2*style.FramePadding.x + style.ItemSpacing.x;
	clickRow("Inspector", 14 + col*width, line + (row+.5f)*control);
	runFrames(3);
};
auto requireState = [&](std::string const& name, bool ok) {
	if (ok) return;
	refShot("failed-" + name);
	fail("E_MATERIAL",name+" "+readText("scene_edit_error")+" "+readText("reference_error")+" "+
		readText("asset_edit_error")+" "+readText("shell_scene_error"));
};
auto snapshot = [&](std::string stage,bool game = false) {
	capture(stage, game);
	std::ofstream data("test_output/materials.tsv",std::ios::app);
	data << stage << '\t' << EnvTextA("CA_MAT_HITS") << '\t' << (game ? EnvTextA("CA_GAME_HITS") : "-")
		<< '\t' << readText("asset_document") << '\t' << readInt("asset_dirty") << '\t' << readInt("asset_undo")
		<< '\t' << readInt("asset_redo") << '\t' << readText("shell_scene_error") << '\t' << readText("reference_error") << '\n';
	if (!data) fail("E_MAT_LOG",stage);
	for (auto const& root : {content,products}) {
		auto dir = std::filesystem::path("test_output/disk") / stage / (root == content ? "src" : "dst");
		std::filesystem::create_directories(dir);
		for (auto const& path : {gold,white,leaf,std::string("Level.scene")})
			if (std::filesystem::exists(root/path)) std::filesystem::copy_file(root/path,dir/std::filesystem::path(path).filename());
	}
};
const float top = line + 4*control + 2*section;
const float stdY = top + control + section + .5f*control;
const float leafY = stdY + control + line;
auto choose = [&](float y,int index) {
	clickRow("Inspector", 27, y);
	clickRow("Inspector", 30, y+control/2+line*(1.5f+index));
	runFrames(3);
};
auto clear = [&](float y) {
	float x = ImGui::CalcTextSize("标准 · 选择").x + 2*style.FramePadding.x + style.ItemSpacing.x + 12;
	clickRow("Inspector",x,y);
};
select(1); refShot("targets");
dragRef(gold,stdY);
requireState("mounted",readInt("scene_dirty") && readInt("reference_changes") == 1);
select(2); dragRef(gold,stdY);
select(3); choose(stdY,1);
requireState("third",readInt("reference_changes")==3);
clickSave(); snapshot("mounted");
select(1); dragRef(leaf,stdY);
requireState("wrong",readInt("reference_changes")==3 && !readInt("scene_dirty") &&
	readText("reference_error").find("material.foliage")!=std::string::npos);
snapshot("wrong"); refShot("wrong");
select(2); select(1);
std::filesystem::rename(products/leaf,products/"Models/Leaf.hold");
dragRef(leaf,leafY);
requireState("no-product",readInt("reference_changes")==3 && !readInt("scene_dirty") &&
	readText("reference_error").find("产物")!=std::string::npos);
snapshot("no-product");
std::filesystem::rename(products/"Models/Leaf.hold",products/leaf);
select(2); select(1); choose(leafY,0);
requireState("switch",readInt("reference_changes")==4 && readInt("scene_dirty"));
snapshot("foliage");
clickSave(); clickClose(); open("Level.scene"); snapshot("reopened-leaf");
select(1); choose(stdY,0);
requireState("back",readInt("reference_changes")==5);
clickSave(); snapshot("shared");
std::filesystem::rename(content/white, content/"Models/Ivory.hold");
pageEval("document.querySelector('#refresh-assets').click()");
pumpUntil([&] {return readText("shell_scene_error").find("Ivory.mat")!=std::string::npos;},8000,"missing source");
snapshot("missing");
std::filesystem::rename(content/"Models/Ivory.hold",content/white);
pageEval("document.querySelector('#refresh-assets').click()");
runFrames(8); select(3); clear(stdY); choose(stdY,1);
requireState("repaired",readInt("reference_changes")==7 && readText("shell_scene_error")=="-");
clickSave(); snapshot("fixed");
{
	auto* registry = ctx.pResourceManagingSystem;
	auto const* key = white.c_str();
	auto saved = registry->GetResource(key);
	auto prior = registry->ResourceRegistration(key,saved.get());
	if (!saved || !prior || !registry->ReleaseResource(key) || registry->ResourceRegistration(key,saved.get()))
		fail("E_MAT_DETACH",white);
	registry->RegisterResource(key,saved);
	auto next = registry->ResourceRegistration(key,saved.get());
	if (!next || next == prior || registry->GetResource(key).get() != saved.get()) fail("E_MAT_REATTACH",white);
	CA_LOG("Ivory same object registration {} -> {}",prior,next);
	SetEnvironmentVariableA("CA_MAT_STALE","1");
	runFrames(1);
	requireState("stale",readText("shell_scene_error").find("登记已失效")!=std::string::npos);
	snapshot("stale");
	SetEnvironmentVariableA("CA_MAT_STALE",nullptr);
	clear(stdY); choose(stdY,1); clickSave(); snapshot("rebound");
}
open("Version.scene"); snapshot("version");
open("Empty.scene"); snapshot("empty");
open("Conflict.scene"); select(1); snapshot("conflict"); refShot("conflict");
open("Level.scene");
pickGold(); refShot("gold");
float const field = line + 2*control + section + .5f*control;
auto edit = [&](int n,char const* value) {clickRow("Inspector",108,field+n*control);replaceInput(value);};
edit(2,"0");
requireState("color",readInt("asset_dirty")==1 && readInt("asset_undo")==1);
snapshot("magenta");
button(0,1); snapshot("undo");
button(1,1); snapshot("redo");
clickRow("Inspector",108,field+7*control+line); replaceInput("0.5");
dragRef("Models/Tile.png", field+5*control);
refShot("map");
requireState("texture",readInt("asset_undo")==3 && readText("reference_key")=="Models/Tile.png");
snapshot("texture");
select(1);
auto tint = [&] {
	clickRow("Inspector",14,top+control/2);
	clickRow("Inspector",14,top+control+line/2);
	clickRow("Inspector",90,top+4.5f*control); replaceInput("0");
};
tint(); snapshot("tint");
clickRow("Inspector",14,top+5.5f*control); snapshot("removed");
tint(); snapshot("dual-dirty");
const std::string playKey = "Models/PlayGuard.mat";
auto generation = JsonStringField(command("asset-authoring",R"({"action":"catalog"})"),"generation");
auto createRequest = R"({"action":"create","directory":"Models","typeId":"material.standard","generation":")"
	+ generation + R"(","name":"PlayGuard"})";
auto noCreation = [&] {
	return !std::filesystem::exists(content/playKey) && !std::filesystem::exists(products/playKey) &&
		!ctx.pResourceManagingSystem->HasResource(playKey.c_str());
};
requireState("before-play", !generation.empty() && noCreation());
play(); snapshot("play",true);
auto selection = readText("scene_selection");
auto denied = command("asset-authoring",createRequest);
auto reason = JsonStringField(denied,"message");
requireState("play-create", JsonHas(denied, "\"ok\":false") && JsonErrorCode(denied) == "E_ASSET_AUTHORING" &&
	reason.find("试玩") != reason.npos && reason.find("只读") != reason.npos && noCreation() &&
	readInt("scene_play")==1 && readInt("scene_dirty")==1 && readText("scene_document")=="Level.scene" &&
	readText("scene_selection")==selection && readText("asset_document")=="-");
SetEnvironmentVariableA("CA_MAT_MUTATE","1"); snapshot("mutated",true);
stop(); SetEnvironmentVariableA("CA_MAT_MUTATE",nullptr);
snapshot("stopped");
pickGold(); snapshot("retained");
auto created = command("asset-authoring",createRequest);
auto defaultPair = [&](std::string const& key) {
	std::vector<unsigned char> src, dst;
	return ReadWholeFileBytes(content/key,&src) && ReadWholeFileBytes(products/key,&dst) && src == dst &&
		std::string(src.begin(),src.end()) == standard;
};
requireState("retry-create", JsonHas(created, "\"ok\":true") && JsonStringField(created,"path")==playKey &&
	defaultPair(playKey) && ctx.pResourceManagingSystem->HasResource(playKey.c_str()) &&
	readInt("scene_play")==0 && readInt("scene_dirty")==1 && readText("scene_selection")==selection &&
	readText("asset_document")==gold && readInt("asset_dirty")==1 && readInt("asset_undo")==3 && defaultPair(gold));
CA_LOG("Rejected {} during play ({}), identical request created defaults after stop",playKey,reason);
compile("B"); waitVersion("B"); snapshot("reloaded");
button(0); snapshot("asset-saved");
button(2); select(1); clickSave(); snapshot("scene-saved");
clickClose(); open("Level.scene"); pickGold(); snapshot("reopened");
refShot("reopened");
