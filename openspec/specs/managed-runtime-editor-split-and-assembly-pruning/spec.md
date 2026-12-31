# managed-runtime-editor-split-and-assembly-pruning Specification

## Purpose
定义引擎托管层纯运行时（`Scripting.Managed.dll`）与编辑器（`Scripting.Editor.dll`）的编译期与物理程序集硬拆分、动态桥接挂接契约，以及独立导出时的可配置程序集/模块剔除规则与三通道静态依赖护栏。

## Requirements

### Requirement: 引擎托管层 Runtime 与 Editor 编译期及物理硬拆分

引擎构建 MUST 产出彼此独立的纯运行时程序集 `Scripting.Managed.dll` 与编辑器程序集 `Scripting.Editor.dll`（单向引用 `Scripting.Managed.dll`）：
- `Scripting.Managed.dll` MUST NOT 包含任何编辑器窗口/服务/面板/探针代码、MUST NOT 引用 `Microsoft.Web.WebView2` NuGet 包、MUST NOT 包含 `imgui_display::*` 或 `cef_webview::*` 绑定类型，且其自身与用户 `GameScripts.dll` 的 `.deps.json` 中均 MUST NOT 出现 `Scripting.Editor` 或 `Microsoft.Web.WebView2`。
- `Scripting.Editor.dll` MUST 承接全部编辑器托管代码、ImGui/CEF 绑定与 `Microsoft.Web.WebView2` 依赖，并仅通过 `IEditorHostBridge` 挂接至 `Host`；`interface-ids.lock`、`binding-methods.lock`（604 槽）与 `CSharpHost` ABI v13 入口表 MUST 保持零破坏性变更。
- 既有 `Samples/*`、`Packages/*` 与外部模板 `Cascaded.Game.csproj`（仅引用纯运行时 `Scripting.Managed.dll`）MUST 保持源码兼容且在编译期无法访问 `Scripting.Editor.dll` 内部或编辑器专属类型。

#### Scenario: 独立播放器零加载编辑器程序集且编辑器缺包 fail-closed
- **WHEN** ① 在无 `Scripting.Editor.dll`、无 `WebView2` 的独立导出目录启动 `CascadedPlayer.exe`（`CASCADED_STANDALONE_PLAYER=1`）；② 在移除 `Scripting.Editor.dll` 后尝试以 `CASCADED_EDITOR=1` 或 `--import-artifacts` 启动编辑器
- **THEN** ① `CascadedPlayer.exe` MUST 正常渲染并干净退出，进程内已加载模块列表含 0 个 `Scripting.Editor.dll` 与 `WebView2*`，且 `Scripting.Managed.dll` 与 `GameScripts.dll` 的 ECMA-335 `AssemblyRef` 与 `.deps.json` 均不含 `Scripting.Editor` 与 `Microsoft.Web.WebView2`；② 缺少 `Scripting.Editor.dll` 的编辑器会话 MUST 以清晰错误诊断非零中止（fail-closed）而非静默降级或空指针崩溃

#### Scenario: 编辑器与全量测试套件通过动态桥接零回归运行
- **WHEN** 在完整 `bin/` 目录（含 `Scripting.Managed.dll` 与 `Scripting.Editor.dll`）运行 `CascadedEditor.exe`、`GPUBackendTester`（含 `TestImGuiBinding`、`TestEditorImGuiShell`、`TestEditorAssetBrowser`、`TestCefWebPanel`、`TestReverseRoutes`）及全部托管测试项目
- **THEN** `Host` 自动挂接 `IEditorHostBridge`，所有编辑器功能、项目管理器、热重载与既有 GPU/托管回归均零回归通过

### Requirement: 导出期开发者可配置程序集/模块剔除规则与 Profile

`EditorProject.json` `"publish"` 节、C# `EditorPublishSettings`、编辑器「发布设置与打包...」弹窗与 `Tools/export_standalone.py` MUST 支持纯加法可选字段 `profile`（`"release"` 默认 | `"development"`）、`excludeAssemblies`（支持精确名与 `*` 通配，禁止 `[`/`]` 字符类）、`includeModules` 与 `excludeModules`（显式 CLI 参数优先覆盖）。独立导出在**任意** `profile` 下均 MUST 强制禁止包含纯编辑器程序集或原生模块（`Scripting.Editor`、`CefWebView`、`IMGUIContext`、`WebView2*`、`ShaderCompilerSlang`、`EditorShaders`、`CascadedEditor`），并禁止将核心运行时 `Scripting.Managed` 或工程主 `gameAssembly` 列入剔除名单。`release` 默认剔除开发/诊断模块（如 `Profiler_Builtin`），`development` 允许显式携带已安装的合法可选诊断模块；显式请求但构建目录中不存在的模块 MUST fail-closed 报错。

#### Scenario: Release 与 Development 导出按规则剔除或保留指定程序集与诊断模块
- **WHEN** 工程 `Game/` 同时产出主程序集与辅助调试程序集 `MyGame.DebugTools.dll`（主程序集无静态引用它），分别以 ① `profile="release"` + `excludeAssemblies=["*.DebugTools"]`；② `profile="development"` + `includeModules=["<已存在的合法诊断模块>"]`；③ 尝试 `includeModules=["Scripting.Editor"]` 或 `excludeAssemblies=["Scripting.Managed"]` 执行导出
- **THEN** ① 导出包剔除 `MyGame.DebugTools.dll` 与所有开发诊断模块且 `--report-json` 准确记录 `prunedAssemblies`；② `development` 包保留指定合法诊断模块并写入 `retainedModules`；③ 试图包含编辑器模块或剔除核心运行时 MUST 在拷贝前以非零退出码显式拒绝

### Requirement: 导出期三通道静态依赖护栏（PE + ECMA-335 + deps.json）

`Tools/export_standalone.py` MUST 在每次独立导出产出分发目录后，使用纯 Python 标准库对所有保留二进制与清单执行三通道静态依赖校验：
1. 原生 PE Import Table（检查所有保留 `.exe`/`.dll` 是否导入被剔除或禁令原生 DLL）；
2. 托管 ECMA-335 CLI 元数据（解析保留托管 `.dll` 的 `Assembly`、`AssemblyRef` 与 `ModuleRef`，拦截对被剔除/禁令程序集的静态引用或 `[DllImport]` P/Invoke，及损坏的 CLR 元数据）；
3. 传递 `*.deps.json` 审计（覆盖 `runtime`、`native`、`runtimeTargets`、`resources` 与 `compile` 全部资产段，拦截对被剔除/禁令程序集或 `Microsoft.Web.WebView2` 的残留声明）。
任一通道检出违规时，导出 MUST 立即 fail-closed 报错并点名具体源程序集与目标被剔除项，且不得留下看似成功的半成品导出目录。

#### Scenario: 主游戏程序集静态引用被剔除程序集或 P/Invoke 禁令 DLL 时导出期阻断
- **WHEN** 构造真实 .NET 编译产物：① `GameScripts.dll` 静态引用 `Helper.Debug.dll`，但导出配置 `excludeAssemblies=["Helper.Debug"]`；② 某保留托管 DLL 通过 `[DllImport("ExcludedNative.dll")]` 引用被剔除原生模块；③ 某 `.deps.json` 残留 `Microsoft.Web.WebView2` 条目或托管 DLL CLR 元数据截断损坏
- **THEN** `Tools/export_standalone.py` MUST 在三种场景下均返回非零退出码并输出点名源/目标的具名错误（`E_EXPORT_DEP_VIOLATION` / `E_EXPORT_BAD_CLR_METADATA`），绝不宣称导出成功
