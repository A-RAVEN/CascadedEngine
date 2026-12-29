## 1. 窗口鼠标跳变计数与独立窗口 UI 指针/`Esc` 路由

- [x] 1.1 [US2] 在 `WindowSystem/private/Window_Impl.h` 与 `WindowSystem/private/Window_Impl.cpp` 中增加 `mouseButtons_` 状态数组，在 `DispatchInput` 中处理 `InputSource::Mouse && InputKind::Button` 读取 `event.key`（非 `event.physicalKey`）并在失焦时清零，通过既有 `GetKeyTransitionCount(InputSource::Mouse, button)` 暴露鼠标按键边沿计数（零公开接口签名变更、零 CodeGen 指纹变动）。
- [x] 1.2 [US2] 在 `Scripting/Managed/GameSession.cs` 中实现维度无关的 `SampleStandaloneWindowNavigation(IWindow surface, double deltaSeconds)`，按 Win32 1:1 物理客户区坐标（不乘 `GetDpiScale()`）精确采样焦点、悬停坐标、左键按住与单帧快点边沿、`Esc`（`CancelPressed`）及 `deltaSeconds`。
- [x] 1.3 [US2] 在 `Scripting/Managed/Host.cs`、`GameSession.cs`、`CSharpHost.cpp` 与 `WindowSystem/header/CAWindow/IWindowEnumeration.h` 中接通独立播放器单主窗口模式（`CASCADED_STANDALONE_PLAYER=1`）：在 `Host.cs` 守卫 `UserScript.OnEngineReady` 防止弹 `320x240` 测试窗，`CSharpHost` 仅在独立播放器模式将 `IWindow` 设为目标类型表，`GameSession.EnsureStandaloneWindow` 经 `IWindowSystem::NewWindow` 建单主窗（带有效弱句柄 Token、零额外弹出窗），按可选 `CASCADED_PLAYER_SCENE` 加载初始场景并向 `OnUpdate` 提供 `PlayLifetime`，同时为独立播放器主窗与编辑器「模式:独立窗」试玩窗透传 `SampleStandaloneWindowNavigation` 至 `GameSession.Render`（并修复最小化/恢复瞬态 `Failed/Acquire` 与 `GetWindowMinimized` 守卫）。
- [x] 1.4 [P] [US2] 在 `Test/GameInputTests` 中补充独立窗口 `StandaloneWindowNavigationTracker` 单元测试（覆盖单帧快点、拖拽保持、失焦清零、`Esc` 边沿与 DPI/像素坐标映射）。

## 2. 精简原生独立游戏宿主 `Player/CascadedPlayer.exe`

- [x] 2.1 [US1] 新增 `Player/CMakeLists.txt`、`Player/GpuExports.cpp`、`Player/gpu_exports.def` 并在根 `CMakeLists.txt` 注册 `add_subdirectory("Player")`，仅链接核心运行时模块并依赖 `PresentationShaderLibraries`，严禁链接或依赖 `IMGUI`、`IMGUIContext`、`CefWebView`、`ShaderCompilerSlang`、`EditorShaderLibraries` 或任何可选玩法包。
- [x] 2.2 [US1] 实现 `Player/Main.cpp`：支持同目录 `PlayerManifest.json` 零参自动发现与 `--manifest`/`--project`/`--scene`/`--assembly`/`--backend`/`--width`/`--height`/`--headless`/`--screenshot`/`--help` 参数覆盖及严格路径越界/负向参数校验。
- [x] 2.3 [US1] 在 `Player/Main.cpp` 中装配最小模块集合（`ThreadManager`、目标后端、`WindowSystem`、`IOManager_FS`、`CAGeneralReourceSystem`、`CSharpHost`，不调用 `CascadedTemp::Root()`），挂载 `PresentationShaders`（`"Presentation"`）与项目预编译 `.shLib`（`"Project"`），实现主循环窗口缩放、最小化休眠节流、无头帧预算、基于 `CRenderBackend::Readback(ImageHandle(surface), pixels)` 的 `--screenshot` PNG 写出、严格 Tick 返回值检查与有序关停（释放 `PlayLifetime`、`WaitIdle`、`CSharpHost::Shutdown`）。

## 3. 自包含导出工具与编辑器菜单入口（基于 `ASSET-05a` 纯净 `CAAssets/`）

- [x] 3.1 [US3] 新增 `Tools/export_standalone.py`：兼容有/无 `EditorProject.json` 工程（如 `TwoPass2D` 回退 `render-fixtures/<name>/GameScripts.dll` 且允许空 `defaultScene`），通过本地 PE 传递依赖闭包自动收集 `CascadedPlayer.exe` 与最小引擎运行库（含 `fmt`/`fmtd`、`glfw3`、`nethost`、`D3D12MArd`/`D3D12MAd`、`DirectXTex`）、`Scripting.Managed.dll` + `runtimeconfig.json`（不复制 `Scripting.Managed.deps.json`）、`PresentationShaders/` + 旁路 `PresentationShaders.shader-manifests/`、`<export>/Game/GameScripts.dll` + `GameScripts.deps.json` 及实际引用的可选包 DLL，**原样复制工程 `CAAssets/` 与旁路 `CAAssets.shader-manifests/`**（仅按 `--backend` 过滤未选后端，零接触 `CAResources/`），生成仅声明 `assetRoot` 的 `PlayerManifest.json` 并强制断言导出目录零 `CAResources/`、零编辑器/CEF/ImGui/WebView2 与零源文件污染。
- [x] 3.2 [US3] 核验剥离 `WebView2` / `CEF` 后 `Scripting.Managed.dll` 在独立播放器中零 `FileNotFoundException`（导出目录剥离 `WebView2Loader.dll`/`Microsoft.Web.WebView2.*`/`CefWebView.dll`/`Scripting.Managed.deps.json` 后双工程双后端正常启动渲染）。
- [x] 3.3 [US3] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `文件` 菜单新增 `导出独立游戏` 入口，后台异步调用 `Tools/export_standalone.py`（防重入、不阻塞主线程、不改写编辑文档），将导出摘要或错误诊断输出至 Console。

## 4. 双门禁端到端验收与治理复核

- [x] 4.1 [US4] 新增 `Tools/check_standalone_player.py`：实现纯净环境静默门禁（自动化导出 `Samples/TwoPass2D` 与 `Samples/PhysicsSandbox3D` 到脱离仓库的临时目录，校验零编辑器/CEF/ImGui/WebView2 污染、2D 零可选包泄漏、负向参数拦截、双后端零参 `--headless` 清洁退出与首帧像素非空白读回）。
- [x] 4.2 [US4] 在 `Tools/check_standalone_player.py` 中实现真桌面 `--interactive --backends vulkan d3d12` 门禁：对脱离仓库的导出目录零参启动 `CascadedPlayer.exe`，用真前台 `SendInput` + 截图读回验证窗口缩放/最小化恢复、`WASD + Space` 移动与 HUD 实时刷新、点击 HUD「菜单」与 `Esc` 暂停菜单及滑条拖动（实测 `主音量 100% → 30%`，`sliderDiff=8.13`）、`WM_CLOSE` 干净退出，并验证锁屏返回 `ENVIRONMENT_BLOCKED`（退出码 3）；同步通过编辑器 `check_editor_launcher.py --interactive` 复验无回归。
- [x] 4.3 [US1][US2][US3][US4] 全量编译验证与回归修复：通过项目构建脚本完成 `RelWithDebInfo` 与 `Debug` 双配置构建（`python build.py`），复跑 `CoreTests`、`GameInputTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`EcsGameTests`、`GPUBackendTester --test TestPhysicsSandbox3D`（Vulkan & D3D12）、`check_interface_encapsulation.py`（双配置）、`check_assets.py`（全部 5 示例）、`check_editor_launcher.py`（双配置静默 + `--interactive`）与 `check_standalone_player.py`（双配置静默 + `--interactive`），逐项查看关键态截图全部通过且无回归。
