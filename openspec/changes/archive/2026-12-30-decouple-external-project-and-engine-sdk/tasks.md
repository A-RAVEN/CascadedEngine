## 0. 红态基线记录

- [x] 0.1 [US1][US2][US3] 记录改动前红态基线：验证 `sdk/msbuild/Cascaded.Game.props`、`Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py` 缺失，且在仓库外 `%TEMP%` 复制运行 `CascadedEditor.exe`（剥离 `CASCADED_*`）触发 `CascadedTemp` 找不到仓库根 / 缺少外部工程支持。

## 1. MSBuild Engine SDK 与只读 SDK 组装

- [x] 1.1 [US1] 新增 `sdk/msbuild/Cascaded.Game.props` 与 `sdk/msbuild/Cascaded.Game.targets`：统一配置 `net8.0` / `GameScripts` / `GameContentRoot` / `.cascaded/build/` 默认输出（仅 `Condition="'$(OutputPath)' == ''"`，不设 `BaseOutputPath` 以兼容 `--artifacts-path`）、引用 `Scripting.Managed.dll` 与 `<Analyzer Include="...Cascaded.AssetGenerator.dll" />`、按 `<CascadedPackages>` 自动附加托管与原生 DLL（含 `Jolt -> Math3D` 传递依赖展开）并对缺失 SDK 或未知包名报清晰 MSBuild 错误。
- [x] 1.2 [US1] 新增 `Tools/stage_engine_sdk.py`：按需冷构建 `Cascaded.AssetGenerator.csproj` 与 4 个可选包（`Math3D`/`Jolt`/`Audio`/`RuntimeUI`，托管传 `-p:GameHostAssembly=<buildDir>/bin/Scripting.Managed.dll`、原生复用或按需编），组装完整自包含、可任意搬移的只读 Engine SDK 目录（`sdk-manifest.json`、`bin/` 含 `EditorShaders.shader-manifests/` 与 `PresentationShaders.shader-manifests/`、`tools/` 含 `generate_shader_parameters.py` 与 `CodeGen/*.py`、`sdk/managed/`、`sdk/packages/{Math3D,Jolt,Audio,RuntimeUI}/`、`sdk/msbuild/`、`templates/{empty,2d,3d}/`），校验零缺失、零仓库符号链接依赖。

## 2. 外部工程契约与工具链路径解耦

- [x] 2.1 [US2] 升级 `Editor/Main.cpp` 与 `CefWebView/private/CefHost.cpp`：`EditorProject.json` 改用严格顶层 JSON 解析（支持 v2 `schemaVersion`/`name`/`engineVersion`/`packages` 并 100% 兼容 v1；非法 JSON 一律报错；`defaultScene` 全版本禁越界；`gameAssembly` 仅 v2+ 禁越界、v1 兼容 `../../out/samples/...`），优先从 `exeDir` / SDK 目录定位 `EditorConfigs/` 与 `CASCADED_ENGINE_SDK` 并导出环境变量；独立 SDK 无 `CASCADED_TMP_DIR` 时自动重定向至 `%LOCALAPPDATA%\CascadedEngine\tmp`（短路径防 Windows `MAX_PATH`）；存在 `Cascaded.Game.csproj` 但缺 `gameAssembly` 时设置 `CASCADED_GAME_ASSEMBLY_OPTIONAL=1`；`CefHost.cpp` 将默认缓存/日志迁至 `CASCADED_CEF_CACHE_DIR` / `CascadedTemp::Root()/cef-cache` 保障只读 SDK 零写入。
- [x] 2.2 [US2] 解耦 `Scripting/Managed/{Host,GameAssembly,GameScriptVersion}.cs` 与 `Scripting/Managed/Editor/{GameScriptCompiler,EditorService}.cs`：`Host.Boot()` 在 `CASCADED_GAME_ASSEMBLY_OPTIONAL=1` 时跳过启动期 `GameAssembly.Load()`（绝不误载 `exeDir/GameScripts.dll`）；`GameAssembly.Reload()` / `ReloadCore()` 补齐 `previous == null` 冷激活路径；`GameScriptVersion.cs` `GameContext.Load()` 补齐同目录 `<name>.dll` 回退；`GameScriptCompiler` 优先经 `CASCADED_ENGINE_SDK` / SDK `tools/` 定位 `build_project_shaders.py` 与 `ShaderLibraryCompiler.exe` 并显式透传 `-p:CascadedEngineSdk=...`，未预编外部工程自动触发首次编译并冷激活。
- [x] 2.3 [US2] 解耦 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 与 `Tools/export_standalone.py`：`ImGuiEditorShell` 改按 `CASCADED_ENGINE_SDK` → `Assembly.Location` / `Environment.ProcessPath`（禁用 `AppContext.BaseDirectory`）定位 `tools/export_standalone.py` 并透传 `--engine-sdk`；`export_standalone.py` 增加 `--engine-sdk <dir>`、就近发现 `Path(__file__).resolve().parent / "check_assets.py"`、跳过复制 `cascaded.assetgenerator.*`、将 `shader-cache` 迁至可写 `<project>/.cascaded/shader-cache`（或临时目录），并支持无手写 `build.py` 工程的 `--build-project`。

## 3. 模板库与 UI/CLI 共用新建/构建脚手架

- [x] 3.1 [US3] 新增 `Templates/Empty`、`Templates/2D`、`Templates/3D` 三套极简可运行工程模板（严格遵循 `ASSET-05a` `CAResources/` vs `CAAssets/` 分离、`2D`/`3D` 同时注册 `ViewportPurpose.Preview` 与 `ViewportPurpose.Game`、`Main.scene` `formatVersion=5` 含合法 UUIDv4 `assetGuid` 且无 `.meta`、内置规范 `.gitignore` 与极简 `Cascaded.Game.csproj`）。
- [x] 3.2 [US3] 新增 `Tools/cascaded_project.py`（实现 `new`、`build`、`info` 子命令）：严格校验工程名/目标目录/模板/包名，支持基于 Engine SDK 在硬盘任意目录一键建工程、编译 `.cs` + `.slang`（+ 可选 `.wav → .aud` 预导入）到工程本地 `.cascaded/build/` 与 `CAAssets/`。

## 4. 脱离仓库端到端验收、文档同步与全量回归

- [x] 4.1 [US1][US2][US3] 新增 `Tools/check_external_project.py`（使用显式 `require()` 禁裸 `assert`、支持 `python -O`）：在仓库外 `%TEMP%` 组装独立 Engine SDK、分别用 `empty`/`2d`/`3d` 模板新建外部工程、验证 `check_assets.py` 0 错、`build` 产物隔离、未预编工程冷启动自动编译、外部 SDK `CascadedEditor.exe` 双后端无头加载、修改外部工程 `.cs`/`.slang` 经 `CASCADED_EDITOR_READINGS_FILE` 观测 `shader_active`/`shader_assembly` 递增、外部 SDK 导出独立 `CascadedPlayer.exe` 并双后端 `--headless --screenshot` 非空白验证、只读 SDK 目录零写入前后快照断言，以及全部负向用例（非空目录/非法包名/缺 SDK/非法 JSON/v2 越界 `gameAssembly`）。
- [x] 4.2 [US1][US2][US3] 双配置构建（`RelWithDebInfo` & `Debug`）并复跑全量回归：`CoreTests`、`GameInputTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`check_interface_encapsulation.py`（双配置）、`check_assets.py`、`check_external_project.py`（双配置 `python -O`）、`check_editor_launcher.py`（双配置静默 + `--interactive`）、`check_standalone_player.py`（静默 + `--interactive`），确认零回归。
- [x] 4.3 [US1][US2][US3] 同步文档（`docs/ROADMAP.md`、`docs/testing.md`、`docs/architecture.md`），校验 `openspec validate --all` 与 `python -B Tools/check_roadmap.py` 通过后合并规范并归档提交。
