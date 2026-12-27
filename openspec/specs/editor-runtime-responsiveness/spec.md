# editor-runtime-responsiveness Specification

## Purpose
确保引擎窗口/后端/托管宿主与 `CascadedEditor.exe` 在纯净默认环境下无 15 秒 CDP 阻塞、无 D3D12 关窗 UB、无启动无故重编、无最小化 0x0 除零或空转，并具备双层零常态开销慢帧自诊断与全栈热路径日志收敛能力。

## Requirements

### Requirement: 纯净默认环境零阻塞、零无故重载与最小化安全节流

引擎核心模块与 `CascadedEditor.exe` MUST 在不设置任何 `CASCADED_*` 环境变量的纯净默认环境下安全流畅运行：CEF CDP 与 `EditorService.FrameDiagnostics`（ImGui 壳路径）MUST 采用统一的显式 opt-in 开关（默认关闭，未开启时零阻塞）；当工程已有最新预编译 `GameScripts.dll` 且无源码变更时，`GameScriptCompiler` MUST NOT 在启动期触发后台 `dotnet build` / 着色器重载或修改 `.cascaded/shader-reload/`；窗口最小化（`0x0`）时双后端与宿主 MUST 安全节流且不触发除零、`GraphError::Acquire` 或 100% CPU/GPU 空转；关闭 Play 窗或次级 ImGui 浮窗在 Vulkan 与 D3D12 上 MUST 无 UB/崩溃。

#### Scenario: D3D12 与 Vulkan 关闭试玩窗及最小化恢复无崩溃无空转
- **WHEN** 在 Vulkan 与 D3D12 上启动编辑器并执行最小化（`0x0`）→ 恢复，以及打开 Play 窗 → 缩放 → 通过 OS 关闭或停止按钮关闭 Play 窗
- **THEN** 全程无崩溃/UB（含 D3D12 `CleanupWindowHandles` 无 `binary_semaphore` 溢出），最小化期间主循环休眠节流、不提交 SceneView 3D GPU 图，恢复后画面与输入正常，且 Play 窗缩放不产生裁剪错位

#### Scenario: 干净启动零无故重编与原子程序集/着色器配对
- **WHEN** 在源码未改动且 `EditorProject.json` 指定的新 `GameScripts.dll` 晚于旧 `.cascaded/shader-reload` 缓存时启动 `CascadedEditor.exe`
- **THEN** 宿主原子放弃旧 `ReloadRelease` 的程序集与 `.shLib` 并匹配新程序集，且启动期 `GameScriptCompiler` 不发起任何后台 `dotnet build` 或修改 `.cascaded/shader-reload/`

### Requirement: 双层零常态开销慢帧自诊断与全栈热路径日志收敛

`CascadedEditor.exe` 与托管宿主 MUST 在正常帧保持低日志量与零额外开销，仅当单帧耗时超过慢帧阈值（默认 `100ms`，支持 `CASCADED_EDITOR_SLOW_FRAME_MS` 覆盖）时输出 C++ 五段耗时（`windowPump`/`mainPump`/`scriptTick`/`imgui`/`gpuExecute`，并标记模态拖边框）与 C# 子阶段耗时（`editorService`/`cef`/`scene`/`game`）；Vulkan、D3D12、`CSharpHost` 与 `Host.cs` 的每帧高频调试日志默认收敛关闭。

#### Scenario: 稳态每帧日志增量与低阈值慢帧告警自检
- **WHEN** 在纯净环境下分别运行 `--headless 15` 与 `--headless 35`（Vulkan 与 D3D12），并以 `CASCADED_EDITOR_SLOW_FRAME_MS=1` 运行慢帧自检
- **THEN** 稳态每帧日志增量 `(bytes_35 - bytes_15) / 20 < 256` 字节/帧、稳态最大帧耗达标，且低阈值自检在 stderr 产出含五段耗时与 C# 子阶段耗时的结构化慢帧诊断行
