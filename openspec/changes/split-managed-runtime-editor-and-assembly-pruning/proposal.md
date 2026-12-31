# Proposal: Managed Runtime/Editor Split & Export-Time Assembly Pruning (`PKG-03`)

## Why

1. **C++ 侧已实现独立播放器纯净隔离，但 C# 侧仍为单体程序集**：当前 `CascadedPlayer.exe`（C++）已零链接 `IMGUIContext`、`CefWebView`、`WebView2` 与 `ShaderCompilerSlang`，但托管层将运行期核心（`Host`、`GameSession`、`Scene`、`Assets`）与全部编辑器代码（`Scripting/Managed/Editor/`、6 个 ImGui/WebView 探针、`IImGui`/`ICefPanel` 绑定及 `Microsoft.Web.WebView2` NuGet 包）混编进同一个 `Scripting.Managed.dll`。结果导致：
   - 独立发布包仍携带全部编辑器托管类型，仅靠“运行期不调用”做软隔离；
   - `GameScripts.deps.json` 与 `Scripting.Managed.deps.json` 传递泄漏 `Microsoft.Web.WebView2` / `WebView2Loader.dll` 引用；
   - 后续接入可装卸性能采集器（`P4`/`P5`）的编辑器薄控制面板或未来项目级编辑器插件时，缺乏单向依赖的独立编辑器程序集边界。
2. **独立发布需要开发者可配置的程序集/模块级剔除与静态引用护栏**：在 `PKG-02` 解决运行时资产引用闭包裁剪后，开发者仍需要在“开发剖析包（可按需携带如 `Profiler_Builtin` 或调试工具程序集）”与“正式发布包（剔除编辑器、诊断模块与自定义调试/作弊程序集）”之间按规则控制程序集与模块清单，并在导出期以静态依赖反查兜底，避免类似 IL 字节码裁剪带来的运行时 `FileNotFoundException` / `MissingMethodException`。

## What Changes

- **US1 · 引擎托管层 Runtime / Editor 硬拆分**：
  - `Scripting/Managed/Scripting.Managed.csproj` 精简为**纯运行时托管程序集**（移除 `Editor/**`、6 个编辑器/ImGui/WebView 探针、7 个 `imgui_display__*`/`cef_webview__*` 绑定文件及 `Microsoft.Web.WebView2` 包引用；保留 `IMeshAuthoring` 在原命名空间确保游戏工程零破坏；用纯运行时 `ViewportInputState` 替代 `GameSession`/`ProjectRendering` 对 `SceneViewRect` 的依赖；通过 `IEditorHostBridge` 反转 `Host`/`GameAssembly`/`ResourceProbe` 指向编辑器的引用）。
  - 新增 `Scripting/Editor/Scripting.Editor.csproj`（单向引用 `Scripting.Managed.csproj`，承接 `Editor/**`、6 个探针、7 个编辑器绑定文件与 `Microsoft.Web.WebView2`）；`CodeGen` 拆分 `EngineApi.Bindings.cs` 与 `EngineApi.Editor.Bindings.cs`，**零修改 `interface-ids.lock`、`binding-methods.lock`（维持 604 槽）与 ABI v13 指纹**。
  - `Host` 在非 `CASCADED_STANDALONE_PLAYER=1` 且同目录存在 `Scripting.Editor.dll` 时按需动态挂接编辑器桥接；当 `CASCADED_EDITOR=1` 或 `--import-artifacts` 启用而缺少 `Scripting.Editor.dll` 时 fail-closed 报错。同步更新 `build.py`、`Tools/stage_engine_sdk.py` 与 4 个引用编辑器内部类型的测试 `.csproj`。
- **US2 · 导出期可配置程序集/模块剔除规则与三通道静态依赖护栏**：
  - 在 `EditorProject.json` `"publish"` 节与 `EditorPublishSettings` / 编辑器「发布设置与打包...」弹窗 / `Tools/export_standalone.py` 中纯加法扩展：`profile`（`"release"` 默认 | `"development"`）、`excludeAssemblies`（支持精确名与 `*` 通配）、`includeModules` 与 `excludeModules`（CLI 参数优先覆盖）。
  - 独立导出在任何 profile 下均强制禁止包含纯编辑器模块（`Scripting.Editor`、`CefWebView`、`IMGUIContext`、`WebView2`、`ShaderCompilerSlang`）；`release` 默认剔除开发/诊断模块（如 `Profiler_Builtin`），`development` 或显式 `--include-module` 可按需携带已安装的诊断模块。
  - 在 `Tools/export_standalone.py` 内置纯 Python 标准库三通道静态依赖校验器（原生 PE Import Table + 托管 ECMA-335 CLI 元数据 `AssemblyRef`/`ModuleRef` + 传递 `.deps.json` 审计），任一保留二进制或清单引用被剔除程序集/模块或含损坏 CLI 元数据时导出期立即 fail-closed 报错并点名引用链。
- **US3 · 自动化单测、SDK 同步与双门禁回归**：
  - 新增纯离线单元与对抗测试覆盖运行时/编辑器硬隔离、ECMA-335 `AssemblyRef`/`ModuleRef` 与 `.deps.json` 拦截、publish profile/剔除规则优先级与 C# 序列化往返，并确保 `check_standalone_player.py`、`check_external_project.py`、`check_project_manager.py`、`check_editor_launcher.py` 双门禁全绿。

## Non-Goals

- 不引入 .NET IL Trimmer / 字节码级类方法裁剪（避免反射/序列化运行期崩溃）。
- 不发明 Unity 式 `.asmdef` 或特殊目录魔法（用户工程继续沿用标准 MSBuild `.csproj`，默认 `Cascaded.Game.csproj` 仅引用纯运行时 `Scripting.Managed.dll`）。
- 不改变 `CSharpHost` 6 个 `[UnmanagedCallersOnly]` 原生入口签名、ABI v13 或任何绑定锁槽位。

## Capabilities

### New Capabilities

- `managed-runtime-editor-split-and-assembly-pruning` — 引擎托管层 Runtime/Editor 硬拆分、动态挂接契约与导出期可配置程序集/模块剔除及三通道静态依赖护栏。

### Modified Capabilities

- `editor-publish-settings-and-pruning` — 扩展 `EditorProject.json` `"publish"` 节、编辑器弹窗与 `export_standalone.py` 的 `profile` / `excludeAssemblies` / `includeModules` / `excludeModules` 与静态依赖审计报告。

## Impact

- 涉及 `Tools/CodeGen/CodeGenMain.cpp`、`Tools/CodeGen/check_bindings.py`、`build.py`、`Scripting/Managed/**`、新增 `Scripting/Editor/Scripting.Editor.csproj`、`Tools/stage_engine_sdk.py`、`Tools/export_standalone.py`、`Tools/check_standalone_player.py`、`Tools/check_project_manager.py`、`IMGUIContext/IMGUIContext.cpp`（新增弹窗中文字形）与 4 个 C# 测试 `.csproj`。
- 外部工程模板（`Templates/*`）、可选包（`Packages/*`）与既有 `Samples/*` 游戏代码保持 100% 源码兼容，且 `GameScripts.deps.json` 中的 `Microsoft.Web.WebView2` 传递泄漏将被彻底消除。
