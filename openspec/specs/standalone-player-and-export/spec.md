# standalone-player-and-export Specification

## Purpose
定义引擎精简独立游戏宿主 `CascadedPlayer.exe`、`PlayerManifest.json` 零参启动契约、原生独立窗口的玩法与 UI 指针/`Esc` 输入路由、一键自包含导出打包流程（CLI 与编辑器菜单入口）及双门禁验证要求，完成首个产品里程碑的独立游戏发布闭环。

## Requirements

### Requirement: 独立游戏宿主零编辑器耦合与最小运行时启动

引擎默认构建 MUST 产出项目无关、维度无关的独立游戏可执行程序 `CascadedPlayer.exe`，且 MUST NOT 链接或加载 `IMGUI`、`IMGUIContext`、`CefWebView`、`WebView2`、`EditorShaders`、`ShaderCompilerSlang` 或编辑器服务模块，亦 MUST NOT 链接任何可选玩法包（`Jolt`、`Audio`、`RuntimeUI`）。`PlayerManifest.json` MUST 向后兼容支持可选字符串字段 `windowTitle`（缺省或为 null 时回退至 `projectName`）与可选布尔字段 `fullscreen`（缺省 `false`；`--headless` 模式 MUST 忽略全屏以保障静默门禁零抢焦点）。

#### Scenario: 零参读取同目录 PlayerManifest.json 启动

- **WHEN** 用户在导出目录中无参启动 `CascadedPlayer.exe`，且同目录存在有效 `PlayerManifest.json`（含或不含可选 `windowTitle` / `fullscreen`）
- **THEN** 播放器自动解析清单中的 `defaultScene`、`defaultBackend`、`gameAssembly`、`assetRoot`、`windowTitle`（或 `projectName`）、`fullscreen` 与窗口尺寸，创建单个主窗口、挂载 `PresentationShaders` 与单一 `assetRoot` 内的项目预编译着色器库并直接进入试玩渲染，进程内零额外弹出窗、零加载 ImGui/CEF/WebView2 模块；非法类型的 `fullscreen`（如字符串或整数）MUST 在建窗前以非零退出码拒绝

#### Scenario: 命令行参数覆盖与负向输入拦截

- **WHEN** 调用方传入 `--help`、缺失清单且未传 `--project`、传入不存在的场景/程序集路径、传入越界窗口尺寸或非法 `--backend`
- **THEN** `--help` 打印用法并以退出码 0 退出；其余负向输入 MUST 在创建图形设备前输出清晰错误诊断并以非零退出码终止，不崩溃且不残留临时目录或后台进程

#### Scenario: 窗口最小化节流、尺寸变化与干净退出

- **WHEN** 运行中的 `CascadedPlayer.exe` 主窗口被最大化、拖动缩放、最小化挂起后恢复，最后收到关闭请求
- **THEN** 交换链与视口尺寸在缩放后自动同步且无图执行错误；最小化期间挂起提交并保持低 CPU 占用；关闭窗口时有序触发 `PlayLifetime` 释放、GPU `WaitIdle` 与 `CSharpHost::Shutdown`，以退出码 0 干净退出

### Requirement: 原生独立窗口的玩法与 UI 指针/`Esc` 输入路由

`WindowSystem` 与 `GameSession` MUST 使用既有 `IWindow` 公开接口（不破坏既有绑定指纹）为原生独立游戏窗口提供完整的玩法动作与 UI 指针/`Esc` 导航输入，同时覆盖 `CascadedPlayer.exe` 主窗口与编辑器「模式:独立窗」试玩窗口。

#### Scenario: 原生独立窗口的鼠标按键边沿与单帧快点不丢失

- **WHEN** 用户在独立游戏窗口内移动鼠标、点击或单帧内快速按下并释放左键、以及按下 `Esc` 键
- **THEN** `WindowImpl::GetKeyTransitionCount` 分别报告 `InputSource::Mouse` 与 `InputSource::Keyboard` 的精确状态跳变计数，`GameSession` 构造像素坐标对齐的 `SceneViewRect`（含 `Hovered`/`Focused`/`LeftPressed`/`LeftDown`/`LeftReleased`/`CancelPressed`）传入视口渲染；单帧快点不会丢失抬起边沿，窗口失焦时清零按键与鼠标持有状态

#### Scenario: 独立窗口内完整操作 RuntimeUI 暂停菜单与玩法隔离

- **WHEN** 在 `CascadedPlayer.exe` 或编辑器「模式:独立窗」运行 `PhysicsSandbox3D`，玩家先按 `WASD`/`Space` 移动跳跃，再点击 HUD「菜单」按钮或按 `Esc` 打开暂停菜单、拖动音量滑条并点击「继续游戏」
- **THEN** 鼠标点击与滑条拖动精确命中目标 UI 控件（含高 DPI 与缩放后窗口），暂停菜单打开期间游戏模拟与角色输入被隔离且无输入卡死，继续游戏后可立即恢复正常操控

### Requirement: 自包含独立游戏一键导出与严格边界隔离

仓库 MUST 提供 `Tools/export_standalone.py` 导出工具并在编辑器 `文件` 菜单提供对应入口（含快捷「导出独立游戏」与「发布设置与打包...」对话框），能够将任意合规工程导出为脱离仓库源码即可独立运行的自包含目录。`export_standalone.py` MUST 自动读取工程 `EditorProject.json` 可选 `"publish"` 节作为默认发布参数（显式 CLI 参数优先覆盖），并支持 `--prune-assets` / `--no-prune-assets`、`--include-scene`、`--always-include`、`--title`、`--fullscreen` 与 `--report-json` 选项，同时保持不启用裁剪时的既有行为 100% 兼容。

#### Scenario: 导出 3D 物理沙盒采用单一 CAAssets 目录、按需可选包且零编辑器/源文件污染

- **WHEN** 对 `Samples/PhysicsSandbox3D` 执行导出（支持指定 `vulkan`、`d3d12` 或 `all` 后端，无论是否开启 `--prune-assets`）并将导出目录移至脱离仓库的独立路径后零参启动
- **THEN** 导出目录仅包含**单一**运行时资产目录 `CAAssets/`（无 `CAResources/` 目录），内含预编译 `.shLib` + `.manifest`、预导入 `.aud` 产物以及 `.scene`/`.cue`/`.rml`/`.rcss` 运行时描述文件，配套 `CascadedPlayer.exe`、`PlayerManifest.json`（仅声明 `assetRoot`）、最小引擎运行库、`PresentationShaders/`、`GameScripts.dll` 及其实际依赖的可选包（`Jolt`/`Audio`/`RuntimeUI`）；导出目录内 **0 个** `CAResources/`、`AssetArtifacts.json`、`CascadedEditor.exe`、`CefWebView.dll`、`cef/`、`IMGUI*`、`WebView2*`、`EditorShaders/`、`GPUBackendTester.exe`、`.cs`、`.slang`、`.meta` 或原始 `.wav`/`.ogg`/`.mp3`/`.flac` 文件，且音频播放经 `.aud` 无源直通正常工作

#### Scenario: 导出纯 2D 工程零 3D/物理/音效/UI 泄漏

- **WHEN** 对 `Samples/TwoPass2D` 执行导出并脱离仓库零参启动
- **THEN** 导出目录中 **0 个** `Jolt`/`Math3D`/`Audio`/`RuntimeUI` 托管或原生 DLL，且双后端均可无头干净运行退出

#### Scenario: 编辑器文件菜单异步导出与失败诊断

- **WHEN** 开发者在 `CascadedEditor` 中点击 `文件 → 导出独立游戏` 或在 `文件 → 发布设置与打包...` 弹窗中触发打包
- **THEN** 导出在后台执行不阻塞编辑器主线程与渲染帧率并流式上报阶段进度，完成后在弹窗与 Console 输出目标导出路径及裁剪摘要；若工程缺少必需产物或导出失败，在弹窗与 Console 输出可读错误信息且不损坏当前编辑场景文档

### Requirement: 独立播放器双门禁端到端验收

仓库 MUST 提供 `Tools/check_standalone_player.py`，对独立导出与运行时执行静默与真桌面交互双门禁验收。

#### Scenario: 静默无头门禁验证双工程双后端与离线画面

- **WHEN** 在剥离 `CASCADED_*` 环境变量的纯净环境中运行 `Tools/check_standalone_player.py`
- **THEN** 零弹窗、零抢焦点，完成 `Samples/TwoPass2D` 与 `Samples/PhysicsSandbox3D` 的独立目录导出、黑名单污染与可选包隔离校验、负向参数校验、双后端（Vulkan/D3D12）零参 `--headless` 清洁运行以及 `PhysicsSandbox3D` 首帧渲染读回非空白确认

#### Scenario: 真桌面交互门禁验证独立 exe 实机可玩性

- **WHEN** 在已解锁桌面运行 `Tools/check_standalone_player.py --interactive --backends vulkan d3d12`
- **THEN** 对脱离仓库的导出目录零参启动 `CascadedPlayer.exe`，在双后端分别通过真前台 `SendInput` 与截图读回验证窗口缩放/最小化恢复、`WASD + Space` 角色运动与 HUD 状态更新、点击 HUD「菜单」及 `Esc` 切换暂停菜单、音量滑条联动和 `WM_CLOSE` 干净退出；锁屏环境显式返回 `ENVIRONMENT_BLOCKED`（退出码 3）
