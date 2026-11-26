# Tasks: unified-content-resource-model

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug，构建先于跑测试。编辑器类 MUST 截图视觉验收（CapturePreviewAsync 不前置，AGENTS §2）。临时文件 %TEMP% 用完即清，证据只进 change evidence/。
> 大工程分阶段；实现类子 agent，构建/测试/视觉主循环。**不迁 UserScript（引擎探针）**。

## 1. 引擎/游戏拆分（引擎保留+游戏新增）
- [ ] 1.1 引擎定义 public `IGameScript`(OnEngineReady/OnStart/OnUpdate(double))；新建 `Scripting/Game/Cascaded.Game.csproj`(GameScripts,net8.0,ProjectReference 引擎,`<Compile Include="..\..\CAResources\**\*.cs">`)；示例 `CAResources/Game/GameEntry.cs`；build.py 编两工程+bin 拷贝加 GameScripts.dll。验收：构建过；GameScripts.dll 含 GameEntry 不含 UserScript/Host；引擎 dll 含 UserScript 不含 GameEntry（反射 GetTypes 断言，evidence/1.1-*.txt）。
- [ ] 1.2 引擎 Boot+绑定后绝对 exe 目录 `Assembly.LoadFrom(GameScripts.dll)` 反射调 IGameScript；缺 dll 显式失败（错误码+日志点名）。验收：构建过；TestScriptHost/TestCSharpWindow/TestCSharpTriangle/TestCSharpScene 仍过；游戏侧 public log 可核；缺 dll 红态（evidence/1.2-*.txt）。

## 2. 统一内容根 + 脚本资源
- [ ] 2.1 内容根 CAResources 混放（示例 GameEntry.cs 在功能文件夹）；shader/源导入器源根已是 CAResources（不改，核实读数）。验收：构建过；混放被游戏编译认出（GameScripts 含 GameEntry）。
- [ ] 2.2 脚本导入器（ResourceImporterBase）Produce GameScripts.dll→管线注册；HasResource("GameScripts.dll") 真。验收：构建过；HasResource 真；不写「注册表 kind」（evidence/2.2-*.txt）。

## 3. 浏览器源文件夹树
- [ ] 3.1 枚举根改 CAResources；提供者 path 相对 CAResources；未知扩展名落 file；产物按 kind 隐藏（shader-library/script/texture/mesh）。验收：构建过；list-assets 源条目+Notes.txt(file)、无产物条目（evidence/3.1-*.txt）。
- [ ] 3.2 前端 assets.ts 派生可展开文件夹树（目录节点+源叶子），产物不渲染。验收：tsc+vite 过。
- [ ] 3.3 重写三用例夹具/断言（改前改后对照）：TestEditorAssetBrowser（源夹具+Notes.txt file）、TestSourceImporters（源条目取代 .tex/.mesh）、TestCodeSourceDisplay（path 相对 CAResources、GameScripts.dll）。验收：三用例独立过；全量 22 零差异。

## 4. 测试/视觉/回归
- [ ] 4.1 tester 独立用例：混放认出+游戏钩子+HasResource+树源条目+产物隐藏+未知 file；红态（缺游戏 dll/空根）。验收：独立过；红态各能红（evidence/4.1-*.txt）。
- [ ] 4.2 截图视觉（主循环）：文件夹树展开混放源文件+未知 file、无产物，read_image 核对。验收：evidence/4.2-截图.png+核对记录。
- [ ] 4.3 回归（主循环）：22 零差异+三用例过+CoreTests 26+绑定基线（Tools/CodeGen/check_binding_baseline.py --baseline <锚> --product-dir ...）0/0/0+--list/docs 同步。验收：零差异+全过。
- [ ] 4.4 编译验证（最后，主循环）：build 成功+复跑一致。验收：BUILD SUCCESSFUL（evidence/4.4-构建.txt）。

## 修订记录（对抗验证首轮，五面约 50 条 blocking，主循环复核归并修订）
1. **不迁 UserScript**（存在-001/002、一致-013、影响-001/002/003、验收-013、溯源-001/002）：UserScript 是引擎探针（static、30 处静态引用、internal 糖层），迁去游戏必断。改：引擎原样保留，游戏=新增内容根用户代码（GameEntry），IGameScript 真实钩子 OnEngineReady/OnStart/OnUpdate。
2. **注册无 kind**（存在-005、验收-004）：注册表无 kind 参、C# 门面无 RegisterResource。改：脚本导入器 Produce→管线注册，HasResource(dll) 真；kind 只显示层。
3. **未知扩展名不丢**（溯源-011/012、一致-001）：白名单静默丢 .hdr/.fbx/.txt 违 kind=file。改：未知落 file 保留；产物按 kind 隐藏非白名单。
4. **build/加载/缺失**（存在-003、影响-007/016/017/018、溯源-003/008/013）：单工程+bin 白名单+LoadFrom 裸名+缺 dll 静默。改：两工程+bin 加 dll+绝对 exe 路径+缺 dll 显式失败+TFM net8.0。
5. **MODIFIED 面扩**（一致-004/005/009/010、影响-011/012/013/014）：路径基准/隐藏产物与 editor-code-source-display/source-importers/editor-asset-browser 冲突。改：MODIFIED 三能力+重写三用例夹具（改前改后对照）；枚举根改 CAResources。
6. **空改动删**（存在-004、一致-016、影响-008、溯源-006）：源导入器默认根已是 CAResources，删「改源根」空声称。