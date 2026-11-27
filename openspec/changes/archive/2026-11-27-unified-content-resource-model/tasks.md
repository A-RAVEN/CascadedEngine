# Tasks: unified-content-resource-model

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug，构建先于跑测试。编辑器类 MUST 截图视觉验收（CapturePreviewAsync 不前置，AGENTS §2）。临时文件 %TEMP% 用完即清，证据只进 change evidence/。
> 大工程分阶段；实现类子 agent，构建/测试/视觉主循环。**不迁 UserScript（引擎探针）**。

## 1. 引擎/游戏拆分（引擎保留+游戏新增）
- [x] 1.1 引擎定义 public `IGameScript`(OnEngineReady/OnStart/OnUpdate(double))；新建 `Scripting/Game/Cascaded.Game.csproj`(GameScripts,net8.0,ProjectReference 引擎,`<Compile Include="..\..\CAResources\**\*.cs">`)；示例 `CAResources/Game/GameEntry.cs`；build.py 编两工程+bin 拷贝加 GameScripts.dll。验收：构建过；GameScripts.dll 含 GameEntry 不含 UserScript/Host；引擎 dll 含 UserScript 不含 GameEntry（反射 GetTypes 断言，evidence/1.1-*.txt）。
- [x] 1.2 引擎 Boot+绑定后绝对 exe 目录、经引擎所在 ALC 的 `LoadFromAssemblyPath(GameScripts.dll)` 反射调 IGameScript（机制纠正见文末修订记录，与 csharp-host spec 一致）；缺 dll 显式失败（错误码+日志点名）。验收：构建过；TestScriptHost/TestCSharpWindow/TestCSharpTriangle/TestCSharpScene 仍过；游戏侧 public log 可核；缺 dll 红态（evidence/1.2-*.txt）。

## 2. 统一内容根 + 脚本资源
- [x] 2.1 内容根 CAResources 混放（示例 GameEntry.cs 在功能文件夹）；shader/源导入器源根已是 CAResources（不改，核实读数）。验收：构建过；混放被游戏编译认出（GameScripts 含 GameEntry）。
- [x] 2.2 脚本导入器（ResourceImporterBase）Produce GameScripts.dll→管线注册；HasResource("GameScripts.dll") 真。验收：构建过；HasResource 真；不写「注册表 kind」（evidence/2.2-*.txt）。

## 3. 浏览器源文件夹树
- [x] 3.1 枚举根改 CAResources；提供者 path 相对 CAResources；未知扩展名落 file；产物按 kind 隐藏（shader-library/script/texture/mesh）。验收：构建过；list-assets 源条目+Notes.txt(file)、无产物条目（evidence/3.1-*.txt）。
- [x] 3.2 前端 assets.ts 派生可展开文件夹树（目录节点+源叶子），产物不渲染。验收：tsc+vite 过。
- [x] 3.3 重写三用例夹具/断言（改前改后对照）：TestEditorAssetBrowser（源夹具+Notes.txt file）、TestSourceImporters（源条目取代 .tex/.mesh）、TestCodeSourceDisplay（path 相对 CAResources、GameScripts.dll）。验收：三用例独立过；全量 22 零差异。

## 4. 测试/视觉/回归
- [x] 4.1 tester 独立用例：混放认出+游戏钩子+HasResource+树源条目+产物隐藏+未知 file；红态（缺游戏 dll/空根）。验收：独立过；红态各能红（evidence/4.1-*.txt）。
- [x] 4.2 截图视觉（主循环）：文件夹树展开混放源文件+未知 file、无产物，read_image 核对。验收：evidence/4.2-截图.png+核对记录。
- [x] 4.3 回归（主循环）：22 零差异+三用例过+CoreTests 26+绑定基线（Tools/CodeGen/check_binding_baseline.py --baseline <锚> --product-dir ...）0/0/0+--list/docs 同步。验收：零差异+全过。
- [x] 4.4 编译验证（最后，主循环）：build 成功+复跑一致。验收：BUILD SUCCESSFUL（evidence/4.4-构建.txt）。

## 修订记录（对抗验证首轮，五面约 50 条 blocking，主循环复核归并修订）
1. **不迁 UserScript**（存在-001/002、一致-013、影响-001/002/003、验收-013、溯源-001/002）：UserScript 是引擎探针（static、30 处静态引用、internal 糖层），迁去游戏必断。改：引擎原样保留，游戏=新增内容根用户代码（GameEntry），IGameScript 真实钩子 OnEngineReady/OnStart/OnUpdate。
2. **注册无 kind**（存在-005、验收-004）：注册表无 kind 参、C# 门面无 RegisterResource。改：脚本导入器 Produce→管线注册，HasResource(dll) 真；kind 只显示层。
3. **未知扩展名不丢**（溯源-011/012、一致-001）：白名单静默丢 .hdr/.fbx/.txt 违 kind=file。改：未知落 file 保留；产物按 kind 隐藏非白名单。
4. **build/加载/缺失**（存在-003、影响-007/016/017/018、溯源-003/008/013）：单工程+bin 白名单+LoadFrom 裸名+缺 dll 静默。改：两工程+bin 加 dll+绝对 exe 路径+缺 dll 显式失败+TFM net8.0。
5. **MODIFIED 面扩**（一致-004/005/009/010、影响-011/012/013/014）：路径基准/隐藏产物与 editor-code-source-display/source-importers/editor-asset-browser 冲突。改：MODIFIED 三能力+重写三用例夹具（改前改后对照）；枚举根改 CAResources。
6. **空改动删**（存在-004、一致-016、影响-008、溯源-006）：源导入器默认根已是 CAResources，删「改源根」空声称。

## 修订记录（实现轮 · 3.3 重写三用例夹具/断言 · AGENTS §7 改前改后对照）

> 依据：design D5/D6（枚举根 CAResources、path 单一基准、产物按 kind 隐藏）+ 本 change `specs/editor-asset-browser`（MODIFIED）+ 本 change `specs/editor-code-source-display`（MODIFIED）+ tasks 3.3。**判据只加严、不放松**：新增「产物一条不出现」「path 无根前缀」「引擎 .cs 不出现」「显示资源点名 GameScripts.dll」四条，删除的只有被新模型推翻的旧期望（列在每条的「删去」里）。

### 3.3-a `TestEditorAssetBrowser`（`Test/GPUBackendTester/Main.cpp`）
- **改前（夹具）**：临时**资源根** `%TEMP%/CascadedAssetBrowser_<backend>` 预置 `Assets/Registered.tex`（texture）、`ShaderLibraries/Browser.shLib`（shader-library）、`Docs/Notes.txt`（file）；引擎根 = 该临时根；`CASCADED_EDITOR_SOURCE_DISPLAY=off`、`CASCADED_EDITOR_PROJECT_ROOT` 未设。
- **改后（夹具）**：临时**工程根** `<temp>/project`，内容根 `project/CAResources` 预置 `Docs/Notes.txt`(file)、`Game/Extra.cs`、`Game/GameEntry.cs`（csharp-source）、`Images/Foo.png`(file)、`Shaders/Foo.slang`（shader-source）五个源文件叶子 + 产物 `Build/GameScripts.dll`、`Build/Probe.shLib`、`Build/Probe.tex`；空的资源根 `project/CAAssets` 只作门面判据；`CASCADED_EDITOR_PROJECT_ROOT=<temp>/project`。
- **改前（断言）**：① 三条预置**产物条目**逐条 `path/kind` 一致（`.tex`→texture、`.shLib`→shader-library、`.txt`→file）；② 向资源根新增 `Added/Extra.mesh` ⇒ 条目数 +1、kind=mesh、`assets-changed(added=1,removed=0)`；③ 空资源根 ⇒ `ok=true` + `assets:[]`；④ 四种根不可用各 `E_ASSET_ROOT`（不变）；⑤ `cmdCalls=1`（不变）。
- **改后（断言）**：① 五条**源文件叶子**逐条 `path`（相对内容根）/`kind` 一致 + **三个产物一条都不出现**（`E_ASSETBROWSER_PRODUCT`）+ 条目 path 不得带 `CAResources/`、`CAAssets/` 前缀（`E_ASSETBROWSER_BASE`）；② 向**内容根**新增 `Shaders/Bar.slang` ⇒ 条目数 +1、kind=shader-source、`assets-changed(added=1,removed=0)`；③ **内容根**为空目录（工程根换到 `<temp>/empty-project`）⇒ `ok=true` + `assets:[]`；④ 不变；⑤ 不变。
- **删去**：旧 ① 的三条产物条目期望（新模型下产物按 kind 隐藏，与生效规范的重写一致）；**新增**产物隐藏、path 基准两条判据。

### 3.3-b `TestSourceImporters` ② 段（`Test/GPUBackendTester/Main.cpp`）
- **改前（夹具）**：`workspace/source` 放 `.png`/`.obj` 源、`workspace/root` 当临时**资源根**收 `.tex`/`.mesh` 产物；② 段 `CASCADED_EDITOR_SOURCE_DISPLAY=off`，断言 list-assets 有 **6 条 `.tex`（kind=texture）+ 1 条 `.mesh`（kind=mesh）**。
- **改后（夹具）**：源目录搬进**临时工程根的内容根** `workspace/project/CAResources`（同一批 `.png`/`.obj`），产物根仍是 `workspace/root`；② 段额外在内容根里预置 `Images/A/Probe.tex`、`Models/Probe.mesh` 两个产物，`CASCADED_EDITOR_PROJECT_ROOT=workspace/project`。
- **改后（断言）**：list-assets 有 **6 条 `.png` + 1 条 `.obj` 源条目**（`path` 相对内容根、`kind=file`，逐条写死）+ 条目数写死 = 7 + **内容根里的 `.tex`/`.mesh` 产物一条不出现**（`E_SRCIMPORT_EDITOR_PRODUCT`）；`CASCADED_EDITOR_SOURCE_DISPLAY=off` 保持（数据型断言不依赖源显示）。
- **删去**：旧的 7 条产物条目断言（产物不再进树）；**新增**源条目逐条 + 产物隐藏判据。①/③/④/⑤/⑥ 段（落盘字节、重导入、重建、红态、真实 CAAssets 不变）**一行未改**。

### 3.3-c `TestCodeSourceDisplay`（`Test/GPUBackendTester/Main.cpp`）
- **改前（夹具）**：临时工程根下 `CAResources/Shaders/{Alpha,Beta,Shared}.slang`、`Scripting/Managed/{Host,Tool}.cs` + 两个 `obj` 干扰；资源根 `CAAssets` 放 `VulkanShaderLibrary.shLib`/`D3D12ShaderLibrary.shLib`/探针 `ShaderLibraries/Browser.shLib`。
- **改后（夹具）**：内容根 `CAResources/Game/{GameEntry,Tool}.cs`（含 `Game/obj/Debug/Generated.cs` 干扰）+ `Shaders/{Alpha,Beta,Shared}.slang` + `Build/GameScripts.dll` 产物；资源根仍放两个 shLib + 探针 shLib（都是产物、不进树）。
- **改前（断言）**：① **8 条** = 3 shader-source + 1 shader-source-missing + 2 csharp-source + 1 source-omitted + **1 条探针 shLib（落默认仍显）**；源条目 path **相对工程根**（`CAResources/Shaders/Alpha.slang`、`Scripting/Managed/Host.cs`）；两个钉死 shLib 不出现；obj 不出现。② off → 三个 shLib 落默认仍显、**源条目 0 条**；翻回 on → 8 条。③ 工程根没有 `Scripting/` → `E_ASSET_ROOT` 点名 C# 源根。
- **改后（断言）**：① **7 条** = 3 shader-source + 1 shader-source-missing + 2 csharp-source + 1 source-omitted；源条目 path **相对内容根**（`Shaders/Alpha.slang`、`Game/GameEntry.cs`）；内容根里的 `Build/GameScripts.dll` 与资源根的三个 shLib **全部按 kind 隐藏**；obj 与 `Scripting/`（引擎 .cs）不出现；条目 path 不得带 `CAResources/`、`CAAssets/` 前缀；**编辑器启动读数里注册的显示资源必须是 `(csharp-script, GameScripts.dll)`，且不得再出现 `Scripting.Managed.dll)`**（`E_CODESRC_REGISTER`）。② off → **5 条内容根源叶子**（提供者独有产出 `shader-source-missing`/`source-omitted` 各 0 条），翻回 on → 7 条。③ 工程根下没有**内容根 `CAResources`** → `E_ASSET_ROOT` 点名内容根。
- **删去**：旧的「探针 shLib 落默认仍显」「off 时源条目 0 条」（新模型下产物恒隐藏、内容根源文件叶子恒显示，旧期望与新规范互斥）；**新增**显示资源点名 GameScripts.dll、产物隐藏、path 无根前缀三条判据。抓窗段（`CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE`）保留，仅把「8 条」改成「7 条」并把刷新探针从 `.res` 换成内容根里的 `.slang`（数据型增删在新枚举根下不再产生变化）。

### 4.1 说明（新用例 `TestUnifiedContentModel`）
- 「缺游戏 dll」红态在**进程内构造不出来**：`Host.Boot` 阶段就按错误码 6 失败、CSharpHost 以退出码 3 结束，任何用例都跑不到。该红态由主循环移走 `bin\GameScripts.dll` 后启动用例构造（命令与期望退出码见 4.1 注释与主循环报告）；`TestUnifiedContentModel` 自身负责「空内容根」红态（进程内可构造）。

## 修订记录（实现轮 · csharp-host 加载机制纠正 · AGENTS §7 改前改后对照）

> 依据：apply 实测（子 agent 请求 4 + 主循环只读诊断）。hostfxr 把引擎程序集放进**组件 ALC** 而非 Default；普通 `Assembly.LoadFrom(GameScripts.dll)` 在默认 ALC 解析出**第二份** Scripting.Managed，致 `typeof(IGameScript).IsAssignableFrom(GameEntry)` 假——七用例同因 Boot 错误码 6 / 退出码 3。诊断事实：GameScripts.dll（4608 字节）确含 GameEntry/CascadedGame/IGameScript 类型；引擎与游戏名义身份均 `Version=1.0.0.0, PublicKeyToken=null`；扫描走 `implementations.Count==0` 分支（GetTypes 成功、无 ReflectionTypeLoadException）。**判据只加严、不放松**：意图（绝对 exe 目录路径 + 与引擎同上下文保证 cast + 缺 dll 显式失败）保留，并新增「IGameScript 身份一致」点名。

- **改前**（`specs/csharp-host/spec.md` 引擎/游戏拆分句）：「引擎 Boot+绑定后 MUST 以绝对 exe 目录路径 `Assembly.LoadFrom(GameScripts.dll)`（默认 ALC）反射加载游戏程序集（新增，编 CAResources 用户 .cs）并调 `IGameScript`（OnEngineReady/OnStart/OnUpdate）」。
- **改后**（同句）：「引擎 Boot+绑定后 MUST 以绝对 exe 目录路径、经引擎程序集所在的同一 AssemblyLoadContext 的 `LoadFromAssemblyPath` 加载 GameScripts.dll（实测 hostfxr 把引擎放进组件 ALC 而非 Default，普通 `Assembly.LoadFrom` 会解析出第二份引擎程序集致 `IGameScript` 身份不一致、cast 失败），反射认出游戏程序集（新增，编 CAResources 用户 .cs）里的 `IGameScript` 实现并调钩子（OnEngineReady/OnStart/OnUpdate）」。
- 实现侧（子 agent 落盘 `Scripting/Managed/GameAssembly.cs`）：`AssemblyLoadContext.GetLoadContext(typeof(GameAssembly).Assembly)` 取引擎所在 ALC，再 `engineContext.LoadFromAssemblyPath(绝对 exe 目录路径)`；加载成功行打「ALC <名字>，与引擎同上下文」，失败报错点名「哪个类型实现了来自另一份程序集的同名 IGameScript（含 Assembly.Location）」+「引擎 IGameScript 的 Location/ALC」。tasks 1.2 描述里的「Assembly.LoadFrom」字样以本条与 spec 为准（机制纠正，验收意图不变）。
