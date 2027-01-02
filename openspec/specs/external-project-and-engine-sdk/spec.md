# external-project-and-engine-sdk Specification

## Purpose
定义 CascadedEngine 只读 Engine SDK 分发形态、外部独立游戏工程目录与 `EditorProject.json`（v2）契约、MSBuild 统一可选包接入、解除工具链仓库相对路径假设，以及 UI/CLI 共用的工程新建与构建脚手架，使游戏工程能够在硬盘任意独立目录完整进行编辑、热重载、试玩与独立发布。

## Requirements

### Requirement: 只读自包含 Engine SDK 分发形态与 MSBuild 统一接入

仓库 MUST 提供 `sdk/msbuild/Cascaded.Game.props`、`sdk/msbuild/Cascaded.Game.targets` 与 `Tools/stage_engine_sdk.py`，能够组装出一个脱离源码仓库即可独立使用的只读 Engine SDK 目录，并由 MSBuild 根据工程声明的 `<CascadedPackages>` 自动解析托管宿主、代码分析器与预编译可选包（托管 + 原生 DLL）。

#### Scenario: 组装脱离源码仓库的只读 Engine SDK
- **WHEN** 运行 `Tools/stage_engine_sdk.py --build-dir <buildDir> --output <outsideTempSdk>`
- **THEN** 目标目录包含 `sdk-manifest.json`、`bin/`（`CascadedEditor.exe`、`CascadedPlayer.exe`、`ShaderLibraryCompiler.exe` 及运行库/着色器/配置）、`tools/`、`sdk/managed/`、`sdk/packages/{Math3D,Jolt,Audio,RuntimeUI}/`、`sdk/msbuild/` 与 `templates/{empty,2d,3d}/`，无缺失必需文件且不依赖引擎源码目录的相对路径

#### Scenario: MSBuild 按 `<CascadedPackages>` 解析可选包并拦截缺失 SDK 或未知包名
- **WHEN** 独立工程导入 `Cascaded.Game.props`/`targets` 并指定有效 `<CascadedPackages>`（如 `Math3D;Jolt`）与有效 `CascadedEngineSdk`
- **THEN** `dotnet build` 将 `GameScripts.dll` 及其依赖的可选包托管与原生 DLL 输出至工程本地 `.cascaded/build/`，未勾选的可选包 MUST NOT 被复制；当 `CascadedEngineSdk` 未配置或 `<CascadedPackages>` 包含未知包名时，构建 MUST 明确报错失败

### Requirement: 外部独立工程目录契约与零仓库相对路径假设

用户游戏工程 MUST 能够存放在引擎仓库之外的任意磁盘目录，其 `EditorProject.json`（v2，向后兼容现有 v1）声明工程名、默认场景、本地程序集路径（默认 `.cascaded/build/GameScripts.dll`）与启用可选包列表；`CascadedEditor.exe`、`GameScriptCompiler`、`ImGuiEditorShell` 与 `Tools/export_standalone.py` MUST 通过 `CASCADED_ENGINE_SDK` 或可执行文件相对 SDK 目录定位工具与运行库，不得假定工程位于引擎源码树内。

#### Scenario: 外部工程在独立 Engine SDK 下完整运行编辑、热重载与独立导出
- **WHEN** 使用独立 `%TEMP%` 路径下的 Engine SDK 打开位于另一独立 `%TEMP%` 路径的外部 3D/2D 工程，执行无头启动、修改 `.cs`/`.slang` 触发热编译，再通过 `export_standalone.py --engine-sdk <sdk>` 导出独立游戏并零参运行 `CascadedPlayer.exe`
- **THEN** 编辑器双后端启动无报错、热编译生成新版程序集/着色器库并生效、导出包零污染（2D 工程零可选包泄漏）、独立 `CascadedPlayer.exe` 在 Vulkan 与 D3D12 下均渲染出非空白画面并退出码 0

#### Scenario: 既有仓内 Samples 向后兼容零回归
- **WHEN** 在仓库开发态继续运行 `Samples/PhysicsSandbox3D`、`Samples/TwoPass2D` 与 `Samples/Mesh3D` 的现有构建与双门禁验收
- **THEN** v1 `EditorProject.json` 与既有全部构建、编辑、热重载、导出与测试套件保持 100% 兼容通过

### Requirement: UI/CLI 共用的工程新建与构建脚手架

仓库 MUST 提供 `Tools/cascaded_project.py`（并随 Engine SDK 分发至 `tools/`）与编辑器项目管理器 `ProjectManagerShell`，提供 `new`、`build`、`info` 子命令，支持 `empty`、`2d`、`3d` 三套开箱即用模板及可选包勾选（含 `Math3D`、`Jolt`、`Audio`、`RuntimeUI`、`Animation`、`Rendering`），并执行严格的目标路径与输入校验：
- `3d` 模板默认启用 `["Math3D", "Rendering"]`，开箱预置 `ForwardPbrRenderer`、`DirectionalLight`、`EnvironmentLighting` 与 `DebugDraw3D`，无需手动编写基础着色器即可直接运行带主方向光阴影与天空的前向 PBR 3D 工程；
- 当工程启用 `Rendering` 包时，`cascaded_project.py` MUST 采用非覆盖语义从 Engine SDK 补齐缺失的 `Rendering` 包着色器至工程 `CAResources/Shaders/`（不得静默覆盖用户已修改的着色器源码）；`empty` 与 `2d` 模板 MUST 继续保持默认零可选包与零 `Rendering` 载荷纯度。

#### Scenario: 三套模板一键新建外部工程并构建通过（含开箱即用 PBR 3D 模板）
- **WHEN** 分别以 `--template empty`、`--template 2d`、`--template 3d` 在独立空目录执行 `cascaded_project.py new` 与 `build`，并在独立播放器双后端运行
- **THEN** 每个工程均符合 `ASSET-05a`（`CAResources/` 仅源文件、`CAAssets/` 仅运行时资产，通过 `check_assets.py` 0 错误）、具备 `.gitignore` 与工程本地 `.cascaded/build/GameScripts.dll`，且不包含手写 CMake `build.py`；`3d` 工程开箱自带 `Cascaded.Rendering.dll`、有效预置 `.mesh`/`.mat` 与完整 PBR 着色器并在双后端渲染出带光照与阴影的 3D 画面；`2d` 工程零 `Cascaded.Math3D.dll` 与零 `Cascaded.Rendering.dll` 泄漏

#### Scenario: 负向输入保护（非空目录、非法工程名与路径越界）
- **WHEN** `cascaded_project.py new` 收到已存在的非空目录（未传 `--force`）、含路径分隔符/非法字符的工程名、未知模板名或未知可选包名
- **THEN** 命令 MUST 输出可读错误诊断并以非零退出码终止，且不破坏目标目录原有文件
