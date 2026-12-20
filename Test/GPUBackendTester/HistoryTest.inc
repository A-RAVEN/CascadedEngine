// Additional rejected candidates are opt-in. The baseline reload and Tracy assertions stay intact.
bool const historyTest = EnvTextA("CASCADED_HISTORY_ACCEPTANCE") == "1";
auto toneRead = [&](char const* kind = "values") {
    SetEnvironmentVariableA("RELOAD_TONE",nullptr);
    SetEnvironmentVariableA("RELOAD_TONE_CHECK",kind);
    pumpUntil([&] {return !EnvTextA("RELOAD_TONE").empty();},5000,"tone handle probe");
    auto values = EnvTextA("RELOAD_TONE");
    CA_LOG("History {} {} undo={} redo={} dirty={} drag={} error={}", readText("asset_document"),values,
        readInt("asset_undo"),readInt("asset_redo"),readInt("asset_dirty"),readText("asset_adjust"),readText("asset_edit_error"));
    return values;
};
auto toneCheck = [&](int version,int left,int right,int undo,int redo,int dirty) {
    auto expected = std::to_string(version)+","+std::to_string(left)+","+std::to_string(right)+
        (version >= 4 ? ",120,0,1" : ",100,0,1");
    auto values = toneRead();
    if (values != expected || readInt("asset_undo") != undo || readInt("asset_redo") != redo ||
        readInt("asset_dirty") != dirty) fail("E_HISTORY",values + " expected " + expected +
            " stacks " + std::to_string(undo) + "/" + std::to_string(redo) + " dirty " + std::to_string(dirty));
};
const auto toneJson = [](int n) {
    return R"({"type":"fixture.tone","version":1,"data":{"Gain":)" + std::to_string(n) + R"(,"Tint":[0,1,0,1]}})";
};
int savedGain = 25;
auto tonesOnDisk = [&] {
    for (auto const& root : {content,products}) for (auto key : {"A.tune","B.tune"}) {
        std::vector<unsigned char> data;
        if (!ReadWholeFileBytes(root / "Models" / key,&data) ||
            std::string(data.begin(),data.end()) != toneJson(*key == 'A' ? savedGain : 25))
            fail("E_HISTORY_DISK", (root / key).string());
    }
};
auto toneButton = [&](int column,int row = 1) {
    auto width = ImGui::CalcTextSize("撤销").x + 2 * style.FramePadding.x + style.ItemSpacing.x;
    clickRow("Inspector",14+column*width,line + (row+.5f)*control);
};
auto undoTone = [&]{toneButton(0);};
auto redoTone = [&]{toneButton(1);};
const float gainRow = line+2*control+section+control/2;
auto editTone = [&](int n, bool accept = true) {
    clickRow("Inspector",105,gainRow+control); replaceInput(std::to_string(n).c_str(),accept);
};
auto sliderPointer = [&](float x,int action) {
    auto panel = panelOrigin("Inspector");
    auto origin = ImGui::GetMainViewport()->Pos;
    frameHost.syntheticMouse = true;
    frameHost.mouseX = panel.x + x; frameHost.mouseY = panel.y + gainRow;
    cawindow::WindowEvent e{action < 0 ? cawindow::InputKind::Move : cawindow::InputKind::Button};
    e.x = frameHost.mouseX-origin.x; e.y = frameHost.mouseY-origin.y;
    if (action >= 0) { e.action = action; frameHost.mouseDown = action != 0; }
    sendInput(e); runFrames(3);
    if (action == 0) frameHost.syntheticMouse = false;
};
auto startGain = [&] {
    frameHost.mouseDown = false;
    sliderPointer(55,-1); sliderPointer(55,1);
    if (readText("asset_adjust") != "Gain") fail("E_HISTORY_DRAG",readText("asset_adjust"));
};
auto historyStart = [&] {
    std::ofstream(content / "Models/Unlisted.cold") << R"({"type":"fixture.cold","version":1,"data":{"Width":2}})";
    for (auto name : {"A","B"}) createMenuAsset("fixture.tone",name,".tune","T Mix/Tone",toneJson(25));
    pickAsset("Unlisted.cold");
    if (ctx.pResourceManagingSystem->HasResource("Models/Unlisted.cold")) fail("E_HISTORY_COLD","selected file registered");
    pickAsset("A.tune"); assetShot("history-start");
    toneCheck(1,25,25,0,0,0);
    clickRow("Inspector",11,gainRow + 2*control);
    assetShot("history-color");
    clickRow("Inspector",14,line/2); runFrames(3);
    auto number = [&] { auto result = toneRead(); return std::stoi(result.substr(result.find(',')+1)); };
    startGain(); int first = number();
    sliderPointer(83,-1); int mid = number();
    sliderPointer(102,-1); int last = number();
    if (first == 25 || first == mid || mid == last || last <= 32 || last == 44 || last >= 70 || readInt("asset_undo"))
        fail("E_HISTORY_PREVIEW","expected three distinct slider previews");
    tonesOnDisk();
    sliderPointer(102,0);
    toneCheck(1,last,25,1,0,1); toneButton(0,0); savedGain = last;
    toneCheck(1,last,25,1,0,0); tonesOnDisk();
    pickAsset("B.tune"); editTone(40); undoTone(); toneCheck(1,last,25,0,1,0);
    selectFirstEntity(); pickAsset("A.tune");
    undoTone(); toneCheck(1,25,25,0,1,1); redoTone(); toneCheck(1,last,25,1,0,0);
    undoTone(); editTone(32); redoTone(); toneCheck(1,32,25,1,0,1);
    editTone(last); toneCheck(1,last,25,2,0,0);
    editTone(44); toneButton(1,0); toneCheck(1,last,25,4,0,0);
    undoTone(); toneCheck(1,44,25,3,1,1);
    editTone(44); editTone(125); toneCheck(1,44,25,3,1,1);
    pickAsset("A.tune");
    startGain(); sliderPointer(97,-1);
    cawindow::WindowEvent key{cawindow::InputKind::Key};
    key.key=key.physicalKey=CA_KEY_ESCAPE; key.action=1; sendInput(key); key.action=0; sendInput(key);
    runFrames(3); sliderPointer(98,-1); sliderPointer(98,0);
    toneCheck(1,44,25,3,1,1);
    startGain(); sliderPointer(68,-1); pickAsset("B.tune"); sliderPointer(68,0);
    toneCheck(1,44,25,0,1,0); redoTone(); toneCheck(1,44,40,1,0,1);
    // A pending save started on B may never complete on A.
    auto pressSave = [&](int action) {
        auto panel = panelOrigin("Inspector");
        auto origin = ImGui::GetMainViewport()->Pos;
        frameHost.syntheticMouse = true;
        frameHost.mouseX = panel.x + 14; frameHost.mouseY = panel.y + line + control/2;
        cawindow::WindowEvent e{action < 0 ? cawindow::InputKind::Move : cawindow::InputKind::Button};
        e.x = frameHost.mouseX-origin.x; e.y = frameHost.mouseY-origin.y;
        e.action = action == 1; frameHost.mouseDown = e.action != 0;
        sendInput(e); runFrames(2);
        if (action == 0) frameHost.syntheticMouse = false;
    };
    pressSave(-1); pressSave(1);
    if (!ImGui::IsAnyItemActive() || !ImGui::IsMouseDown(0) || readText("asset_document") != "Models/B.tune")
        fail("E_HISTORY_SAVE_PRESS","save never became active on B");
    pickAsset("A.tune"); pressSave(0);
    toneCheck(1,44,40,3,1,1); tonesOnDisk();
    CA_LOG("History stale save released on another asset rejected");
    pickAsset("B.tune"); undoTone(); pickAsset("A.tune"); toneCheck(1,44,25,3,1,1);
    tonesOnDisk(); assetShot("history-branch"); selectFirstEntity();
};
auto tonePlay = [&] {
    pickAsset("A.tune"); assetShot("history-play");
    undoTone(); redoTone(); toneButton(1,0); editTone(51);
    if (!readInt("scene_play")) fail("E_HISTORY_PLAY","editor left play");
    toneCheck(1,44,25,3,1,1); tonesOnDisk();
};
auto toneActive = [&](int version) {
    pickAsset("A.tune");
    toneCheck(version,44,25,3,1,1);
    undoTone(); toneCheck(version,savedGain,25,2,2,0);
    redoTone(); toneCheck(version,44,25,3,1,1);
    tonesOnDisk(); selectFirstEntity();
};
if (historyTest) historyStart();
