## Context

CascadedEngine 已通过 `3D-15` 交付独立编辑器启动器 `CascadedEditor.exe`，并通过 `ED-04`/`AUD-01`/`UI-01` 在停靠式 `Game` 视口跑通了 3D 物理沙盒、音效引擎与 RmlUi 运行时界面。但当前仍存在两个结构性缺口：

1. **无独立游戏运行时与打包导出**：引擎仅有 `CascadedEditor.exe`（强耦合 `IMGUI`、`IMGUIContext`、`CefWebView`、`EditorShaders` 与 `EditorService`）和 `GPUBackendTester.exe`（测试宿主），没有脱离编辑器即可双击运行的纯净独立播放器，也没有将工程运行库、可选包与资产组装为便携发布目录的导出管线。
2. **原生独立窗口缺少 UI 指针/`Esc` 路由**：`Host.cs` 在非停靠路径调用 `session.Render(s_renderBackend, window, ...)` 时未构造 `SceneViewRect`（传 `default`），同时 `WindowImpl::GetKeyTransitionCount` 目前仅记录 `InputSource::Keyboard`，尚未记录 `InputSource::Mouse` 按键边沿。这导致独立游戏主窗和编辑器「模式:独立窗」试玩窗内无法点击 RuntimeUI 按钮、拖动滑条或按 `Esc` 打开暂停菜单。

## Goals / Non-Goals

**Goals:**
- 构建项目无关、维度无关（2D/3D 通用）的轻量原生独立游戏宿主 `Player/CascadedPlayer.exe`，零链接/零加载 ImGui、CEF、WebView2、EditorShaders 与编辑器服务。
- 支持 `PlayerManifest.json` 零参双击启动，以及 `--manifest` / `--project` / `--scene` / `--assembly` / `--backend` / `--width` / `--height` / `--headless` / `--help` 命令行覆盖。
- 复用既有 `IWindow` / `IWindowSystem` / `IShaderLibraryMounts` / `IScriptHost` / `GameSession` 公开契约，实现单主窗口渲染、缩放/最大化/最小化挂起、有序关停以及原生独立窗口的玩法与 UI 指针/`Esc` 输入路由（零公开头签名变更、零 CodeGen 绑定指纹变动）。
- 提供 `Tools/export_standalone.py` 一键自包含导出工具与编辑器 `文件 → 导出独立游戏` 菜单入口，按项目实际构建产物按需携带可选包（`PhysicsSandbox3D` 携带 `Jolt`/`Audio`/`RuntimeUI`，`TwoPass2D` 零携带），并将运行时资产统一收敛至单一 `CAAssets/` 目录（零 `CAResources/`、零原始 `.wav`/`.cs`/`.slang`/`.meta` 源文件）。
- 建立覆盖 2D 与 3D 示例、双后端（Vulkan / D3D12）、静默门禁与真桌面 `SendInput` 交互门禁的端到端验收工具 `Tools/check_standalone_player.py`。

**Non-Goals:**
- 不做跨平台导出或安装包制作（MSI/NSIS）；首版聚焦 Windows x64 便携式自包含目录。
- 不做 `.pak` 归档打包、加密或资源树摇；导出目录保留单一直观可读的运行时 `CAAssets/` 目录（不含 `CAResources/`）。
- 不打包 `.NET` Self-Contained Runtime（沿用目标机已装 `.NET 8` 运行时），不在独立播放器中运行 Slang 实时编译或 C# 源码编译。
- 不在引擎默认构建或 `CascadedPlayer.exe` 中引入任何可选包（`Jolt`/`Audio`/`RuntimeUI`）的编译或链接依赖。

## Decisions

### D1. 独立原生宿主 `Player/CascadedPlayer.exe` 与最小模块装配
- **决策**：在根 `CMakeLists.txt` 注册 `add_subdirectory("Player")` 产出 `CascadedPlayer.exe`。`Player/CMakeLists.txt` 仅链接 `CACore`、`ProfilerRuntime`、`ThreadManager_Interface`、`Rendering`、`CAGeneralReourceSystem_Interface`、`WindowSystem_Interface`、`IOManager`、`ScriptHost`（及可选 `CA_WITH_TRACY`），复用 `GpuExports.cpp` / `gpu_exports.def` 声明独显优先，仅依赖 `ThreadManager`、`VulkanRenderBackend`、`D3D12RenderBackend`、`WindowSystem`、`IOManager_FS`、`CAGeneralReourceSystem`、`CSharpHost`、`PresentationShaderLibraries`。
- **运行时模块加载**：只加载 `ThreadManager`、目标后端（`VulkanRenderBackend` 或 `D3D12RenderBackend`）、`WindowSystem`、`IOManager_FS`、`CAGeneralReourceSystem`、`CSharpHost`；绝不加载 `CefWebView`、`IMGUIContext`、`ShaderCompilerSlang`。
- **着色器挂载**：仅通过 `IShaderLibraryMounts::MountShaderLibrary` 挂载：
  1. `"Presentation"` ← `<exeDir>/PresentationShaders/{Vulkan,D3D12}ShaderLibrary.shLib`（`ProjectRendering.cs` 已有 `"Editor"` 缺席时自动回落 `"Presentation::Shaders/ViewportCopy"` 的现成逻辑）；
  2. `"Project"` ← `<assetRoot>/{Vulkan,D3D12}ShaderLibrary.shLib`（若存在；空工程允许无项目着色器库）。
- **替代方案**：给 `CascadedEditor.exe` 加 `--player` 模式。放弃原因：仍会静态链接 `IMGUI`/`IMGUIContext` 并把编辑器二进制与依赖带入发布目录，违背发布体积精简与零编辑器耦合目标。

### D2. `PlayerManifest.json` 零参双击启动与路径解析
- **决策**：独立播放器启动解析优先级为：**命令行参数 > `--manifest <file>` / 同目录 `PlayerManifest.json` > `--project <dir>` 下的 `EditorProject.json`**。
- **清单格式**（UTF-8 JSON，全部路径均相对清单所在目录，严禁越界逃逸；发布态仅声明**唯一**运行时资产根目录 `assetRoot`）：
  ```json
  {
    "schemaVersion": 1,
    "projectName": "PhysicsSandbox3D",
    "defaultScene": "Scenes/Sandbox.scene",
    "defaultBackend": "vulkan",
    "gameAssembly": "Game/GameScripts.dll",
    "assetRoot": "CAAssets",
    "windowWidth": 1280,
    "windowHeight": 720
  }
  ```
- **零参体验**：在导出目录直接双击或无参执行 `CascadedPlayer.exe` 时自动加载同目录 `PlayerManifest.json`（场景、UI、Audio Cue 与预编译产物均统一从 `assetRoot` 解析）；开发态传入 `--project <dir>` 直接运行未导出工程时，则自动以 `<project>/CAResources` 为源根、`<project>/CAAssets` 为产物根兼容调试。若既无清单又未传 `--project`，打印清晰用法并以非零退出码终止。
- **无头自检**：`--headless <frames>` 以隐藏窗口模式运行 N 帧（可选 `--screenshot <pngPath>` 在最后一帧离屏或呈现前读回校验，供静默验收使用），退出码 0。

### D3. 单主窗口试玩会话与单一运行时资产根（`CASCADED_STANDALONE_PLAYER=1`）
- **决策**：`CascadedPlayer.exe` 设置环境配置（`CASCADED_STANDALONE_PLAYER=1`、`CASCADED_PLAYER_ASSET_ROOT`、`CASCADED_PLAYER_SCENE`、`CASCADED_GAME_ASSEMBLY`）并把主窗口 `window` 登记为默认 `IWindow` 实例。在前置 `ASSET-05a`（`separate-source-resources-and-runtime-assets`）完成后，无论开发态 `--project <dir>` 还是导出发布包零参启动，运行时都**唯一只读 `CAAssets/`**，绝不触碰 `CAResources/`。
- **托管侧会话衔接（`Host.cs` + `GameSession.cs`）**：
  - 独立播放器模式下，`EditorService.Enabled == false`，`Host` 在首帧按 `CASCADED_PLAYER_ASSET_ROOT` + `CASCADED_PLAYER_SCENE` 通过 `SceneCodec.Load` 激活 `SceneRuntime.Active`（`ContentRoot = assetRoot`），并在每帧 `GameAssembly.Update(update)` 时将 `update.Play` 设为 `s_gameSession.Lifetime`（与编辑器 Play 会话语义完全同构，因此 `PhysicsSandbox3D`、`TwoPass2D`、`Empty` 等项目脚本零改动即可自动进入完整试玩态）。
  - `GameSession.GetPresentationWindow` 在独立播放器模式下**直接复用宿主主窗 `s_window`**（不调用 `NewWindow` 另弹第二窗口），并将输入路由直接绑定至 `s_window`；窗口最小化时挂起渲染与休眠节流（不触发无效交换链提交），用户点关闭按钮或 `Alt+F4` 时有序释放 `PlayLifetime`（清理 Jolt/Audio/RuntimeUI）、等待 GPU 空闲并退出 `CSharpHost`。

### D4. 原生独立窗口的指针与 `Esc` 路由（同时覆盖独立播放器与编辑器「模式:独立窗」）
- **决策**：不新增任何 C++/C# 绑定方法，零 CodeGen 指纹变动：
  1. 在 `WindowSystem/private/Window_Impl.h` / `Window_Impl.cpp` 中增加 `std::array<ButtonTransitions, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtons_{}`，在 `DispatchInput` 中处理 `InputSource::Mouse && InputKind::Button`（含失焦清零），并在 `GetKeyTransitionCount(int source, int key)` 中响应 `source == static_cast<int>(InputSource::Mouse)`。这补齐了 `IWindow::GetKeyTransitionCount` 原本就接受 `source` 参数的既有契约。
  2. 在 `GameSession.cs` 中实现维度无关的 `SampleStandaloneWindowNavigation(IWindow surface, double deltaSeconds)`：
     - 读取 `surface.GetWindowFocus()`、`surface.GetWindowSize()`、`surface.GetMouseX()`、`surface.GetMouseY()`；
     - 用与 `GameInput.ButtonChannel` 同构的边沿状态机读取 `GetKeyTransitionCount(Mouse=2, Left=0 / Right=1 / Middle=2)` 与 `GetKeyTransitionCount(Keyboard=1, Escape=256)`，精确产出 `LeftPressed` / `LeftDown` / `LeftReleased`（包含单帧快点不丢失抬起边沿）与 `CancelPressed`（`Esc` 边沿）；
     - 将逻辑鼠标坐标换算至窗口渲染像素空间并填入 `SceneViewRect`（`ViewportNavFlags.Hovered | Focused | Left* | CancelPressed`），传入 `session.Render(backend, window, offscreen, navigation)`。
  3. 当 `CascadedPlayer.exe` 主窗或编辑器「模式:独立窗」试玩窗运行时，同一份 `SampleStandaloneWindowNavigation` 自动生效，一举打通独立播放器与编辑器独立试玩窗内的 RuntimeUI 鼠标点击、滑条拖动与 `Esc` 暂停菜单。

### D5. 自包含导出工具 `Tools/export_standalone.py` 与编辑器菜单入口
- **导出流程**：
  1. 校验工程目录、`EditorProject.json`、`CAResources/` 与目标构建配置（默认 `RelWithDebInfo`，可选 `Debug`），必要时支持 `--build-project` 触发项目构建脚本；
  2. 预导入音频资产（若工程输出目录包含 `Cascaded.Audio.dll` 与 `CAResources/Audio/` 且存在未导入/过期的 `.wav/.ogg/.mp3/.flac`，调用音频导入确保导出包内 `CAAssets/Audio/*.aud` 完整就绪，无需首次运行再写盘）；
  3. 复制 `CascadedPlayer.exe`、最小引擎原生/托管运行库（`ThreadManager.dll`、`WindowSystem.dll`、`IOManager_FS.dll`、`CAGeneralReourceSystem.dll`、`CSharpHost.dll`、所选后端 DLL、`Scripting.Managed.dll` + `runtimeconfig.json` + 必要非编辑器依赖库、`PresentationShaders/`），**白名单式组装并做黑名单强断言**：导出目录中绝不允许出现 `CascadedEditor.exe`、`CefWebView.dll`、`cef/`、`libcef.dll`、`IMGUI*`、`WebView2*`、`EditorShaders/`、`GPUBackendTester.exe`、`ShaderLibraryCompiler.exe`、`CAResources/`；
  4. 按项目构建输出目录白名单复制 `GameScripts.dll` 及该项目实际依赖的可选包 DLL（`Cascaded.*.dll`、`Cascaded*Native.dll`、`*.deps.json`、`*.runtimeconfig.json`），确保 `TwoPass2D` 导出包零 Jolt/Audio/RuntimeUI 残留，而 `PhysicsSandbox3D` 完整携带三套可选包；
  5. **原样复制 `CAAssets/`（零接触 `CAResources/`、零跨目录拼装）**：
     - 直接复制工程 `CAAssets/`（含 `.scene`、`.cue`、`.rml`、`.rcss`、`.mat`、`.aud`、`.tex`、`.mesh` 与所选后端的 `.shLib` + `.manifest`），仅按 `--backend` 参数过滤掉未选中的另一图形后端 `.shLib`；
     - 导出前调用 `check_assets.py` 规则校验 `CAAssets/` 不含任何纯源文件（`.cs`/`.slang`/`.wav`/`.obj`/`.meta`）；
  6. 写入仅含单一 `"assetRoot": "CAAssets"` 的 `PlayerManifest.json` 并输出导出清单摘要（文件数、总大小、包含后端与可选包列表）。
- **编辑器入口**：在 [ImGuiEditorShell.cs](file:///e:/Projects/CascadedEngine/Scripting/Managed/Editor/ImGuiEditorShell.cs) 的 `文件` 菜单新增 `导出独立游戏`（导出至 `<projectRoot>/Export/<ProjectName>`，在后台任务调用 `Tools/export_standalone.py` 避免阻塞 UI 主线程，进度与成功/失败结果打印至 Console，并防止并发重复导出）。

## Risks / Trade-offs

- **[Risk] `Scripting.Managed.dll` 编译期引用了 `Microsoft.Web.WebView2` 程序集，剥离 WebView2 DLL 后是否会在独立播放器启动期触发 `FileNotFoundException`？** → **Mitigation**：CLR 仅在 JIT 编译实际触及 WebView2 类型的方法时才加载对应程序集；在独立播放器中 `EditorService.Enabled == false`，绝不进入 WebView2 路径。在 `Tools/check_standalone_player.py` 中对**完全剥离 WebView2 与 CEF 的导出目录**执行真进程启动实测，若存在静态类型提前触发则将 WebView2 引用隔离至惰性方法。
- **[Risk] `WindowImpl::GetMouseX()/GetMouseY()` 与 `GetWindowSize()` 在高 DPI（如 125%/150%）屏幕下坐标系是否一致？** → **Mitigation**：`WindowImpl::GetWindowSize` 使用 `glfwGetFramebufferSize` 还是 `glfwGetWindowSize` 需在实施前核对；若存在 DPI 比例差，按 `framebufferWidth / windowWidth` 显式缩放鼠标坐标，并在 `check_standalone_player.py --interactive` 于当前 125% DPI 真机上实测点击 HUD 按钮与拖动滑条位置精度。
- **[Risk] 独立播放器加载外部原生可选包 DLL（如 `CascadedJoltNative.dll`、`CascadedAudioNative.dll`、`CascadedRuntimeUiNative.dll`）时的 DLL 搜索路径。** → **Mitigation**：在 `Game/` 子目录同 `GameScripts.dll` 并排放置（或与 `CascadedPlayer.exe` 同目录/通过 `NativeLibrary.SetDllImportResolver` 或 `GameAssembly` 现有解析链加载），在 `check_standalone_player.py` 中将导出包移至**脱离仓库目录的 `%TEMP%` 独立路径**零参启动验证，确保不偷偷回落读取仓库 `out/` 里的 DLL。
- **[Risk] 导出过程若项目尚未编译 `.shLib` 或 `GameScripts.dll`，容易产出不完整导出包。** → **Mitigation**：`export_standalone.py` 在缺失必需产物（如 `GameScripts.dll` 或所选后端的 `.shLib`）时默认快速报错并给出构建指引，且支持 `--build` 自动调用项目构建脚本。
