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
auto createMenuAsset = [&](std::string id, std::string name, std::string suffix, std::string category, std::string expected) {
	auto evalReady = [&](std::string expression, char const* step) {
		pumpUntil([&] {
			auto result = pageEval("(()=>{" + expression + "})() ? 'author-ready' : 'author-wait'");
			return result.find("author-ready") != result.npos;
		}, 8000, step);
	};
	evalReady(R"(let s=document.querySelector('details[data-path="Models"] summary');if(!s)return false;
		s.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,clientX:28,clientY:42}));return true;)",
		"directory context menu");
	evalReady("let b=document.querySelector('#asset-create:not([hidden]) button[data-type-id=\"" + id +
		"\"]');if(!b)return false;b.click();return true;", "pick asset type");
	evalReady("let f=document.querySelector('#asset-create');let i=f.querySelector('input');if(!i)return false;i.value='" +
		name + "';f.requestSubmit();return true;", "name asset");
	std::string path = "Models/" + name + suffix;
	evalReady("let r=document.querySelectorAll('.tree-file[data-path=\"" + path +
		"\"]');if(r.length!==1 || r[0].dataset.selected!=='1' || !r[0].textContent.includes('" + category +
		"') || document.querySelector('#asset-details').dataset.path!=='" + path +
		"' || !document.querySelector('#asset-details').textContent.includes('" + category +
		"') || !r[0].querySelector('.file-kind').getClientRects().length)return false;r[0].scrollIntoView({block:'center'});return true;",
		"created asset selected and classified");
	std::vector<unsigned char> src, dst;
	if (!ReadWholeFileBytes(content / path, &src) || !ReadWholeFileBytes(products / path, &dst) || src != dst ||
		std::string(src.begin(), src.end()) != expected || !ctx.pResourceManagingSystem->GetResource(path.c_str()))
		fail("E_AUTHORING_DEFAULT", path + ": " + std::string(src.begin(), src.end()));
	CA_LOG("Created and selected {}: {} {}", path, category, expected);
	runFrames(6);
	int shot = ++editRequest;
	auto result = sendCommand(shot, agentCommandJson(shot, "ui-screenshot", R"({"target":"panel:资产浏览器"})"));
	auto png = JsonStringField(result, "path");
	if (!std::filesystem::is_regular_file(png)) fail("E_AUTHORING_SHOT", result);
	std::filesystem::copy_file(png, "test_output/asset-" + name + ".png", std::filesystem::copy_options::overwrite_existing);
};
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
