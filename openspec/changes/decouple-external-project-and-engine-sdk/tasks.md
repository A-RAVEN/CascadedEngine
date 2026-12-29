## 1. MSBuild Engine SDK 与只读 SDK 组装

- [ ] 1.1 [US1] 新增 `sdk/msbuild/Cascaded.Game.props` 与 `sdk/msbuild/Cascaded.Game.targets`：统一配置 `net8.0` / `GameScripts` / `GameContentRoot` / `.cascaded/build/` 默认输出、引用 `Scripting.Managed.dll` 与 `Cascaded.AssetGenerator.dll` 分析器、按 `<CascadedPackages>` 自动附加托管与原生 DLL 并对缺失 SDK 或未知包名报清晰 MSBuild 错误。
- [ ] 1.2 [US1] 新增 `Tools/stage_engine_sdk.py`：组装完整自包含、可任意搬移的只读 Engine SDK 目录（`sdk-manifest.json`、`bin/`、`tools/`、`sdk/managed/`、`sdk/packages/{Math3D,Jolt,Audio,RuntimeUI}/`、`sdk/msbuild/`、`templates/{empty,2d,3d}/`），校验所有必需二进制与配置齐全且零仓库符号链接依赖。

## 2. 外部工程契约与工具链路径解耦

- [ ] 2.1 [US2] 升级 `Editor/Main.cpp`：`EditorProject.json` 改用严格顶层 JSON 解析（支持 v2 `schemaVersion`/`name`/`engineVersion`/`packages` 并 100% 兼容 v1），优先从 `exeDir` / SDK 目录定位 `EditorConfigs/` 与 `CASCADED_ENGINE_SDK` 并导出环境变量供托管侧使用，保留负向参数与路径越界防护。
- [ ] 2.2 [US2] 解耦 `Scripting/Managed/Editor/GameScriptCompiler.cs` 与 `EditorService.cs`：优先经 `CASCADED_ENGINE_SDK` / SDK `tools/` 定位 `build_project_shaders.py` 与 `ShaderLibraryCompiler.exe`，向 `dotnet build` 显式透传 `-p:CascadedEngineSdk=...`，当外部工程尚未预编 `GameScripts.dll` 时允许自动触发首次编译。
- [ ] 2.3 [US2] 解耦 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 与 `Tools/export_standalone.py`：`export_standalone.py` 增加 `--engine-sdk <dir>`、就近发现同目录 `check_assets.py` 并支持无手写 `build.py` 工程的 `--build-project`；`ImGuiEditorShell` 优先调用 SDK 内 `tools/export_standalone.py` 并透传 `--engine-sdk`。

## 3. 模板库与 UI/CLI 共用新建/构建脚手架

- [ ] 3.1 [US3] 新增 `Templates/Empty`、`Templates/2D`、`Templates/3D` 三套极简可运行工程模板（严格遵循 `ASSET-05a` `CAResources/` vs `CAAssets/` 分离，内置规范 `.gitignore` 与极简 `Cascaded.Game.csproj`）。
- [ ] 3.2 [US3] 新增 `Tools/cascaded_project.py`（实现 `new`、`build`、`info` 子命令）：严格校验工程名/目标目录/模板/包名，支持基于 Engine SDK 在硬盘任意目录一键建工程、编译 `.cs` + `.slang`（+ 可选 `.wav → .aud` 预导入）到工程本地 `.cascaded/build/` 与 `CAAssets/`。

## 4. 脱离仓库端到端验收与全量回归

- [ ] 4.1 [US1][US2][US3] 新增 `Tools/check_external_project.py`：在仓库外 `%TEMP%` 组装独立 Engine SDK、分别用 `empty`/`2d`/`3d` 模板新建外部工程、验证 `check_assets.py` 0 错、`build` 产物隔离、外部 SDK `CascadedEditor.exe` 双后端无头加载、修改外部工程 `.cs`/`.slang` 热编译生效、外部 SDK 导出独立 `CascadedPlayer.exe` 并双后端 `--headless --screenshot` 非空白验证，以及全部负向用例。
- [ ] 4.2 [US1][US2][US3] 双配置构建（`RelWithDebInfo` & `Debug`）并复跑全量回归：`CoreTests`、`GameInputTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`check_interface_encapsulation.py`（双配置）、`check_assets.py`、`check_editor_launcher.py`（双配置静默 + `--interactive`）、`check_standalone_player.py`（静默 + `--interactive`）与 `check_external_project.py`，确认零回归。
