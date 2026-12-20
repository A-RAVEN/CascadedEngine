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
