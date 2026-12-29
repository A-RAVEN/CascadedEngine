# Change Proposal: `decouple-external-project-and-engine-sdk` (`PROJ-01`)

## Why
完成 `ASSET-05a`（`CAResources/` 与 `CAAssets/` 彻底分离）与 `PKG-01`（精简独立游戏播放器与自包含导出）后，运行期产物已完全脱离引擎仓库；但**开发期工程仍被 4 处硬耦合拴在引擎源码仓库内部**：
1. 工程 `.csproj` 写死了 4 层 `..`（`$(MSBuildThisFileDirectory)..\..\..\..`）并用 `<ProjectReference>` 直引引擎源码里的托管与可选包工程，工程移出仓库即无法编译；
2. 工程 `EditorProject.json` 将脚本编译输出指回引擎仓库 `../../out/samples/<Name>/GameScripts.dll`，未隔离在工程本地缓存目录；
3. 示例工程各自维护一份重型 `build.py` 手工调 CMake 编可选包原生 DLL（Jolt / Audio / RuntimeUI），用户新建工程门槛高；
4. `Editor/Main.cpp`、`GameScriptCompiler.cs`、`ImGuiEditorShell.cs` 与 `Tools/export_standalone.py` 存在向上回溯源码仓库（`Tools/`、`EditorConfigs/`、`out/build/`）的隐含假设。

像 Unity、Godot、Unreal 一样，需要把**只读的引擎 SDK/工具链目录**与**可放置在硬盘任意位置的独立用户工程目录**彻底解耦，并沉淀一套 CLI 与编辑器界面共用的工程模板脚手架。

## What Changes
1. **Engine SDK 分发形态与构建工具（`Tools/stage_engine_sdk.py` + MSBuild SDK）**：
   - 新增 `sdk/msbuild/Cascaded.Game.props` 与 `sdk/msbuild/Cascaded.Game.targets`（可同时被开发期仓库与独立 Engine SDK 复用）：统一声明 `<GameContentRoot>`、引用托管宿主 `Scripting.Managed.dll` 与 `Cascaded.AssetGenerator.dll` 分析器，并根据工程声明的 `<CascadedPackages>`（如 `Math3D;Jolt;Audio;RuntimeUI`）自动附加对应预编译托管与原生 DLL，彻底摆脱对引擎源码树相对路径和手工 `build.py` 的依赖。
   - 新增 `Tools/stage_engine_sdk.py`：从构建产物与可选包产物组装只读、可任意搬移的 **Engine SDK 目录**（`sdk-manifest.json`、`bin/`、`tools/`、`sdk/managed/`、`sdk/packages/{Math3D,Jolt,Audio,RuntimeUI}/`、`sdk/msbuild/`、`templates/{empty,2d,3d}/`），脱离源码仓库独立可用。
2. **外部工程清单与本地产物契约（向后兼容 v1）**：
   - 扩展 `EditorProject.json`（v2，完全兼容现有 `Samples/` v1）：新增可选字段 `schemaVersion`、`name`、`engineVersion`、`packages`（字符串数组）；默认 `gameAssembly` 指向工程本地 `.cascaded/build/GameScripts.dll`（由工程自带 `.gitignore` 忽略）。
   - `Editor/Main.cpp` 升级 `EditorProject.json` 为严格顶层 JSON 解析（复用与 `Player/Main.cpp` 同级健壮性），自动识别自身所在 Engine SDK 根目录（含同级/上级 `EditorConfigs/` 与 `sdk/msbuild/Cascaded.Game.props`）并向下游注入 `CASCADED_ENGINE_SDK`；当工程具备 `Scripting/Game/Cascaded.Game.csproj` 但尚未预编 `GameScripts.dll` 时允许自动触发首次后台编译而非静默空载。
3. **解除热重载与导出对仓库相对路径的假设**：
   - `GameScriptCompiler.cs`：优先经 `CASCADED_ENGINE_SDK`（或同级 `tools/`）定位 `build_project_shaders.py` 与 `ShaderLibraryCompiler.exe`，并向 `dotnet build` 显式透传 `-p:CascadedEngineSdk=...`；
   - `ImGuiEditorShell.cs` 与 `Tools/export_standalone.py`：支持 `--engine-sdk <dir>` 与 SDK 内 `tools/export_standalone.py`、`tools/check_assets.py` 自动发现；对无手写 `build.py` 的独立工程，`export_standalone.py --build-project` 直接通过 `dotnet build -p:CascadedEngineSdk=...` 编译工程程序集，零依赖引擎源码树。
4. **UI/CLI 共用的工程新建与构建脚手架（`Tools/cascaded_project.py` + `templates/`）**：
   - 提供 `new <dir> --name <name> --template empty|2d|3d [--packages ...] [--engine-sdk <dir>]`、`build <dir> [--engine-sdk <dir>] [--backend all|vulkan|d3d12]`、`info <dir>`；
   - 内置 `empty`、`2d`、`3d` 三套极简可运行模板（自动生成 `EditorProject.json`、`CAResources/`、`CAAssets/`、`Scripting/Game/Cascaded.Game.csproj`、`.gitignore`），新建后开箱可编、可热重载、可试玩、可导出独立 `exe`。
5. **端到端脱离仓库验收工具（`Tools/check_external_project.py`）**：
   - 在 `%TEMP%`（完全脱离引擎源码树）组装独立拷贝的 Engine SDK + 分别用 `empty` / `2d` / `3d` 模板新建外部工程，端到端验证：零源码树依赖编译 → 编辑器无头/交互打开 → 修改外部工程 `.cs` 与 `.slang` 热重载生效 → 一键导出独立 `CascadedPlayer.exe` 并在双后端运行读回非空白像素。

## Impact
- **受影响模块/文件**：
  - 新增：`sdk/msbuild/Cascaded.Game.props`、`sdk/msbuild/Cascaded.Game.targets`、`Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py`、`Tools/check_external_project.py`、模板目录 `Templates/{Empty,2D,3D}/`（或随 `sdk/` 打包）。
  - 修改：`Editor/Main.cpp`、`Scripting/Managed/Editor/EditorService.cs`、`Scripting/Managed/Editor/GameScriptCompiler.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Tools/export_standalone.py`、`docs/ROADMAP.md`。
- **兼容与非目标**：
  - 所有现有 `Samples/*`（v1 `EditorProject.json`）及既有测试集保持 100% 兼容，不破坏 `CA_BIND` 接口与绑定指纹；
  - 本 change 不包含 GUI 工程管理器界面（由后继 `PROJ-02` 承接，直接复用本 change 的 `EditorProject.json` 契约与 `cascaded_project.py` 脚手架）。
