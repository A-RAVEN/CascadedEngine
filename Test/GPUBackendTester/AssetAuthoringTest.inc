// Inside TestEditorAgentControl, after activation of the isolated game's first version.
auto authoring = [&](std::string const& args) {
	int id = ++editRequest;
	return sendCommand(id, agentCommandJson(id, "asset-authoring", args.c_str()));
};
auto rejectAuthoring = [&](std::string const& args) {
	auto result = authoring(args);
	if (JsonErrorCode(result) != "E_ASSET_AUTHORING") fail("E_AUTHORING_REJECT", result);
	CA_LOG("Asset authoring rejected: {}", result);
};
auto const catalog = authoring(R"({"action":"catalog"})");
auto const generation = JsonStringField(catalog, "generation");
if (generation.empty() || catalog.find("fixture.grass") == catalog.npos || catalog.find("reload.settings") != catalog.npos)
	fail("E_AUTHORING_MENU", catalog);
auto createArgs = [&](std::string name) {
	return R"({"action":"create","directory":"Models","typeId":"fixture.gold","generation":")" + generation +
		R"(","name":")" + name + "\"}";
};
#include "CreateMenuAsset.inc"
createMenuAsset("fixture.gold", "Gold", ".mat", "Au Material/Gold", R"({"type":"fixture.gold","version":2,"data":{"Weight":31}})");
createMenuAsset("fixture.grass", "Grass", ".mat", "Leaf Material/Grass", R"({"type":"fixture.grass","version":1,"data":{"Height":17}})");
createMenuAsset("fixture.config", "World", ".config", "Cfg Options/World", R"({"type":"fixture.config","version":1,"data":{"Size":64}})");
rejectAuthoring(createArgs("Gold"));
rejectAuthoring(createArgs("../outside"));
rejectAuthoring(R"({"action":"drag","path":"Models/Gold.mat","gesture":"not-enabled"})");
auto selectArgs = [&](std::string key, int seq) {
	return R"({"action":"select","generation":")" + generation + R"(","path":"Models/)" + key +
		R"(","sequence":)" + std::to_string(seq) + "}";
};
if (JsonStringField(authoring(selectArgs("Grass.mat", 2)), "typeId") != "fixture.grass")
	fail("E_AUTHORING_SELECT", "wrong type");
rejectAuthoring(selectArgs("Gold.mat", 1));
std::string const bad = R"({"type":"fixture.gold","version":99,"data":{"Weight":31}})";
std::ofstream(content / "Models/Bad.mat") << bad;
rejectAuthoring(selectArgs("Bad.mat", 3));
std::filesystem::copy_file(content / "Models/Gold.mat", content / "Models/Wrong.config");
rejectAuthoring(selectArgs("Wrong.config", 4));
for (auto only : {content, products}) {
	std::string name = only == content ? "Source" : "Product";
	std::string key = "Models/" + name + ".mat";
	std::ofstream(only / key) << "old";
	rejectAuthoring(createArgs(name));
	std::vector<unsigned char> bytes;
	if (std::filesystem::exists((only == content ? products : content) / key) ||
		!ReadWholeFileBytes(only / key, &bytes) || std::string(bytes.begin(), bytes.end()) != "old" ||
		ctx.pResourceManagingSystem->GetResource(key.c_str())) fail("E_AUTHORING_OVERWRITE", key);
}
ctx.pResourceManagingSystem->CreateResource("fixture.gold", "Models/Existing.mat");
auto const existing = ctx.pResourceManagingSystem->GetResource("Models/Existing.mat");
rejectAuthoring(createArgs("Existing"));
if (!existing || ctx.pResourceManagingSystem->GetResource("Models/Existing.mat") != existing ||
	std::filesystem::exists(content / "Models/Existing.mat") || std::filesystem::exists(products / "Models/Existing.mat") ||
	std::filesystem::exists(products / "reload-settings.json")) fail("E_AUTHORING_SIDE_EFFECT", "unrelated write or replacement");
ctx.pResourceManagingSystem->ReleaseResource("Models/Existing.mat");
SetEnvironmentVariableA("CHECK_CREATED_ASSETS", "1");
pumpUntil([&] { return EnvTextA("RELOAD_CREATED") == "31,17,64,73,31"; }, 5000, "check created registration before Load");
CA_LOG("Asset registration before Load and unsaved settings: {}", EnvTextA("RELOAD_CREATED"));
