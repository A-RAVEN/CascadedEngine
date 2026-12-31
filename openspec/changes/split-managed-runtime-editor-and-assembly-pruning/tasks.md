# Tasks: split-managed-runtime-editor-and-assembly-pruning (`PKG-03`)

## 1. CodeGen Split & Pure Runtime Boundary (`Scripting.Managed`)

- [ ] 1.1 [US1] 更新 `Tools/CodeGen/CodeGenMain.cpp`、`Tools/CodeGen/binding_fingerprint.py` 与 `Tools/CodeGen/check_bindings.py`：将 `imgui_display::*` 与 `cef_webview::*` 的 `InterfaceTable` 项拆分输出至 `EngineApi.Editor.Bindings.cs`，将 `EngineApi.Editor.Bindings.cs` 加入 `REGISTRY_PRODUCT_NAMES` 并按 `interface-ids.lock` 实际接口数动态校验拆分表之和；保持 `EngineApi.Bindings.cs` 仅引用运行时绑定类型且保留全部接口 ID 常量；验证 `interface-ids.lock`、`binding-methods.lock`（604 槽）与 ABI v13 指纹零变更。
- [ ] 1.2 [US1] 在 `Scripting/Managed/` 中解除全部反向编辑器依赖：
  - 提取 `IMeshAuthoring` 至 `Scripting/Managed/IMeshAuthoring.cs`（保持 `namespace Scripting.Managed.Editor` 零破坏）；
  - 新增纯运行时 `ViewportInputState` 替代 `GameSession.cs` 与 `ProjectRendering.cs` 对 `SceneViewRect` 的引用，并同步更新 `Test/GameInputTests/Program.cs` 中 `ToNav` 的参数类型；
  - 新增 `EditorHostBridge.cs`（`internal interface IEditorHostBridge` + `Host.EnsureEditorBridgeLoaded`：使用 `AssemblyLoadContext.GetLoadContext(typeof(Host).Assembly)` 与 `Host` 同上下文加载 `Scripting.Editor.dll` 并正确解析其 WebView2 依赖，保持 `CASCADED_STANDALONE_PLAYER=1` 零探测及 `CASCADED_EDITOR=1` 缺包 fail-closed 守卫），重构 `Host.cs`、`Host.WindowProbes.cs`、`GameAssembly.cs` 与 `ResourceProbe.cs` 彻底消除对编辑器类型的静态引用。

## 2. Create `Scripting.Editor.csproj`, Build & SDK Integration

- [ ] 2.1 [US1] 创建 `Scripting/Editor/Scripting.Editor.csproj`（单向引用 `Scripting.Managed.csproj` + `Microsoft.Web.WebView2` 包，并为 `GameInputTests`、`AudioPackageTests`、`GameModuleTests`、`NativeModuleTests` 添加对应 `<InternalsVisibleTo>`），迁入 `Editor/**`、6 个 ImGui/WebView 探针（`ImGuiBindingProbe`、`DockingFrameProbe`、`WebViewPanelProbe`、`AssetBrowserProbe`、`SceneViewSpikeProbe`、`DockingSceneSupport`）、7 个编辑器 `.Bindings.cs`、`EngineApi.Editor.Bindings.cs` 与 `EditorHostBootstrap.cs`；从 `Scripting/Managed/Scripting.Managed.csproj` 移除 `Microsoft.Web.WebView2` 引用并添加 `<InternalsVisibleTo Include="Scripting.Editor" />`。
- [ ] 2.2 [US1,US3] 更新 `build.py`（依次构建 `Scripting.Managed` → `Scripting.Editor` → `Cascaded.Game`，从 `Scripting.Editor.csproj` 解析 WebView2 版本并部署 `Scripting.Editor.dll`/`.deps.json`）、`Tools/stage_engine_sdk.py`（`bin/Scripting.Editor.dll` 落位与审计、`sdk/managed/Scripting.Managed.dll` 纯净校验）、`Tools/check_project_manager.py`（CJK 扫描覆盖 `Scripting/Editor/`）与 4 个引用编辑器内部类型的测试 `.csproj`（`GameInputTests`、`AudioPackageTests`、`GameModuleTests`、`NativeModuleTests`，并确保直接调 `GameAssembly.Load` 的测试已挂接编辑器桥）。

## 3. Export-Time Assembly/Module Pruning & 3-Channel Static Dependency Verifier

- [ ] 3.1 [US2] 扩展 `EditorPublishSettings.cs`（位于 `Scripting/Editor/`）与 `Tools/export_standalone.py` 支持 `profile`（`release` / `development`）、`excludeAssemblies`、`includeModules`、`excludeModules` 及对应 CLI 参数（`--profile`、`--exclude-assembly`、`--include-module`、`--exclude-module`），强制拦截任何试图打包纯编辑器模块或剔除核心运行时的配置，并将保留/剔除程序集与模块及审计结果写入 `--report-json`。
- [ ] 3.2 [US2] 在 `Tools/export_standalone.py` 实现纯 Python 标准库三通道静态依赖审计器（PE Import Table + ECMA-335 CLI 元数据 `Assembly`/`AssemblyRef`/`ModuleRef` 解析器 + `*.deps.json` 传递审计），任何违规引用或损坏元数据立即 fail-closed 报错并清理半成品导出目录；在发布设置弹窗新增 `profile` / `excludeAssemblies` / `includeModules` UI 并同步补齐 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs`。

## 4. Automated Unit/Adversarial Tests, E2E & Dual Gates

- [ ] 4.1 [US1-3] 新增 `Tools/test_export_assembly_pruning.py`（零裸 `assert`，`-O -B` 安全）：使用真实 `Scripting.Managed.dll` / `Scripting.Editor.dll` / `GameScripts.dll` 及真实编译的合成测试 DLL 验证 ① `Scripting.Managed.dll` 与 `GameScripts.dll` 零引用 `Scripting.Editor` 与 `WebView2`；② `excludeAssemblies` 成功剔除未引用调试程序集；③ 主程序集静态引用被剔除程序集或 P/Invoke 被剔除原生 DLL 时被 ECMA-335 审计器拦截；④ `.deps.json` 残留禁令包与截断 CLR 元数据 fail-closed；⑤ `development` 携带合法可选模块与禁令模块强拒止。
- [ ] 4.2 [US1-3] 扩展 `Test/GameInputTests/EditorPublishSettingsTests.cs` 覆盖新增字段序列化/默认值/非法规则校验与 CLI 参数生成；在 `Tools/check_standalone_player.py` 中强化对导出包内零 `Scripting.Editor.dll`、零 `WebView2`（含 `Game/*.deps.json`）及 ECMA-335 静态纯净度断言，并验证无 `Scripting.Editor.dll` 时 `CASCADED_EDITOR=1` fail-closed 拒启。
- [ ] 4.3 [US1-3] 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `check_bindings.py` 53 接口 / 604 槽 / 0 问题），运行全量静默门禁（`CoreTests`、`GameInputTests`、`AudioPackageTests`、`GameModuleTests`、`NativeModuleTests`、`test_export_pruning.py`、`test_export_assembly_pruning.py`、`check_interface_encapsulation.py` 双配置、`GPUBackendTester` 含 `TestReverseRoutes`/`TestImGuiBinding`/`TestEditorImGuiShell`/`TestCefWebPanel`、`check_project_manager.py`、`check_standalone_player.py`、`check_external_project.py`、`check_editor_launcher.py` 双配置）与真桌面 `--interactive` 双门禁，整理证据后归档。
