# Proposal: Harden Standalone Editor Runtime Responsiveness, Window Lifecycle, and Observability (`ED-01`)

## Why

2026-12-27 对独立编辑器 `CascadedEditor.exe` 进行真实桌面交互实测与对抗源码审计后，暴露出一批在无头测试器全绿掩护下隐藏的严重运行时缺陷：

1. **每 6 帧主线程硬卡死 15 秒**：`CefHost.cpp` 默认关闭远程调试端口（仅 `CASCADED_EDITOR_FRAME_DIAGNOSTICS=1` 或显式 `CASCADED_CEF_CDP_PORT` 开启），而 `EditorService.cs:404` 在该变量未设置时默认 `FrameDiagnostics = true`，导致 `CefPanelHost.EnsureCdp()` 从第 7 帧起每间隔 1 秒对未监听端口执行 15 秒同步阻塞连接。
2. **D3D12 关闭试玩窗或次级浮窗直接 UB 崩溃**：`D3D12RenderBackend/private/RenderBackend_D3D12.cpp:720` 的 `CleanupWindowHandles()` 在关窗时调用 `WindowContext::Release()`，对初值为 `1` 且从未 `acquire()` 的 `std::binary_semaphore` 执行 `release()` 溢出（C++20 UB，Debug 直接 abort）。
3. **每次启动第 3 帧无故全量重编并中途热重载**：`GameScriptCompiler.cs:32` 的 `nextScan` 默认为 `0`，启动后立即拉起后台 `python Tools/build_project_shaders.py` + `dotnet build --no-incremental`，几秒后主线程同步 `WaitIdle()` + `ReloadProject()` 重载场景、污染 `<project>/.cascaded/shader-reload`，早关窗时 `Dispose()` 还同步卡住等子进程树。
4. **最小化（`0x0`）空转、除零与空闲 GPU 满载**：`Editor/Main.cpp` 未对最小化节流导致 CPU/GPU 空转；`IMGUIContext.cpp:1798` 未判 `Size <= 0` 即计算 `2.0f / viewPort->Size`；`VulkanWindowHandle::GetSizeSafe()` 缺少 `IsIconic` / `<= 0` 保护；交互模式下双后端均未启用 VSync 限帧导致空闲烧卡。
5. **ImGui 平台视口句柄与缩放回调失效 + Play 窗缩放错位**：`IMGUIContext.cpp:2108` 将 `viewport->PlatformHandle` 设为 `IMGUIViewportContext*` 而非 `IWindow*` 导致 `FindViewportByPlatformHandle(window)` 恒空；`IgnoreWindowSizeEventFrame` 写反在 getter 里；`WindowImpl::GetDpiScale()` 硬编码返回 `0.0f`；`GameSession.cs` 缩放 Play 窗时 D3D12 拿到旧尺寸、Vulkan 每次缩放都拆建 `VkSurfaceKHR`，且 `ProjectRendering.cs:544` 每帧试玩都调 `WaitIdle()`。
6. **排障可观测性缺失与热路径日志洪峰**：主循环缺少慢帧分段定位；Vulkan 热路径每帧刷 ~40 行调试日志（3 分钟 11 MB），连同 `CSharpHost.cpp:733`、`Host.cs:496`、`D3D12 GPUPipelineInstance.h:88-115` 一起淹没真实错误。

## What Changes

1. **统一模块自身安全默认（无魔术环境变量依赖）**：`EditorService.cs:404`（ImGui 壳路径）与 `CefPanelHost.cs` 统一改为与 `CefHost.cpp:135` 一致的显式 opt-in CDP/诊断门控；`Editor/Main.cpp` 每帧写入真实 `ImGui::GetIO().DeltaTime`，并在 `EditorProject.json` `gameAssembly` 比 `.cascaded/shader-reload` 更新时**原子清空整对 `ReloadRelease`（`assembly` + `library`）**。
2. **修复双后端窗口生命周期、最小化、Play 窗缩放与 DPI 读数**：
   - 移除 `RenderBackend_D3D12.cpp:720` 非法 `WindowContext::Release()` 调用并清理无效 `m_Semaphore`。
   - 修复 `IMGUIContext.cpp` `PlatformHandle = pWindow.get()`、`IgnoreWindowSizeEventFrame` 位置与 `Size <= 0` 除零保护；实现 `WindowImpl::GetDpiScale()`（`glfwGetWindowContentScale`，保底 `1.0f`）。
   - `VulkanWindowHandle::GetSizeSafe()` 补齐 `IsIconic` / `<= 0` 返回 `{0, 0}` 与 `CreateSwapchain` 0x0 守卫；`Editor/Main.cpp` 最小化时跳过 GPU 提交并休眠节流；交互可见窗口模式启用 VSync（Vulkan `eFifo` / D3D12 `Present(1, 0)`，无头/基准保留无上限）。
   - 修复 `GameSession.cs` / `ProjectRendering.cs` 试玩窗尺寸同步（不拆建 `VkSurfaceKHR`、D3D12 按实时客户区尺寸录图、移除稳态每帧 `WaitIdle()`）。
3. **消除启动无故重编**：`GameScriptCompiler.cs` 启动时若宿主已带有效程序集则记录初始快照并仅响应真实磁盘变更（`FileSystemWatcher`），不再在 Tick 3 无故触发 `dotnet build` / `.cascaded/` 写入。
4. **内建零常态开销慢帧定位器与全栈热路径日志降噪**：
   - `Editor/Main.cpp` 记录 5 段耗时（`windowPump`/`mainPump`/`scriptTick`/`imgui`/`gpuExecute`），显式排除/标记 Win32 模态拖边框时段（`WM_ENTERSIZEMOVE`），单帧超阈值输出 1 行分段诊断并在退出时输出 `steadyMaxFrameMs`/`steadyP95FrameMs`；`Host.cs` 对超过阈值的慢 Tick 输出 C# 子阶段耗时（`editorService`/`cef`/`scene`/`game`）。
   - 将 Vulkan、D3D12（`GPUPipelineInstance.h`）、`CSharpHost.cpp` 与 `Host.cs` 的每帧高频调试日志收敛至显式跟踪开关后，默认关闭。

## Non-goals

- 不在本 change 中改造 `Tools/check_editor_launcher.py --interactive` 或改写 `AGENTS.md` 验收制度（由紧接其后的 `ED-02` `rebuild-editor-product-acceptance-and-governance` 独立承接）。
- 不在本 change 中实现全量 ImGui/CEF 逻辑 UI 缩放因子重排（本 change 实现真实 `WindowImpl::GetDpiScale()` 并保证 Per-Monitor V2 物理像素坐标一致，UI 缩放重排单独立项）。
- 不向 `Editor/`、`IMGUIContext/`、`CefWebView/`、`Scripting.Managed/` 引入任何 3D 或物理依赖。

## Capabilities

### New Capabilities
- `editor-runtime-responsiveness`: 规定独立编辑器与双后端窗口系统的稳态响应、最小化安全节流、零无故启动重编、慢帧双层（C++/C#）分段自诊断及全栈热路径日志收敛契约。

### Modified Capabilities
- `standalone-editor-launcher`: 补充默认纯净无阻塞启动、原子程序集/着色器新鲜度校验、最小化节流、交互 VSync 与退出稳态帧耗汇总指标。

## Impact

- **原生 C++**：`Editor/Main.cpp`、`IMGUIContext/IMGUIContext.cpp`、`WindowSystem/private/Window_Impl.cpp`、`D3D12RenderBackend/private/{RenderBackend_D3D12.cpp,WindowContext.h,WindowContext.cpp,GPUGraph/GPUPipelineInstance.h}`、`VulkanRenderBackendNew/private/{VulkanObjects/VulkanWindowHandle.cpp,VulkanObjects/VulkanBuffer.cpp,VulkanObjects/VulkanTexture.cpp,GPUGraph/VulkanGraphExecutor.cpp,GPUGraph/VulkanGraphLocalResourceManager.cpp,ShaderLibrary/VulkanShaderStruct.cpp,Pipeline/PipelineLibraryCache.cpp}`、`CSharpHost/private/CSharpHost.cpp`。
- **托管 C#**：`Scripting/Managed/{Host.cs,GameSession.cs,ProjectRendering.cs,Editor/EditorService.cs,Editor/CefPanelHost.cs,Editor/GameScriptCompiler.cs,Editor/ImGuiEditorShell.cs}`。
