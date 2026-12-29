# PKG-01 (`add-standalone-player-and-export`) 验收证据

日期：2026-12-29

## 1. 交付摘要

- **独立游戏宿主 `Player/CascadedPlayer.exe`**：新增 `Player/CMakeLists.txt`、`Player/GpuExports.cpp`、`Player/gpu_exports.def`、`Player/Main.cpp` 并在根 `CMakeLists.txt` 注册。零链接/零加载 `IMGUI`、`IMGUIContext`、`CefWebView`、`WebView2`、`EditorShaders`、`ShaderCompilerSlang` 或任何可选玩法包。支持同目录 `PlayerManifest.json` 零参启动、完整 CLI 覆盖与负向输入拦截、`--headless N --screenshot <png>` 离屏/backbuffer 回读、窗口缩放与最小化节流、严格 Tick 异常捕获及有序关停。
- **窗口能力与输入路由**：
  - `WindowSystem/header/CAWindow/IWindowEnumeration.h` 新增只读宿主窗口查询契约（独立于 `CA_BIND IWindowSystem`，零 CodeGen 绑定指纹变化）；`Window_Impl` 补齐 `mouseButtons_` 状态数组以通过既有 `GetKeyTransitionCount(InputSource::Mouse, button)` 暴露鼠标按键跳变计数（含失焦清零）。
  - `CSharpHost/private/CSharpHost.cpp` 仅在 `CASCADED_STANDALONE_PLAYER=1` 下将 `IWindow` 标记为 `TargetTypeTable`（编辑器与所有既有测试零改动），并在独立播放器模式静默每帧 Tick 日志刷屏。
  - `Scripting/Managed/GameSession.cs`、`Host.cs`、`ProjectRendering.cs` 实现 `StandaloneWindowNavigationTracker`、`EnsureStandaloneWindow`（单主窗 + 有效弱句柄 Token）、`LoadStandaloneInitialScene`（`CAAssets/` 直读）、`PlayLifetime` 注入、独立窗口/编辑器「模式:独立窗」指针与 `Esc` 导航采样，以及最小化/恢复瞬态 swapchain `Failed/Acquire` 保护。
- **一键自包含导出与编辑器菜单**：
  - `Tools/export_standalone.py` 基于 PE32/PE32+ 传递导入闭包自动收集最小原生运行库，排除 `Scripting.Managed.deps.json` 与一切 WebView2/CEF/ImGui/Editor 依赖，原样复制 `CAAssets/` 与旁路 `.shader-manifests/`（零接触 `CAResources/`），按需携带项目实际引用的可选玩法包，并强制执行导出目录零污染审计。
  - `Scripting/Managed/Editor/ImGuiEditorShell.cs` 在 `文件` 菜单新增异步非阻塞 `导出独立游戏` 入口，状态输出至 Console。

## 2. 实测验证结果

| 验证项 | 命令 | 结果 |
| --- | --- | --- |
| RelWithDebInfo 全量构建 | `python build.py --config RelWithDebInfo` | PASS（0 CodeGen 偏差，0 错误） |
| Debug 全量构建 | `python build.py --config Debug --configure` / `python build.py --config Debug` | PASS |
| 接口封装校验（双配置） | `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | PASS（0 违例） |
| C++ 核心单测 | `out/build/x64-relWithDebugInfo/bin/CoreTests.exe` | PASS |
| 输入/独立窗口导航单测 | `dotnet run --project Test/GameInputTests/GameInputTests.csproj --no-launch-profile` | PASS（含 `StandaloneWindowNavigationTracker`） |
| 可选包单测 | `AudioPackageTests`、`RuntimeUiPackageTests`、`EcsGameTests` | 全部 PASS |
| 资产双目录边界校验 | `python -B Tools/check_assets.py --project <5 Samples>` | 5/5 PASS（0 errors，0 broken_refs） |
| 3D 沙盒 GPU 回归 | `GPUBackendTester.exe --test TestPhysicsSandbox3D --backend vulkan/d3d12 --headless 12` | 双后端 PASS |
| 独立播放器静默门禁（双配置） | `python -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | 双配置 PASS（`TwoPass2D` bins=2、`PhysicsSandbox3D` bins=262 hudB=149.7 vs skyB=219.0，0 可见窗，0 污染，2D 0 可选包） |
| 独立播放器锁屏阻断 | `python -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo --interactive --simulate-blocked` | PASS（`ENVIRONMENT_BLOCKED`，退出码 `3`） |
| 独立播放器真桌面交互门禁 | `python -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo --interactive --backends vulkan d3d12` | 双后端 PASS：零参单主窗启动+HUD、WASD+Space（diff 8.47/8.68）、点击 HUD「菜单」开暂停层（centerDiff 76.03/75.90）、拖动主音量滑条 `100% → 30%`（sliderDiff 8.13/8.13）、Esc 恢复（resumeDiff 78.57/78.64）、窗口缩放 `942x493` + 最小化/恢复 + `WM_CLOSE` 退码 0 |
| 关键态截图目视核对 | `tmp/standalone-shots-{vulkan,d3d12}/{01_initial,03_pause_menu_clicked,04_after_slider_drag,05_resumed_after_esc,06_after_resize}.png` | 已逐张实看：3D 场景与中文 RmlUi HUD 清晰、菜单弹出居中、滑条实变为 `30%`、Esc 关闭、缩放后布局正常 |
| 编辑器双门禁回归 | `python -B Tools/check_editor_launcher.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe` + `--interactive --backends vulkan d3d12` | 双配置静默 + 双后端真桌面交互全项 PASS（0 回归） |
