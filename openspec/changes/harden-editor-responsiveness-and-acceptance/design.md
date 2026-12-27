# Design: Harden Standalone Editor Runtime Responsiveness, Window Lifecycle, and Observability (`ED-01`)

## Architectural Principles

1. **模块自身安全默认**：任何宿主（`CascadedEditor.exe` 或未来运行时）在不设置 `CASCADED_*` 环境变量的纯净环境中启动，都必须天然无 15 秒阻塞、无日志洪峰、无无故重编。
2. **公开接口封装与 2D/3D 维度无关**：只使用公开引擎契约，不向引擎核心或启动器引入任何 3D/物理依赖。
3. **双层自诊断可观测**：C++ 宿主 5 段耗时 + C# `Host.Tick` 4 段子耗时，正常帧零开销零输出，慢帧 10 秒内直接指明卡在哪个子系统。

## Design Decisions

### D1. 全链统一 opt-in CDP / 帧诊断门控
- `CefHost.cpp:135` 已要求 `CASCADED_EDITOR_FRAME_DIAGNOSTICS == "1" || !CASCADED_CEF_CDP_PORT.empty()`。
- `Scripting/Managed/Editor/EditorService.cs:404` 在 `ImGuiShellEnabled` 下改为与 C++ 完全一致的显式 opt-in：`Environment.GetEnvironmentVariable("CASCADED_EDITOR_FRAME_DIAGNOSTICS") == "1"`（仅在显式置 `"1"` 时每帧跑 CDP oracle 与注入探针；既有 `TestEditorImGuiShell`/`TestEditorAgentControl`/`TestCefWebPanel`/`TestPhysicsSandbox3D` 均显式设置 `"1"`，零回归；对于单独设置 `CASCADED_EDITOR_READINGS_FILE` 的只读观测路径，仍正常输出读数并在状态变更时立即刷新）。
- `Scripting/Managed/Editor/CefPanelHost.cs:EnsureCdp()` 同步执行相同 opt-in 守卫，未开启 CDP 时立即返回 `false`。

### D2. 修复 D3D12 关窗 UB、Vulkan 最小化守卫、Play 窗缩放与交互 VSync
- **D3D12 `binary_semaphore` UB**：删除 `D3D12RenderBackend/private/RenderBackend_D3D12.cpp:720` 中 `CleanupWindowHandles()` 对 `itr->second->Release()` 的非法调用，并移除 `WindowContext` 上无人调用的 `m_Semaphore` / `Aquire()` / `Release()`，保证关闭 Play 窗或次级 ImGui 浮窗在 Debug/RelWithDebInfo 均零崩溃、零 UB。
- **ImGui 视口句柄与除零保护**：`IMGUIContext.cpp:2108` 将 `viewport->PlatformHandle = pWindow.get()`；将 `IgnoreWindowSizeEventFrame` 从 `ImGui_Impl_GetWindowSize` 移至 `ImGui_Impl_SetWindowSize`；`PrepareSingleViewGUIResources` 在 `2.0f / viewPort->Size` 前先检查 `ImGuiViewportFlags_IsMinimized || viewPort->Size.x <= 0.0f || viewPort->Size.y <= 0.0f`。
- **最小化（`0x0`）安全节流**：
  - `VulkanWindowHandle::GetSizeSafe()` 与 D3D12 对齐：检测 `IsIconic(hwnd)` 或 `width <= 0 || height <= 0` 时返回 `{0, 0}`；`CreateSwapchain()` 遇到 `{0, 0}` 直接跳过而非传给 `vkCreateSwapchainKHR`。
  - `Editor/Main.cpp` 交互模式下若主窗 `GetWindowMinimized()` 或客户区宽/高 `<= 0`（且无活跃 Play 窗），跳过 `UpdateIMGUI` 与 GPU 提交并 `sleep_for(16ms)`，彻底消除最小化 100% CPU/GPU 空转。
  - `ImGuiEditorShell.DrawSceneView()` 在 `s_lastSceneRect` 不可见或主窗最小化时跳过 SceneView 3D 渲染提交。
- **交互模式 VSync 限帧**：通过环境变量/标志在可见交互窗口模式下优先启用 VSync（Vulkan `ChoosePresentMode` 优先 `eFifo`，D3D12 `Present(1, 0)`；当 `--headless` 或 `CASCADED_DISABLE_VSYNC=1` 时保持无上限以不影响基准与离屏回归）。
- **Play 窗口缩放与移除每帧 `WaitIdle()`**：`GameSession.cs` 尺寸变化时直接按最新 `surface.GetWindowSize()` 调整 `staging` 与 `ViewportCopy` 尺寸而不销毁重建 `WindowHandle`（避免 Vulkan 拆建 `VkSurfaceKHR` 与 D3D12 旧尺寸错位）；`ProjectRendering.cs:544` 仅在释放/重建目标或关停时等待空闲，稳态试玩呈现不再每帧 `WaitIdle()`。
- **真实 DPI 读数**：`WindowImpl::GetDpiScale()` 通过 `glfwGetWindowContentScale(m_Window, &x, &y)` 返回真实缩放比（异常时兜底 `1.0f`）。

### D3. 消除启动无故重编与原子 `ReloadRelease` 校验
- **`GameScriptCompiler.cs` 启动基线**：构造时若宿主已携带有效游戏程序集，先同步采集源码树当前指纹作为 `previous` 基线，置 `observed = revision`、`nextScan = long.MaxValue`，仅当 `FileSystemWatcher` 监听到真实文件变化（或显式请求编译）时才置 `nextScan` 启动后台构建。干净启动时 0 次 `dotnet build`、0 次 `.cascaded/shader-reload` 写入、早退出零阻塞。
- **原子 `ReloadRelease` 校验（`Editor/Main.cpp`）**：当 `EditorProject.json` `gameAssembly` 修改时间晚于 `.cascaded/shader-reload/<backend>/current` 中的 `GameScripts.dll`（或用户显式传 `--assembly` / `CASCADED_GAME_ASSEMBLY`）时，清空**整对** `release = {}`（同时丢弃旧 `release.library`），令引擎重新扫描 `CAResources/` 并编译匹配的新 `.shLib`，杜绝新 DLL 配旧 `.shLib` 裂脑。

### D4. 双层慢帧自诊断看门狗与全栈热路径日志收敛
- **C++ 5 段看门狗（`Editor/Main.cpp`）**：计时 `windowPump` / `mainPump` / `scriptTick` / `imgui` / `gpuExecute`；通过 Win32 子类或窗口消息区分 `WM_ENTERSIZEMOVE`..`WM_EXITSIZEMOVE` 模态拖边框时段（标记 `modalResize=1` 并不污染 `steadyMaxFrameMs`）；非模态单帧超过阈值（默认 `100ms`，可由 `CASCADED_EDITOR_SLOW_FRAME_MS` 覆盖）输出单行分段耗时；退出行输出 `steadyMaxFrameMs`、`steadyP95FrameMs`、`boundFrames`（跳过前 10 帧冷启动）。
- **C# 4 段子耗时（`Scripting/Managed/Host.cs`）**：当单次 `Tick` 耗时超过 `CASCADED_EDITOR_SLOW_FRAME_MS`（默认 `100ms`）时，输出 `editorService=... cef=... scene=... game=...` 子耗时行，直接定位慢在哪个托管子系统。
- **全栈热路径日志降噪**：
  - 引入统一的详细帧日志开关 `CASCADED_VERBOSE_FRAME_LOGS=1`（默认关）：
    - Vulkan：`VulkanGraphExecutor.cpp`（`CompileAndExecute`、`Execute`、`RecordBatchCommands`、`released`、`Prepare/Execute/Batches`、无专用 compute 队列降级提示改为每设备仅打一次）、`VulkanGraphLocalResourceManager.cpp`、`PipelineLibraryCache.cpp`、`VulkanShaderStruct.cpp`、`VulkanBuffer.cpp`、`VulkanTexture.cpp`。
    - D3D12：`GPUPipelineInstance.h:88-115` 的 `Not Equal` 比较日志。
    - 宿主与托管：`CSharpHost.cpp:733` 与 `Host.cs:496` 的每帧 `Tick #N` 日志（保留前 3 帧或 `CASCADED_VERBOSE_FRAME_LOGS=1` / 非编辑器测试探针，避免破坏 `TestScriptHost` 等既有测试断言）。
  - 错误日志（`CA_LOG_ERR`）与关键生命周期日志（`Swapchain created`、模块加载失败、脚本/着色器编译错误、慢帧告警）始终保留。
