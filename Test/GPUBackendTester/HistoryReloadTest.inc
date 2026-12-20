// Extra candidates run after the original check, which itself exercises explicit bulk writes.
std::string compatible = historySource;
auto failUpgrade = [&](std::string const& declaration, std::string const& stage, std::string const& path) {
    std::ofstream(source,std::ios::binary) << declaration;
    waitStatus(stage.c_str());
    auto status = readText("script_compile_status");
    CA_LOG("History refusal {}",status);
    if (status.find(path) == status.npos || EnvTextA("RELOAD_ACTIVE") != "12" ||
        ctx.pResourceManagingSystem->HasResource("Models/Unlisted.cold"))
        fail("E_HISTORY_REJECT",status);
    auto snapshot = authoring(R"({"action":"catalog"})");
    if (JsonStringField(snapshot,"generation") != currentGeneration || snapshot.find("Mix/Revised") == snapshot.npos)
        fail("E_HISTORY_MENU",snapshot);
    tonesOnDisk();
};
pickAsset("B.tune");
toneCheck(12,44,25,0,1,0);
editTone(99); editTone(45); toneCheck(12,44,45,2,0,1);
pickAsset("A.tune");
auto reduced = compatible;
reduced.replace(reduced.find("Range(0,120)"),12,"Range(0,70)");
failUpgrade(reduced,"undo[","B.tune");
toneCheck(12,44,45,3,1,1);
pickAsset("B.tune");
undoTone(); toneCheck(12,44,99,1,1,1);
undoTone(); toneCheck(12,44,25,0,2,0);
failUpgrade(reduced + "\n// redo only\n","redo[","B.tune");
redoTone(); toneCheck(12,44,99,1,1,1);
undoTone(); editTone(52); toneCheck(12,44,52,1,0,1);
std::string cold = compatible;
cold.insert(cold.find("fixture.cold\", Extension") + std::string("fixture.cold\"").size(), ", Version = 2");
failUpgrade(cold,"未登记的文档","Unlisted.cold");
toneCheck(12,44,52,1,0,1);
if (toneRead("gc") != "18,1") fail("E_HISTORY_GC",EnvTextA("RELOAD_TONE"));
CA_LOG("History rejected undo, redo and unregistered snapshots; 18,1 contexts");
selectFirstEntity();
if (toneRead("mutate") != "12,53,52,120,0,1") fail("E_HISTORY_LIVE", "could not set up conflict");
failUpgrade(compatible + "\n// live conflict\n","编辑预览已由其他使用者修改","A.tune");
toneCheck(12,53,52,0,0,0);
if (toneRead("restore") != "12,44,52,120,0,1" || toneRead("gc") != "19,1")
    fail("E_HISTORY_LIVE","original handle lost or rejected context retained");
pickAsset("A.tune"); toneCheck(12,44,52,3,1,1); selectFirstEntity();
CA_LOG("History live divergence protected 53 and restored 44; 19,1 contexts");
