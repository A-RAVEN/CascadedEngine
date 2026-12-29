## Why

CascadedEngine 目前已完成 3D 物理沙盒、音效引擎（`AUD-01`）、运行时 GUI（`UI-01`）以及 Unity 风格编辑器工作台与停靠试玩（`ED-01`～`ED-06`），但距离路线图「首个产品里程碑」（导入资源 → 创建并保存场景 → 编写 C# 脚本 → 试玩 → **导出独立游戏**）仍缺少最后一块闭环：项目只能依托 `CascadedEditor.exe`（携 ImGui、CEF、WebView2 与编辑器服务）或 `GPUBackendTester.exe` 运行，尚无法脱离编辑器打包并直接双击启动纯净的独立游戏可执行程序。同时，原生独立窗口（含编辑器「模式:独立窗」试玩窗）尚未将鼠标指针与 `Esc` 边沿路由至 `GameSession` 与 `RuntimeUI`，导致独立窗内无法操作暂停菜单或点击 UI 按钮。

## What Changes

- **独立游戏运行时可执行程序 `CascadedPlayer.exe`（`Player/`）**：
  - 在引擎默认构建中新增轻量、项目无关、维度无关（2D/3D 通用）的原生独立游戏宿主 `CascadedPlayer.exe`，**零链接、零加载** `IMGUI`、`IMGUIContext`、`CefWebView`、`WebView2`、`EditorShaders` 及编辑器服务。
  - 支持读取可执行文件同目录的 `PlayerManifest.json` 实现**零参双击直接启动**（同时保留 `--project` / `--manifest` / `--scene` / `--assembly` / `--backend` / `--width` / `--height` / `--headless` / `--help` 命令行覆盖与负向参数清晰报错）。
  - 仅挂载 `PresentationShaders`（供背缓冲呈现）与项目预编译 `CAAssets/{Vulkan,D3D12}ShaderLibrary.shLib`，在单主窗口内直接渲染 `ViewportPurpose.Game` 画面并支持窗口缩放、最大化、最小化挂起节流与有序关停（零额外弹出窗）。
- **托管独立试玩会话与原生独立窗口指针/`Esc` 路由（`WindowSystem/` + `Scripting/Managed/`）**：
  - 在 `WindowImpl::GetKeyTransitionCount` 中补齐既有 `InputSource::Mouse` 鼠标按键边沿计数（零公开接口签名变更、零 CodeGen 变动），并在失焦时清零按键与鼠标持有状态。
  - 在 `Scripting/Managed/Host.cs` 与 `GameSession.cs` 中新增独立播放器模式（`CASCADED_STANDALONE_PLAYER=1`）：直接使用主窗口 `s_window` 呈现、加载初始 `.scene` 并向 `OnUpdate` 提供 `PlayLifetime`（使 `PhysicsSandbox3D` 等项目脚本零修改即可自动进入完整试玩态）。
  - 为原生独立游戏窗口（同时覆盖 `CascadedPlayer.exe` 主窗与编辑器「模式:独立窗」试玩窗）构建基于现有 `IWindow` 公开接口的 `SceneViewRect` 指针位置、左右中键按/抬/单帧快点与 `Esc`（`CancelPressed`）边沿路由，彻底打通独立窗内 `RuntimeUI` 按钮点击、滑条拖动与 `Esc` 暂停菜单。
- **一键导出打包工具与编辑器菜单入口（`Tools/export_standalone.py` + `ImGuiEditorShell.cs`，基于前置 `ASSET-05a` 严格分离后的纯净 `CAAssets/`）**：
  - 由于前置变更 `separate-source-resources-and-runtime-assets`（`ASSET-05a`）已将全部引擎运行时文件（`.shLib`、`.aud`、`.tex`、`.mesh`、`.scene`、`.cue`、`.rml`、`.rcss`、`.mat`）归位至 `CAAssets/` 且将纯源文件（`.cs`、`.slang`、`.wav` 等）隔离在 `CAResources/`，导出打包只需**原样复制 `CAAssets/`**（仅按所选后端过滤另一后端的 `.shLib`），**彻底零接触 `CAResources/`、零跨目录合并搬运**。
  - 新增自包含导出工具 `Tools/export_standalone.py`：读取工程 `EditorProject.json`，打包 `CascadedPlayer.exe`、最小原生/托管引擎运行库、`PresentationShaders/`、项目构建产物 `GameScripts.dll` 及其实际依赖的可选包（如 `PhysicsSandbox3D` 按需携带 `Jolt`/`Audio`/`RuntimeUI`，`TwoPass2D` **零携带**任何 3D/物理/音效/UI DLL）、原样 `CAAssets/` 与生成的 `PlayerManifest.json`，**严格排除** `CAResources/`、`CascadedEditor.exe`、`CefWebView.dll`、`cef/`、`IMGUI*`、`WebView2*`、`EditorShaders/`、`GPUBackendTester.exe`、`.pdb`/`.ilk`。
  - 在编辑器主菜单 **`文件 → 导出独立游戏`** 接入一键导出入口（异步不阻塞主线程，导出结果路径或错误诊断输出至 Console，不改写编辑文档）。
- **端到端双门禁验收（`Tools/check_standalone_player.py`）**：
  - 静默门禁：自动化导出 `Samples/TwoPass2D` 与 `Samples/PhysicsSandbox3D` 到临时目录，校验零编辑器/CEF/ImGui 污染、2D 零可选包泄漏、双后端（Vulkan / D3D12）零参清单启动与 `--headless` 清洁退出、离线 GPU 像素读回非空白（含 3D 场景与 RuntimeUI HUD）及负向清单/缺文件拦截。
  - 真实桌面交互门禁（`--interactive --backends vulkan d3d12`）：脱离仓库源码目录零参启动导出的 `CascadedPlayer.exe`，以真前台 `SendInput` 验证缩放/最小化恢复、`WASD + Space` 角色移动与 HUD 状态切换、点击 HUD「菜单」与按 `Esc` 弹出暂停菜单并拖动音量滑条、`WM_CLOSE` 干净退出与关键帧截图目检；并同步验证编辑器「模式:独立窗」的指针/`Esc` 交互。

## Capabilities

### New Capabilities
- `standalone-player-and-export`: 独立游戏原生运行时 `CascadedPlayer.exe`、`PlayerManifest.json` 零参启动、原生独立窗口的玩法与 UI 指针/`Esc` 输入路由、自包含一键导出打包（CLI + 编辑器菜单）与双门禁验收。

### Modified Capabilities
<!-- 现有能力无破坏性契约变更；`WindowImpl::GetKeyTransitionCount` 仅补齐已定义 `InputSource::Mouse` 的枚举分支，`editor-workbench-chrome` 文件菜单项为纯加法导出动作，不改变既有场景生命周期或菜单行为。 -->

## Non-goals

- 不在本变更中实现跨平台（Linux/macOS/Android）导出或安装包制作（MSI/NSIS）；首版聚焦 Windows x64 便携式自包含目录发布。
- 不在本变更中引入二进制打包归档（`.pak` / 加密压缩包）或资源裁剪树摇（Tree-shaking）；导出目录使用单一可读的运行时 `CAAssets/` 目录（零 `CAResources/`），归档压缩留待后续发布优化按需立项。
- 不在本变更中打包离线 `.NET` Self-Contained Runtime（首版沿用机器已安装的 `.NET 8` 运行时与 `hostfxr`）；也不在独立播放器中内嵌运行时 Slang 实时编译或 C# 源码热重编。
- 不修改根引擎对可选包（`Packages/Jolt`、`Packages/Audio`、`Packages/RuntimeUI`）的零耦合约束，`CascadedPlayer.exe` 自身不静态或动态链接任何可选包。

## Impact

- **新增目录与工具**：`Player/CMakeLists.txt`、`Player/Main.cpp`、`Player/GpuExports.cpp`、`Player/gpu_exports.def`、`Tools/export_standalone.py`、`Tools/check_standalone_player.py`。
- **引擎侧最小改动**：
  - `CMakeLists.txt`：注册 `add_subdirectory("Player")`。
  - `WindowSystem/private/Window_Impl.h`、`WindowSystem/private/Window_Impl.cpp`：在 `WindowImpl` 中维护 `mouseButtons_` 并响应 `GetKeyTransitionCount(InputSource::Mouse, button)`（不改 `IWindow` 公开头与 CodeGen 绑定指纹）。
  - `Scripting/Managed/GameSession.cs`、`Scripting/Managed/Host.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`：独立播放器单窗模式、原生独立窗口 `SceneViewRect` 指针/`Esc` 采样、以及编辑器「文件 → 导出独立游戏」菜单项。
  - 前置依赖：`separate-source-resources-and-runtime-assets`（`ASSET-05a`），确保所有运行时资产已在 `CAAssets/` 就位。
- **测试与文档**：更新 `docs/ROADMAP.md`（阶段 7 `PKG-01`），新增 `GameInputTests` 独立窗口导航单测与 `Tools/check_standalone_player.py` 双门禁校验。
