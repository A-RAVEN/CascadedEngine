# Design: Managed Runtime/Editor Split & Export-Time Assembly Pruning (`PKG-03`)

## Context

`CSharpHost/private/CSharpHost.cpp` 仅解析 `Scripting.Managed.dll` 上 `Scripting.Managed.Host` 的 6 个 `[UnmanagedCallersOnly]` 静态入口（`Boot` / `Tick` / `InstallScriptTasksV3` / `ProfilerStateChanged` / `GetLastError` / `Shutdown`），从未直接调用任何编辑器类型。但当前 `Scripting/Managed/Scripting.Managed.csproj` 将运行期核心、`Editor/`（36 个文件）、6 个 ImGui/WebView 探针、7 个 `imgui_display__*`/`cef_webview__*` 绑定文件与 `Microsoft.Web.WebView2` 包全部打包进同一个 `Scripting.Managed.dll`，导致 `CascadedPlayer.exe` 导出包及 `GameScripts.deps.json` 仍被动携带编辑器代码与 WebView2 依赖。

## Goals / Non-Goals

- **Goals**:
  1. 在编译期与物理 DLL 层面彻底隔离 `Scripting.Managed.dll`（纯 Runtime）与 `Scripting.Editor.dll`（纯 Editor，单向引用 Runtime）。
  2. 保持 `interface-ids.lock`、`binding-methods.lock`（604 槽）、ABI v13 指纹、游戏工程源码与 `GPUBackendTester` 既有测试 100% 兼容。
  3. 提供声明式导出期程序集/模块剔除规则（`profile` / `excludeAssemblies` / `includeModules` / `excludeModules`）及纯 Python 标准库三通道静态引用反查（PE Import + ECMA-335 `AssemblyRef`/`ModuleRef` + `.deps.json`）。
- **Non-Goals**:
  - 不做 IL 字节码裁剪、不引入 `.asmdef`、不修改 `CSharpHost` 原生入口表、不改动 `Packages/*` 公开 API。

## Decisions

### D1. 托管侧 Runtime / Editor 边界与依赖反转
1. **程序集划分**：
   - `Scripting/Managed/Scripting.Managed.csproj`（`Scripting.Managed.dll`）：仅包含纯运行期文件（`Host`、`GameSession`、`GameAssembly`、`GameScriptVersion`、`ProjectRendering`、`FixedStepSimulation`、`GameInput`、`GameModules`、`Profiler`、`ScriptTask*`、`Assets/**`、`Scene/**`、非编辑器测试探针、运行时 `.Bindings.cs` 与 `EngineApi.Bindings.cs`），**彻底移除 `<PackageReference Include="Microsoft.Web.WebView2" />`**，添加 `<InternalsVisibleTo Include="Scripting.Editor" />`。
   - `Scripting/Editor/Scripting.Editor.csproj`（`Scripting.Editor.dll`）：单向 `<ProjectReference Include="..\Managed\Scripting.Managed.csproj" Private="false" />`，持有 `<PackageReference Include="Microsoft.Web.WebView2" Version="1.0.4370.26" />` + `<CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>`，编译 `Scripting/Managed/Editor/**/*.cs`（或迁入 `Scripting/Editor/`）、6 个 ImGui/WebView 探针（`ImGuiBindingProbe`、`DockingFrameProbe`、`WebViewPanelProbe`、`AssetBrowserProbe`、`SceneViewSpikeProbe`、`DockingSceneSupport`）、7 个编辑器 `.Bindings.cs`（`imgui_display__*` 5 个、`cef_webview__*` 2 个）与 `EngineApi.Editor.Bindings.cs`。
2. **三处精准解耦（零破坏性变更）**：
   - **`IMeshAuthoring`**：提取至 `Scripting/Managed/` 独立文件并保持 `namespace Scripting.Managed.Editor`（仅引用纯 Runtime `Scene.MeshRenderer`），保证 `Samples/Mesh3D` 与任何用户 `GameScripts.dll` 零修改且绝不产生对 `Scripting.Editor.dll` 的引用。
   - **`ViewportInputState` 替代 `SceneViewRect`**：在 `Scripting/Managed/ProjectRendering.cs` 定义纯运行时 `internal struct ViewportInputState`（与 `SceneViewRect` 同字段），`GameSession.cs` 与 `ProjectRendering.cs` 彻底移除 `using Scripting.Generated.Bindings.ImguiDisplay;`；`Scripting.Editor` 侧提供轻量转换辅助函数。
   - **`internal interface IEditorHostBridge`**：定义于 `Scripting/Managed/EditorHostBridge.cs`，覆盖 `Host.cs`、`Host.WindowProbes.cs`、`GameAssembly.cs` 与 `ResourceProbe.cs`（`route-start`/`route-reuse` 两个逆向绑定句柄分支）的全部编辑器回调（`IsEditorEnabled`、`TickEditor`、`AdvanceScripts`、`TickProbes`、`RunUnattendedImport`、`AdvancePlay`、`PlayDockedActive`、`GameInputAllowed`、`PlayViewport`、`FinishPlay`、`LastCefTickMs`、`RecordConsoleLog`、`ClearUndoForOwner`、`CancelReimportAndWait`、`Shutdown`、`TryCreateEditorReverseRouteHandle`）。`Scripting.Managed` 静态零引用 `Scripting.Editor`。

- **D2. `Host` 动态挂接 `Scripting.Editor.dll` 与 Fail-Closed 守卫**：
  - `CSharpHost` 通过 `hdt_load_assembly_and_get_function_pointer` 将 `Scripting.Managed.dll` 装入独立 `AssemblyLoadContext`，因此 `Host.EnsureEditorBridgeLoaded(bool required)` MUST 使用与 `Host` 相同的加载上下文：`var alc = AssemblyLoadContext.GetLoadContext(typeof(Host).Assembly)` 并通过 `alc.LoadFromAssemblyPath(editorPath)` 加载 `Scripting.Editor.dll`（绝不使用 `AssemblyLoadContext.Default`，避免加载第二份 `Host` 静态态或 `IEditorHostBridge` 类型身份分裂），同时确保随 `Scripting.Editor.dll` 迁出的 `Microsoft.Web.WebView2.Core.dll` 依赖在同一上下文中正常解析；
  - 当环境变量 `CASCADED_STANDALONE_PLAYER == "1"` 时**绝不探测也不加载** `Scripting.Editor.dll`；
  - 非独立播放器模式下，若同目录存在 `Scripting.Editor.dll`，在 `Boot` 阶段预挂接并调用约定静态入口 `Scripting.Editor.EditorHostBootstrap.Register()` 向 `Host` 注入 `IEditorHostBridge`（幂等、线程安全）；直接调用 `GameAssembly.Load` 的托管测试也需在加载编辑器前或经辅助入口确保桥接已挂接；
  - 当 `CASCADED_EDITOR=1`、`CASCADED_EDITOR_IMPORT_ARTIFACTS=1` 或任一 `CASCADED_IMGUI_*` 探针门控激活，但 `Scripting.Editor.dll` 缺失或注册失败时，**fail-closed** 置位清晰错误并返回失败，禁止静默退化。

### D3. `CodeGen` 拆分 `EngineApi` 绑定表（零锁文件/ABI 改动）
- 当前 `Tools/CodeGen/CodeGenMain.cpp` 在 `EngineApi.Bindings.cs` 中同时输出 18 个接口常量 + `EngineApiMirror` + 引用所有 18 个 `*Bindings.Bind` 的 `EngineApiBindings.Tables[]`。
- 拆分策略：
  - `EngineApi.Bindings.cs`（编入 `Scripting.Managed.dll`）：保留全部 18 个 `kBindingInterfaceId*` 常量、`EngineApiMirror` 与仅含运行时接口（排除 `imgui_display::*` / `cef_webview::*`）的 `EngineApiBindings.Tables`；
  - `EngineApi.Editor.Bindings.cs`（编入 `Scripting.Editor.dll`）：输出编辑器接口（`imgui_display::*` / `cef_webview::*`）的 `EngineApiEditorBindings.Tables`；
  - `Tools/CodeGen/check_bindings.py` 将 `EngineApi.Editor.Bindings.cs` 纳入 `REGISTRY_PRODUCT_NAMES`（避免被误判为共享值类型），并以 `interface-ids.lock` 的实际宿主接口编号集合动态核对 `EngineApi.Bindings.cs` + `EngineApi.Editor.Bindings.cs` 的表项之和（不写死为 18，保证后续 `P4` 新增接口后持续通过），且断言运行时 `EngineApi.Bindings.cs` 零引用 `imgui_display::`/`cef_webview::`；
  - `Tools/CodeGen/binding_fingerprint.py` 将 `EngineApi.Editor.Bindings.cs` 与 `EngineApi.Bindings.cs` 同等排除在接口体指纹外；**`interface-ids.lock`、`binding-methods.lock`（604 槽）、`BindingRegistry.Bindings.h/.cpp` 与 ABI v13 零变更**。

### D4. 导出期可配置程序集/模块剔除规则与 Profile
1. **向后兼容 `EditorProject.json` `"publish"` 节纯加法扩展**：
   ```json
   "publish": {
     "profile": "release",
     "excludeAssemblies": [],
     "includeModules": [],
     "excludeModules": []
   }
   ```
   - `profile`：`"release"`（缺省，向后兼容既有行为）或 `"development"`。
   - `excludeAssemblies`：字符串数组，允许精确程序集名（忽略大小写、可省略 `.dll` 后缀，如 `"MyGame.Cheats"`）或含 `*` 的通配模式（如 `"*.DebugTools"`、`"*Test*"`）；拒绝路径分隔符、空串与控制字符；禁止把必需核心运行时程序集（`Scripting.Managed`、工程主 `gameAssembly`）列入剔除名单（fail-closed）。
   - `includeModules` / `excludeModules`：可选原生或双层模块名白名单/黑名单（如 `"Profiler_Builtin"`）。
   - **安全硬边界（不可覆写）**：无论 `profile` 为何值、无论是否写在 `includeModules` 中，独立导出 MUST 永远拒绝打包纯编辑器模块（`Scripting.Editor`、`CefWebView`、`IMGUIContext`、`Microsoft.Web.WebView2*`、`WebView2Loader`、`ShaderCompilerSlang`、`EditorShaders`、`CascadedEditor`）。
   - **Profile 默认策略**：
     - `release`：默认排除所有开发/诊断模块（如 `Profiler_Builtin`）与 `excludeAssemblies`/`excludeModules` 命中项；
     - `development`：保留开发者通过 `includeModules` 显式启用的合法可选诊断模块（如 `Profiler_Builtin`，若构建目录/SDK 中存在对应 DLL 则随包拷出，缺失显式请求的模块时 fail-closed 报错）；同时仍遵守 `excludeAssemblies`/`excludeModules` 与编辑器模块硬禁令。
   - CLI 参数覆盖优先级：`--profile` / `--exclude-assembly` / `--include-module` / `--exclude-module` > `EditorProject.json` `"publish"` > 默认值（`release` + 空列表）；同一模块同时出现在 `includeModules` 与 `excludeModules` 时报错拒绝。
2. **编辑器「发布设置与打包...」弹窗扩展**：
   - 在 `Scripting/Editor/ImGuiEditorShell.cs` 发布弹窗新增「发布配置（`release` / `development`）」切换与「排除程序集（`excludeAssemblies`）」「附加模块（`includeModules`）」列表编辑，新增中文字形补入 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs` 并纳入 `Tools/check_project_manager.py` 静态覆盖扫描（扫描路径同步涵盖 `Scripting/Editor/`）。

### D5. 纯 Python 标准库三通道静态依赖护栏（Fail-Closed）
在 `Tools/export_standalone.py` 实现独立可单测的 `audit_export_dependencies(export_dir, excluded_assemblies, excluded_modules)`（仅用 `struct`、`json`、`fnmatch`、`pathlib`，零第三方依赖）：
1. **通道 1 · 原生 PE Import Table**：复用并强化 `read_pe_imports`，核对导出目录下所有保留 `.exe`/`.dll`（含 `Game/*.dll`）不静态导入任何被剔除模块或禁令编辑器原生 DLL。
2. **通道 2 · 托管 ECMA-335 CLI 元数据（`Assembly` / `AssemblyRef` / `ModuleRef`）**：
   - 解析 PE Optional Header Data Directory #14（CLR Header）→ `IMAGE_COR20_HEADER` → `BSJB` 元数据根 → `#~`/`#-` 与 `#Strings` 流；
   - 按 ECMA-335 §II.22 精确计算表 `0x00..0x22` 行宽，提取：
     - Table `0x1A`（`ModuleRef`）：托管 P/Invoke（`[DllImport]`）目标原生 DLL 名；
     - Table `0x20`（`Assembly`）：程序集自身规范名；
     - Table `0x23`（`AssemblyRef`）：全部静态引用托管程序集名；
   - 若任一保留托管 DLL 的 `AssemblyRef` 命中任一被剔除程序集/禁令编辑器程序集（如 `Scripting.Editor`、`Microsoft.Web.WebView2.Core`），或 `ModuleRef` 命中任一被剔除/禁令原生 DLL（如 `WebView2Loader`、`CefWebView`、`Profiler_Builtin` 在被排除时），或 CLR 元数据格式损坏不可解析，立即返回具名错误（`E_EXPORT_DEP_VIOLATION` / `E_EXPORT_BAD_CLR_METADATA`）并终止导出（导出前清理或回滚避免残余半成品）。
3. **通道 3 · `*.deps.json` 传递依赖审计**：
   - 在构建目录/SDK 审计中核对宿主 `Scripting.Managed.deps.json` 与 `GameScripts.deps.json` 均零包含 `Scripting.Editor` / `Microsoft.Web.WebView2` / `WebView2Loader`；
   - 在导出目录中保持既有不拷出 `Scripting.Managed.deps.json` 的精简约定，对导出包内实际保留的全部 `*.deps.json`（如 `Game/*.deps.json`）核对 `targets`、`dependencies`、`runtime`、`runtimeTargets` 与 `libraries`：绝不允许出现 `Scripting.Editor`、`Microsoft.Web.WebView2`、`WebView2Loader` 或任一被剔除程序集/模块。
   - 同时将 `profile`、`retainedAssemblies`、`prunedAssemblies`、`retainedModules`、`prunedModules` 与 `dependencyAudit` 写入 `--report-json` 报告。

## Risks / Trade-offs

- **文件移动路径与 `check_project_manager.py` / `check_interface_encapsulation.py` 路径清单**：
  - 将 `Scripting/Managed/Editor/*.cs` 移至 `Scripting/Editor/`（或保留目录仅改 `.csproj` 编译包含）时，若物理移动目录需同步更新 `check_project_manager.py`、`check_interface_encapsulation.py`、`docs/` 引用与 `GameInputTests`。方案优先把新项目放 `Scripting/Editor/Scripting.Editor.csproj` 并把编辑器 `.cs` 源码归位至 `Scripting/Editor/`，同步更新全仓引用脚本并由静态门禁验证 0 断链。
- **`GPUBackendTester` 进程内延迟切换探针环境变量**：
  - 通过 `Host.Boot` 在非 `CASCADED_STANDALONE_PLAYER=1` 且同目录存在 `Scripting.Editor.dll` 时即挂接 `IEditorHostBridge`（无副作用、仅注册委托），既保证所有 `GPUBackendTester` 用例零回归，又保证独立 Player 永不触碰 `Scripting.Editor.dll`。
- **ECMA-335 元数据解析边界**：
  - 需严格处理 2B vs 4B 索引宽度（`heap_sizes` 位掩码与大表 >65535 行 coded-index 宽度），并用真实编译产出的 `Scripting.Managed.dll`、`Scripting.Editor.dll`、`GameScripts.dll` 以及构造的跨引用/P/Invoke/截断反例全面验证。
