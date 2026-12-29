# Design: `decouple-external-project-and-engine-sdk` (`PROJ-01`)

## 1. 架构目标与边界原则

- **引擎目录只读、工程目录自包含**：用户游戏工程可以位于硬盘任意路径（如 `D:\MyGames\FirstGame\`），工程内不得出现指向引擎源码仓库的相对路径（如 `..\..\..\..` 或 `../../out/samples/...`），也不得要求每个游戏工程维护手写 CMake/Python 构建脚本。
- **单一事实源**：Engine SDK 提供统一 MSBuild props/targets（`Cascaded.Game.props` / `Cascaded.Game.targets`）与预编译可选包目录（`sdk/packages/<Name>/`），开发期仓库（`out/build/<preset>` + `out/{jolt,audio,runtimeui}`）与独立组装的 Engine SDK 目录遵循同一份解析契约。
- **零接口封装破坏**：不修改任何 `CA_BIND` 公开头文件、不改变绑定指纹、不往引擎运行核心塞工程模板或测试专用类型。

## 2. Engine SDK 目录契约（D1）

`Tools/stage_engine_sdk.py --build-dir <buildDir> --output <sdkDir>` 产出的自包含只读引擎目录结构：

```text
<EngineSDK>/
├── sdk-manifest.json                  # { schemaVersion: 1, engineVersion: "0.1.0", config: "RelWithDebInfo", packages: ["Math3D","Jolt","Audio","RuntimeUI"] }
├── bin/                               # CascadedEditor.exe, CascadedPlayer.exe, ShaderLibraryCompiler.exe,
│                                      # 引擎核心 DLL, Scripting.Managed.dll (+runtimeconfig/deps), WebView2, cef/, editor-web/,
│                                      # EditorShaders/, EditorShaders.shader-manifests/,
│                                      # PresentationShaders/, PresentationShaders.shader-manifests/, EditorConfigs/
├── tools/                             # cascaded_project.py, export_standalone.py, build_project_shaders.py,
│                                      # check_assets.py, generate_shader_parameters.py, CodeGen/*.py
├── sdk/
│   ├── msbuild/
│   │   ├── Cascaded.Game.props        # 统一设定 TargetFramework=net8.0, AssemblyName=GameScripts, GameContentRoot,
│   │   │                              # 默认输出到 .cascaded/build/ (Condition="'$(OutputPath)' == ''", 不设 BaseOutputPath 以兼容 --artifacts-path)
│   │   └── Cascaded.Game.targets      # 挂接 Scripting.Managed (Private=false)、Cascaded.AssetGenerator Analyzer 与 <CascadedPackages> 托管+原生 DLL (含 Jolt->Math3D 传递展开)
│   ├── managed/                       # Scripting.Managed.dll, Cascaded.AssetGenerator.dll (+ deps)
│   └── packages/
│       ├── Math3D/                    # Cascaded.Math3D.dll (+ deps)
│       ├── Jolt/                      # Cascaded.Jolt.dll (+ deps) + CascadedJoltNative.dll
│       ├── Audio/                     # Cascaded.Audio.dll (+ deps) + CascadedAudioNative.dll
│       └── RuntimeUI/                 # Cascaded.RuntimeUI.dll (+ deps) + CascadedRuntimeUiNative.dll
└── templates/
    ├── empty/
    ├── 2d/
    └── 3d/
```

**可选包预编来源**：`stage_engine_sdk.py` 优先复用并按需冷构建 `Cascaded.AssetGenerator.csproj` 与 4 个首批可选包（`Math3D`/`Jolt`/`Audio`/`RuntimeUI`，`Packages/Ecs` 暂留后续按需接入；托管编译显式透传 `-p:GameHostAssembly=<buildDir>/bin/Scripting.Managed.dll`，原生 DLL 按需构建或复用 `out/{jolt,audio,runtimeui}`），将产物复制到 `sdk/managed/` 与 `sdk/packages/<Name>/`，并对 SDK 做完整性自检（零缺失必需目录/文件、零指向源仓的符号链接）。

**只读 SDK 零写入保证**：
- `CefWebView/private/CefHost.cpp`：当未显式指定缓存路径时优先使用 `CASCADED_CEF_CACHE_DIR` 或 `CascadedTemp::Root()/cef-cache`（而非 `<exeDir>/cef/cache` 与 `<exeDir>/cef/cef.log`），保证只读 Engine SDK 目录或多开编辑器零写入冲突。
- `Tools/export_standalone.py`：`shader-cache` 迁至工程本地 `<project>/.cascaded/shader-cache`（或临时目录），禁止向 `--build-dir` / `<EngineSDK>` 写盘。

## 3. 外部工程清单与 MSBuild 接入（D2）

### 3.1 `EditorProject.json`（v2，向后兼容 v1）
```json
{
  "schemaVersion": 2,
  "name": "MyGame",
  "engineVersion": "0.1.0",
  "defaultScene": "Scenes/Main.scene",
  "gameAssembly": ".cascaded/build/GameScripts.dll",
  "packages": ["Math3D", "Jolt", "Audio", "RuntimeUI"]
}
```
- `Editor/Main.cpp` 升级为严格顶层 JSON 对象解析（与 `Player/Main.cpp` 的 `StrictJsonParser` 同构），兼容 v1 仅有 `defaultScene`/`gameAssembly` 的写法：
  - 非法 JSON 语法在 v1/v2 下均输出明确诊断并以非零退出码拒绝（不再静默忽略）；
  - `defaultScene` 在 v1/v2 均禁止路径穿越至工程目录外；
  - `gameAssembly` 在 `schemaVersion >= 2` 时强制限定在 `projectRoot` 内（拒绝 `..` 越界），而 v1（缺省 `schemaVersion` 或 `schemaVersion == 1`）保持向后兼容 `Samples/PhysicsSandbox3D` 的 `../../out/samples/...`。
- 工程内 `.gitignore` 自动忽略 `.cascaded/`、`Export/`、`**/obj/`、`**/bin/` 以及 `**/CAAssets/**/*.{shLib,aud,tex,mesh,res}`、`CAAssets.shader-manifests/`。

### 3.2 极简工程 `.csproj`（`Scripting/Game/Cascaded.Game.csproj`）
```xml
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <CascadedPackages>Math3D;Jolt;Audio;RuntimeUI</CascadedPackages>
    <CascadedEngineSdk Condition="'$(CascadedEngineSdk)' == ''">$(CASCADED_ENGINE_SDK)</CascadedEngineSdk>
  </PropertyGroup>
  <Import Project="$(CascadedEngineSdk)\sdk\msbuild\Cascaded.Game.props"
          Condition="'$(CascadedEngineSdk)' != '' and Exists('$(CascadedEngineSdk)\sdk\msbuild\Cascaded.Game.props')" />
  <Import Project="$(CascadedEngineSdk)\sdk\msbuild\Cascaded.Game.targets"
          Condition="'$(CascadedEngineSdk)' != '' and Exists('$(CascadedEngineSdk)\sdk\msbuild\Cascaded.Game.targets')" />
</Project>
```
- 若 `CascadedEngineSdk` 为空或路径无效，在 `Cascaded.Game.csproj` 顶部增加明确的 `<Target Name="CheckCascadedEngineSdk" BeforeTargets="PrepareForBuild">` 报错提示（点名需要设置 `CASCADED_ENGINE_SDK` 或通过 `CascadedEditor` / `cascaded_project.py` 编译），避免 MSBuild 静默编出空 DLL。
- `Cascaded.Game.targets` 依据 `$(CascadedPackages)` 分号列表（校验每个包名均存在于 `$(CascadedEngineSdk)\sdk\packages\<Pkg>`，未知包名直接 `<Error>` 报错；并自动展开 `Jolt -> Math3D` 传递依赖）添加对应托管 `<Reference>`、`<Analyzer Include="...Cascaded.AssetGenerator.dll" />` 与原生 `*.dll` `<None CopyToOutputDirectory="PreserveNewest">`（同时保持 `GameHostAssembly` 覆盖机制以兼容编辑器热重载）。

## 4. 引擎工具链的 SDK 路径发现（D3）

统一按以下确定性优先级定位 Engine SDK 根（适用于 `Editor/Main.cpp`、`GameScriptCompiler.cs`、`ImGuiEditorShell.cs`、`Tools/export_standalone.py`）：
1. 显式 CLI 参数（如 `--engine-sdk <dir>`）或环境变量 `CASCADED_ENGINE_SDK`；
2. 当前可执行文件所在目录 `exeDir` 的上级（若 `<exeDir>/../sdk/msbuild/Cascaded.Game.props` 存在，即标准 `<EngineSDK>/bin/CascadedEditor.exe` 布局）；
3. 源码开发态兜底：向上回溯查找仓库根目录（存在 `sdk/msbuild/Cascaded.Game.props` 与 `Tools/export_standalone.py`）。

**关键解耦点**：
- `Editor/Main.cpp`：
  - 启动后将解析出的 `sdkRoot` 写入当前进程环境 `CASCADED_ENGINE_SDK`（仅当未显式预设时），`FindEditorConfigsDir` 优先查 `exeDir/EditorConfigs` 与 `sdkRoot/bin/EditorConfigs`；
  - **外部 SDK `CASCADED_TMP_DIR` 兜底**：当 `CascadedEditor.exe` 位于独立 Engine SDK（存在 `../sdk-manifest.json` 或 `../sdk/msbuild/Cascaded.Game.props` 且不在源码仓库树内）且未预设 `CASCADED_TMP_DIR` 时，在加载模块/启动 `CSharpHost` 前主动设置 `CASCADED_TMP_DIR` 为工程本地 `<project>/.cascaded/tmp`（有项目时）或 `%LOCALAPPDATA%\CascadedEngine\tmp`（无项目时），不破坏 `CACore`/`CascadedTemp` 原有的仓库外测试拒绝契约；
  - **未预编外部工程冷加载支持**：当外部工程存在 `Scripting/Game/Cascaded.Game.csproj` 但尚无 `gameAssembly` 文件时，设置 `CASCADED_GAME_ASSEMBLY_OPTIONAL=1` 并清空 `CASCADED_GAME_ASSEMBLY`；`Host.Boot()` 收到该标记后跳过启动期 `GameAssembly.Load()`（绝不回退加载 `exeDir/GameScripts.dll`），且 `GameAssembly.Reload()` / `ReloadCore()` 补齐 `previous == null` 冷激活路径（实例化首版可卸载 `GameScriptVersion` 并完成 `OnEngineReady`/`OnStart`）；同时 `GameScriptVersion.cs` 的 `GameContext.Load()` 补齐同目录 `<name>.dll` 回退加载。
- `GameScriptCompiler.cs`：
  - `ShaderTools()` 优先查找 `<sdkRoot>/tools/build_project_shaders.py` + `<sdkRoot>/bin/ShaderLibraryCompiler.exe`，找不到再回退仓库 `Tools/`；
  - `dotnet build` 显式透传 `-p:CascadedEngineSdk=<sdkRoot>`，同时将 `build.py` / 外部工程的 `Scripting/Game` 产物兼容读取。
- `ImGuiEditorShell.cs` & `Tools/export_standalone.py`：
  - `ImGuiEditorShell` 改按 `CASCADED_ENGINE_SDK` → `Assembly.Location` / `Environment.ProcessPath`（严禁依赖 hostfxr 下为空串的 `AppContext.BaseDirectory`）定位 `tools/export_standalone.py` 并透传 `--engine-sdk <sdkRoot>`；
  - `Tools/export_standalone.py` 增加 `--engine-sdk <dir>`，同目录查找 `Path(__file__).resolve().parent / "check_assets.py"`，过滤 `cascaded.assetgenerator.*` 避免泄漏进导出包，并将 `shader-cache` 写入可写临时/工程 `.cascaded/shader-cache` 目录；当 `--build-project` 启用且工程无自定义 `build.py` 时，直接调用 `cascaded_project.py build`，完全脱离引擎源码仓库。

## 5. 工程模板与脚手架（D4）

`Tools/cascaded_project.py`（置于 `Tools/` 并随 SDK 拷贝进 `<EngineSDK>/tools/`）提供三个子命令：
- `new <targetDir> --name <ProjectName> --template empty|2d|3d [--packages ...] [--engine-sdk <dir>] [--force]`：
  - 校验工程名合法（非空、无路径分隔符/非法字符）、校验目标目录为空（除非显式 `--force` 且拒绝指向引擎仓库或 SDK 内部）；
  - 按模板生成 `EditorProject.json`、`Scripting/Game/Cascaded.Game.csproj`、`.gitignore`、`CAResources/`、`CAAssets/`：
    - `empty`：极简 `IGameScript` 入口 + 空 `CAAssets/Scenes/Main.scene`，默认无可选包；
    - `2d`：最小 2D 着色器（`CAResources/Shaders/Quad2D.slang`）+ `IGameScript` 渲染入口（同时注册 `ViewportPurpose.Preview` 与 `ViewportPurpose.Game`），默认无可选包（零 3D/物理/音效/UI 泄漏）；
    - `3d`：最小 3D 相机 + 彩色旋转立方体/地面 `SandboxLit` 场景（`CAAssets/Scenes/Main.scene` 含合法 UUIDv4 `assetGuid` 且无 `.meta`、`CAResources/Shaders/BasicLit.slang`、`CAResources/Game/GameProject.cs` 同时注册 `ViewportPurpose.Preview` 与 `ViewportPurpose.Game`），默认启用 `Math3D`（可选追加 `Jolt`/`Audio`/`RuntimeUI`）。
- `build <projectDir> [--engine-sdk <dir>] [--backend all|vulkan|d3d12]`：
  - 调用 `dotnet build Scripting/Game/Cascaded.Game.csproj -p:CascadedEngineSdk=... -o .cascaded/build`；
  - 若存在 `CAResources/Shaders/*.slang`，调用 `ShaderLibraryCompiler.exe` 编译所选后端 `.shLib` + `.manifest` 至 `CAAssets/`；
  - 若存在 `CAResources/Audio/*.{wav,ogg,mp3,flac}` 且启用 `Audio` 包，自动预导入 `.aud` 至 `CAAssets/Audio/`。
- `info <projectDir>`：打印解析后的工程元信息 JSON（供 `PROJ-02` 工程管理器与测试脚本共用）。

## 6. 验收策略

- 新增 `Tools/check_external_project.py`：
  1. 用 `Tools/stage_engine_sdk.py` 把 Engine SDK 组装到**仓库外 `%TEMP%` 目录**（且通过路径校验确保全程无仓库源码依赖）；
  2. 从该外部 SDK 调用 `cascaded_project.py new` 在另一独立 `%TEMP%` 目录分别新建 `empty`、`2d`、`3d` 三个外部工程；
  3. 逐个执行 `cascaded_project.py build`（验证 `2d` 零可选包泄漏、`3d` 按需携带所选包、产物落在 `.cascaded/build/`）；
  4. 用外部 SDK 的 `CascadedEditor.exe --project <extProj> --headless` 在 Vulkan & D3D12 验证零报错加载；
  5. 修改外部 `3d` 工程中的 `.cs` 与 `.slang` 并通过 `CASCADED_EDITOR_READINGS_FILE` 观测 `shader_active` 与 `shader_assembly` 实际递增，验证热编译生效，同时验证未预编外部工程冷启动自动编译激活；
  6. 从外部 SDK 调用 `export_standalone.py --engine-sdk <extSdk>` 导出 `2d` 与 `3d` 独立游戏至第三处独立 `%TEMP%` 目录，零参运行 `CascadedPlayer.exe --headless --screenshot`（双后端）验证真实渲染非空白像素，并核对只读 SDK 目录运行前后文件集合与 mtime 零变更；
  7. 负向用例：非空目标目录拒绝、非法包名拒绝、缺失 `CascadedEngineSdk` 明确报错、`EditorProject.json` 非法 JSON 拒绝、v2 `gameAssembly` 路径穿越拒绝。
