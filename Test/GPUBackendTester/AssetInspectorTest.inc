// The project script keeps both original handles for the whole sequence.
auto assetShot = [&](std::string const& name) {
    runFrames(3);
    int id = ++editRequest;
    auto result = sendCommand(id, agentCommandJson(id, "ui-screenshot", R"({"target":"panel:Inspector"})"));
    auto png = JsonStringField(result, "path");
    if (!std::filesystem::is_regular_file(png)) fail("E_ASSET_SHOT", result);
    std::filesystem::copy_file(png, "test_output/inspect-" + name + ".png", std::filesystem::copy_options::overwrite_existing);
};
auto pickAsset = [&](std::string name) {
    std::string key = "Models/" + name;
    auto clicked = pageEval("(()=>{let e=document.querySelector('.tree-file[data-path=\"" + key +
        "\"]');if(!e)return 'missing';e.click();return 'picked';})()");
    if (clicked.find("picked") == clicked.npos) fail("E_ASSET_ROW", key + clicked);
    pumpUntil([&] {return readText("asset_document") == key;}, 5000, key.c_str());
    runFrames(4);
};
auto paints = [&] {
    SetEnvironmentVariableA("RELOAD_PAINT", nullptr);
    SetEnvironmentVariableA("RELOAD_PAINT_CHECK", "1");
    pumpUntil([&] {return !EnvTextA("RELOAD_PAINT").empty();}, 5000, "paint handles");
    auto values = EnvTextA("RELOAD_PAINT");
    CA_LOG("Inspector readings {} dirty={} revision={} handles={}", readText("asset_document"),
        readInt("asset_dirty"), readInt("asset_revision"), values);
    return values;
};
auto paintCheck = [&](std::string const& expected) {
    auto actual = paints();
    if (actual != expected) fail("E_PAINT_VALUE", actual + " expected " + expected + " " + readText("asset_edit_error"));
};
{
    std::string const originalPaint = R"({"type":"fixture.paint","version":1,"data":{"Active":true,"Blend":2,"Color":[1,0,0,1],"Left":{"Weight":14},"Right":{"Weight":27},"Scale":0.5,"Tags":[null,"tag"],"UV":[2,3]}})";
    std::string const editedPaint = R"({"type":"fixture.paint","version":1,"data":{"Active":false,"Blend":7,"Color":[1,0,0,0.25],"Left":{"Weight":91},"Right":{"Weight":27},"Scale":1,"Tags":[null,"tag"],"UV":[2,3]}})";
    if (catalog.find("fixture.no-menu") != catalog.npos || catalog.find(".notes") == catalog.npos)
        fail("E_NO_MENU", catalog);
    rejectAuthoring(R"({"action":"create","directory":"Models","typeId":"fixture.no-menu","generation":")" +
        generation + R"(","name":"NewNotes"})");
    if (std::filesystem::exists(content / "Models/NewNotes.notes") ||
        std::filesystem::exists(products / "Models/NewNotes.notes") ||
        ctx.pResourceManagingSystem->HasResource("Models/NewNotes.notes"))
        fail("E_NO_MENU", "rejected create left state");
    std::ofstream(content / "Models/Existing.notes") << R"({"type":"fixture.no-menu","version":1,"data":{"Number":33}})";
    for (auto name : {"First","Second"})
        createMenuAsset("fixture.paint", name, ".mat", "P Surface/Paint", originalPaint);
    auto checkPair = [&](std::string key, std::string const& expected) {
        for (auto const& root : {content, products}) {
            std::vector<unsigned char> bytes;
            if (!ReadWholeFileBytes(root / "Models" / key, &bytes) || std::string(bytes.begin(),bytes.end()) != expected)
                fail("E_PAINT_DISK", key + " " + std::string(bytes.begin(),bytes.end()));
        }
    };
    auto dirtyAsset = [&](int expected) {
        if (readInt("asset_dirty") != expected) fail("E_PAINT_DIRTY", readText("asset_document") + " " + readText("asset_edit_error"));
    };
    auto pressAsset = [&](int code) {
        for (int action : {1,0}) {
            cawindow::WindowEvent e{cawindow::InputKind::Key};
            e.key = e.physicalKey = code; e.action = action; sendInput(e); runFrames(2);
        }
    };
    const float top = line + 2*control + section;
    auto cell = [&](int n, float x = 14) { clickRow("Inspector", x, top + (n + .5f)*control); };
    auto edit = [&](int n, char const* text, bool accept = true) { cell(n,116); replaceInput(text,accept); };
    auto commandButton = [&](int n) {
        auto width = ImGui::CalcTextSize("保存").x + style.FramePadding.x*2 + style.ItemSpacing.x;
        clickRow("Inspector", 14 + n*width, line + control/2);
    };
    constexpr char const* a = "First.mat";
    constexpr char const* b = "Second.mat";
    pickAsset(a);
    assetShot("initial");
    paintCheck("14,27,64,True,2,1,0.5,0,0");
    edit(7,"-"); assetShot("invalid");
    edit(7,"123",false); assetShot("draft"); pressAsset(CA_KEY_ESCAPE);
    edit(7,"114",false);
    selectFirstEntity();
    if (readText("asset_document") != "-" || !readInt("scene_dirty")) fail("E_PAINT_ENTITY", "same entity not selected");
    pickAsset(a); pressAsset(CA_KEY_ENTER);
    dirtyAsset(0);
    paintCheck("14,27,64,True,2,1,0.5,0,0");
    edit(7,"49"); dirtyAsset(1);
    paintCheck("49,27,64,True,2,1,0.5,1,0");
    selectFirstEntity(); pickAsset(b); dirtyAsset(0); pickAsset(a); dirtyAsset(1);
    commandButton(1);
    dirtyAsset(0);
    paintCheck("14,27,64,True,2,1,0.5,2,0");
    checkPair(a,originalPaint);
    pickAsset("Bad.mat"); assetShot("readonly");
    if (readText("asset_edit_error").find("Unsupported version") == std::string::npos)
        fail("E_PAINT_OLD", readText("asset_edit_error"));
    pickAsset("Existing.notes"); edit(0,"48"); dirtyAsset(1); assetShot("no-menu");
    commandButton(0); dirtyAsset(0);
    checkPair("Existing.notes", R"({"type":"fixture.no-menu","version":1,"data":{"Number":48}})");
    commandButton(2);
    pickAsset("World.config"); edit(0,"72"); dirtyAsset(1); assetShot("world");
    commandButton(2); clickConfirmation(0);
    checkPair("World.config", R"({"type":"fixture.config","version":1,"data":{"Size":72}})");
    pickAsset("World.config"); dirtyAsset(0);
    paintCheck("14,27,72,True,2,1,0.5,2,0");
    pickAsset(b); edit(8,"88"); dirtyAsset(1);
    edit(7,"13",false); pickAsset(a); pressAsset(CA_KEY_ENTER); dirtyAsset(0);
    paintCheck("14,88,72,True,2,1,0.5,2,1");
    edit(10,"-0.2"); assetShot("range"); dirtyAsset(0);
    edit(10,"1e100"); dirtyAsset(0);
    edit(10,"0.5"); dirtyAsset(0);
    paintCheck("14,88,72,True,2,1,0.5,2,1");
    cell(0);
    cell(1); assetShot("choices");
    clickRow("Inspector", 15, top + control*2 + line*1.5f);
    edit(6,"0.25");
    edit(7,"91");
    cell(9,143);
    assetShot("edited");
    paintCheck("91,88,72,False,7,0.25,1,7,1");
    dirtyAsset(1);
    commandButton(2); assetShot("closing"); clickConfirmation(2);
    dirtyAsset(1);
    checkPair(a,originalPaint); checkPair(b,originalPaint);
    auto const savedUndo = readInt("asset_undo");
    auto const product = products / "Models/First.mat";
    auto lock = CreateFileW(product.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) fail("E_PAINT_LOCK", "could not deny replacement");
    try { commandButton(0); } catch (...) { CloseHandle(lock); throw; }
    CloseHandle(lock);
    auto message = readText("asset_edit_error");
    CA_LOG("Inspector second destination rollback: {}", message);
    if (readInt("asset_undo") != savedUndo || !savedUndo) fail("E_PAINT_UNDO", "rollback moved history");
    if (message.find("已回滚 1") == message.npos) fail("E_PAINT_ROLLBACK", message);
    assetShot("rollback");
    dirtyAsset(1); checkPair(a,originalPaint); checkPair(b,originalPaint);
    paintCheck("91,88,72,False,7,0.25,1,7,1");
    commandButton(0); dirtyAsset(0);
    checkPair(a,editedPaint); checkPair(b,originalPaint);
    commandButton(2); pickAsset(a); dirtyAsset(0); assetShot("reopened");
    paintCheck("91,88,72,False,7,0.25,1,7,1");
    pickAsset(b); dirtyAsset(1); assetShot("other");
    commandButton(2); clickConfirmation(1);
    checkPair(b,originalPaint);
    paintCheck("91,27,72,False,7,0.25,1,7,2");
    selectFirstEntity();
    if (readText("asset_document") != "-" || !readInt("scene_dirty") || readText("scene_selection") != firstEntity)
        fail("E_PAINT_SCENE", readText("scene_selection"));
    CA_LOG("Asset Inspector retained registrations and isolated two dirty documents");
}
