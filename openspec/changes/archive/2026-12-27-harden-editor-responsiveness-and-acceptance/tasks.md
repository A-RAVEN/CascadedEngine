# Tasks: Harden Standalone Editor Runtime Responsiveness, Window Lifecycle, and Observability (`ED-01`)

## 1. 干净基线上的红态复现
- [x] 1.1 基于干净 `04250e58` 基线在纯净环境（剥离 `CASCADED_*`）实测并记录红态基线：① `CascadedEditor.exe --headless 15` 命中第 6/7 帧 15s CDP 阻塞超时（`5f=4.39s` → `15f=21.70s`，10 帧耗时 `+17.31s`）；② 稳态每帧日志增量 `4,585.7 B/帧`（远超 `256 B/帧`）；③ `GameScriptCompiler` `nextScan=0` 启动期无故拉起后台重编；④ `WindowImpl::GetDpiScale()` 返回 `0.0f`。

## 2. CDP 默认门控、D3D12/Vulkan 窗口生命周期与最小化/DPI/Play 窗修复
- [x] 2.1 在 `Scripting/Managed/Editor/EditorService.cs`（ImGui 壳路径）与 `CefPanelHost.cs` 统一将 CDP/帧诊断改为显式 opt-in（与 `CefHost.cpp:135` 一致），在 `Editor/Main.cpp` 写入真实 `ImGui::GetIO().DeltaTime` 并实现 `ReloadRelease`（`assembly` + `library`）原子新鲜度失效逻辑。
- [x] 2.2 修复 `D3D12RenderBackend/private/RenderBackend_D3D12.cpp`（移除 `CleanupWindowHandles()` 非法 `WindowContext::Release()` 调用并清理死 `m_Semaphore`），修复 `IMGUIContext/IMGUIContext.cpp`（`viewport->PlatformHandle = pWindow.get()`、`IgnoreWindowSizeEventFrame` 移至 `ImGui_Impl_SetWindowSize`、`Size <= 0` 除零保护），并在 `WindowSystem/private/Window_Impl.cpp` 实现真实 `WindowImpl::GetDpiScale()`。
- [x] 2.3 对齐 `VulkanWindowHandle::GetSizeSafe()` 的 `IsIconic`/`<= 0` 保护与 `CreateSwapchain()` 0x0 守卫；在 `Editor/Main.cpp` 与 `ImGuiEditorShell.cs` 实现最小化节流（跳过 GPU 提交并休眠）；在可见交互模式启用 VSync（Vulkan `eFifo` / D3D12 `Present(1, 0)`，无头/基准可关闭）。
- [x] 2.4 修复 `Scripting/Managed/GameSession.cs` 与 `ProjectRendering.cs`：Play 窗口缩放按实时客户区尺寸调整 `staging`/`ViewportCopy`（不销毁重建 `WindowHandle`），并移除稳态试玩每帧 `WaitIdle()`。
- [x] 2.5 修复 `Scripting/Managed/Editor/GameScriptCompiler.cs` 启动基线采样：带预编译程序集启动时记录初始源码指纹，仅在真实磁盘变化后触发后台编译，杜绝启动无故重编与 `.cascaded/shader-reload` 污染。

## 3. 双层慢帧自诊断看门狗与全栈热路径日志降噪
- [x] 3.1 在 `Editor/Main.cpp` 实现 5 段慢帧看门狗（`windowPump`/`mainPump`/`scriptTick`/`imgui`/`gpuExecute`，区分 `WM_ENTERSIZEMOVE` 模态拖拽）与退出 `steadyMaxFrameMs`/`steadyP95FrameMs` 指标；在 `Scripting/Managed/Host.cs` 为慢 Tick 增加 4 段子耗时拆解（`editorService`/`cef`/`scene`/`game`）。
- [x] 3.2 将 Vulkan（`VulkanGraphExecutor.cpp`、`VulkanGraphLocalResourceManager.cpp`、`PipelineLibraryCache.cpp`、`VulkanShaderStruct.cpp`、`VulkanBuffer.cpp`、`VulkanTexture.cpp`）、D3D12（`GPUPipelineInstance.h`）、`CSharpHost.cpp` 与 `Host.cs` 的每帧高频调试日志门控在 `CASCADED_VERBOSE_FRAME_LOGS=1` 后，默认关闭同时保留所有既有测试探针与错误日志。

## 4. 全量验证、文档同步与归档
- [x] 4.1 构建 RelWithDebInfo `--render-fixtures`、Debug `--render-fixtures` 与 `Samples/PhysicsSandbox3D/build.py`，运行双配置 `CoreTests`、`check_interface_encapsulation.py`、`run_gpu_regression.py`（Vulkan & D3D12）、`TestImGuiMultiViewport` / `TestCefWebPanel` / `TestEditorImGuiShell` / `TestEditorAgentControl` / `TestPhysicsSandbox3D`（双后端，含 Debug D3D12 Play 窗关闭回归）、`Math3DTests`、`GameInputTests`、`PhysicsSandboxTests` 与 `check_editor_launcher.py`（验证纯净 35 帧稳态耗时、每帧日志增量、慢帧自检、零无故重编）。
- [x] 4.2 写入 `evidence/verification.md`，同步 `openspec/specs/`、`docs/testing.md` 与 `docs/ROADMAP.md`，通过 `openspec validate --all` 与 `python -B Tools/check_roadmap.py` 后归档并独立提交。
