# Design: Correlate Explicit GPU Graph Timings with Built-in Profiler (`P5`)

## Context

- `gpu-graph-timing` 已定义 `IGPUGraphTiming`（`IsReady()` / `Wait()` / `SubmissionID()` / `Passes()`）与 `GPUPassTiming`（`passType`, `passIndex`, `queue`, `name`, `beginNs`, `endNs`），并在 Vulkan 与 D3D12 中实现了 `ExecuteGraphTimed`。
- `Tools/check_gpu_timing.py` 对普通 `ExecuteGraph` 执行严格静态源码门禁（禁止出现 `ExecuteGraphTimed` / `D3D12GPUTiming` / `VulkanGPUTiming` / `CreateQueryHeap` / `createQueryPool`）；`Tools/check_interface_encapsulation.py` 对 `VulkanRenderBackend.dll` 与 `D3D12RenderBackend.dll` 强制封闭 PE 导出白名单；`Tools/CodeGen/check_bindable_audit.py` 统计 `CRenderBackend` 全部公开成员方法（含带 `CA_BIND_SKIP` 的非纯虚方法，如既有的 `GetTimingCapabilities` 与 `ExecuteGraphTimed`），新增方法须在 `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` 同步登记排除理由。
- `P4` 已提供独立可装卸 `Profiler_Builtin.dll`、chunked `CAPF` v1.0 文件与 `Tools/profiler_cli.py` / 自包含 HTML 查看器。

## Goals / Non-Goals

- **Goals**:
  1. 以抗复用的执行级复合主键将 CPU 提交/等待跨度与双后端 `IGPUGraphTiming` 逐 Pass 结果精准关联，且零修改普通 `ExecuteGraph`。
  2. 诚实处理 CPU 与各 GPU 队列的独立时间域及校准误差界，杜绝伪造对齐或误加并行队列时长。
  3. 保持 `CAPF` v1.0 向后兼容与 `Profiler_Builtin.dll` 可独立卸载。
- **Non-Goals**:
  - 不改公开 `ExecuteGraph` / `ExecuteGraphTimed` 签名、不新增渲染后端 DLL PE 导出、不改动 `CRenderBackend` 纯虚方法表与绑定锁。

## Decisions

### D1. 零侵入 `Interface/RenderInterface` 契约扩展
- 在 `Interface/RenderInterface/header/GPUTiming.h` 新增纯值结构：
  - `struct GPUClockCalibrationSample { bool valid = false; EGPUQueueType queue = EGPUQueueType::eDirect; uint64_t cpuTimestampNs = 0; uint64_t gpuTimestampNs = 0; uint64_t maxDeviationNs = 0; uint64_t validRangeBeginCpuNs = 0; uint64_t validRangeEndCpuNs = 0; castl::string unavailableReason; };`
  - `struct GPUBackendIdentity { uint64_t instanceId = 0; uint32_t generation = 0; castl::string backendName; };`
- 在 `CRenderBackend.h` 仅新增两个**非纯虚**（含默认实现）成员函数并标记 `CA_BIND_SKIP`，同时在 `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` 为两方法补充排除审计行（更新 `CRenderBackend` 方法数 `19 → 21` 与总计，保持 `binding-methods.lock` 与 `interface-ids.lock` 零变更）：
  - `virtual GPUBackendIdentity GetBackendIdentity() const`（默认返回 `instanceId = reinterpret_cast<uint64_t>(this)` 与递增代际，Vulkan/D3D12 构造时递增全局实例代际）；
  - `virtual GPUClockCalibrationSample SampleClockCalibration(EGPUQueueType queue)`（默认返回 `valid = false`, `unavailableReason = "unsupported"`）。
- **后端校准实现**：
  - **D3D12**：对目标队列调用 `ID3D12CommandQueue::GetClockCalibration(&gpuTick, &cpuTick)`，配合 `GetTimestampFrequency` 与 `QueryPerformanceFrequency` 换算为单调纳秒对，失败时如实填充 `unavailableReason`；
  - **Vulkan**：初始化时按设备扩展列表**可选**检测 `VK_KHR_calibrated_timestamps` / `VK_EXT_calibrated_timestamps`（不强制要求，无扩展不影响设备初始化）；可用时通过 `vkGetCalibratedTimestampsKHR/EXT` 同时读取 `TIME_DOMAIN_DEVICE` 与 `TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER` 及 `maxDeviation`，不可用时返回 `valid = false` 与明确 `unavailableReason`。
- **绝不触碰普通 `ExecuteGraph` / `ExecuteGraphDeferred` / `ExecuteGraphImpl` / `ExecuteGraphInternal`**，确保 `Tools/check_gpu_timing.py` 100% 保持原样通过。

### D2. 抗复用执行级主键、非借用采集器与宿主侧生命周期门控
- 新增轻量可选关联辅助（`Interface/Profiler/header/Profiler/GpuCorrelation.h` + `Profiler_Builtin` 扩展 C ABI 回调），**全部扩展回调均经由 P4 的宿主装卸器（`BuiltinProfilerHost`）统一门控**：
  - 宿主装卸器持有原子/锁保护的当前活跃 `activeSessionId` 与 `dllLoaded` 状态；**任何提交 GPU 关联结果的操作进入前先由宿主核对 `targetSessionId == activeSessionId && dllLoaded`**——若会话已停止、已切换或 `Profiler_Builtin.dll` 已完全 `FreeLibrary` 卸载，宿主直接拒绝转发并在宿主侧分类记账 `LateAfterSessionStop` / `CrossSession`，**绝不解引用已卸载 DLL 的函数指针或已销毁会话句柄**；
  - 仅在会话活跃期间才将深拷贝后的 `Passes()` 转发入 `Profiler_Builtin` 有界 GPU 关联缓冲区，不保留 `IGPUGraphTiming` 指针，不修改调用方可见结果，亦不触发二次提交；
  - 调用方使用显式 `ExecuteGraphTimed` 时，在 CPU 入口生成唯一 `correlationId` 并记录 CPU 请求时刻、调用返回时刻、显式 `Wait()` 起止与可读状态；
  - 提交成功后绑定复合主键：`(sessionId, backendInstanceId, backendGeneration, submissionId)`，每个 Pass 追加 `(passType, originalPassIndex)`，实际执行 `EGPUQueueType` 另存；**绝不使用可能复用的 Pass 显示名、GPUGraph 指针地址、Tick 或 FrameContext 当主键**；
  - 分类记录状态与异常计数：`Ok` / `Unavailable` / `Failed` / `LateAfterSessionStop` / `CrossSession` / `DuplicateSubmission` / `BudgetDropped`。

### D3. `CAPF` v1.1 向后兼容扩展段
- 保持 `major = 1`，将 `minor` 升为 `1`（v1.0 纯 CPU 解析器遇未知段可跳过，v1.1 解析器 100% 兼容 v1.0 纯 CPU 文件）。
- 新增两个可选段：
  1. `GPU_EXECUTIONS` & `GPU_PASSES`：按 `(sessionId, backendInstanceId, backendGeneration, submissionId)` 存储关联的 `correlationId`、CPU 请求/返回/等待时间戳、结果状态码、以及逐 Pass `(passType, originalPassIndex, queue, name, gpuBeginNs, gpuEndNs)`；
  2. `GPU_CLOCK_CALIBRATIONS`：按 `(backendInstanceId, backendGeneration, queue)` 存储同次采集的校准样本（`cpuTimestampNs`, `gpuTimestampNs`, `maxDeviationNs`, `validRangeBeginCpuNs`, `validRangeEndCpuNs`, `valid`, `unavailableReason`）。

### D4. 诚实的多时间域 CLI 与自包含 HTML 联查
- **校准有效性判据**：某次 GPU 执行允许投影到公共 CPU 时间轴 **当且仅当** 存在同一 `(sessionId, backendInstanceId, backendGeneration, queue)` 的 `valid == true` 校准样本，且该执行的 CPU 提交-完成窗口落在校准样本的有效覆盖范围内、误差界 `maxDeviationNs` 有界且未过期；
- **无校准 / 校准过期 / 不覆盖时**：CLI 与 HTML 按 `(backend, queue)` 分轨展示局部相对时间与执行关联链接，明确标注 `uncalibrated` 及具体原因，**严禁以 CPU 返回时刻推算 GPU 结束**；
- **并发队列语义**：同一执行中 Direct 与 Compute 队列并行区间分开统计，绝不直接相加作为整图 GPU 墙钟耗时。

## Risks / Trade-offs

- **不同显卡驱动对 `VK_KHR_calibrated_timestamps` 的支持差异**：若测试机 Vulkan 驱动未暴露该扩展，D1 会如实返回 `valid=false`（不伪造对齐），同时在 `Tools/test_profiler_cli.py` 与原生单测中构造确定性有效校准/过期校准/越界校准样本全面验证数学投影与拒止逻辑，并在证据中单列本机真实硬件支持情况。
- **当前 `ExecuteGraphTimed` 的同步等待语义**：现有 Vulkan/D3D12 `ExecuteGraphTimed` 内部等待完成后返回，故 CPU 返回时刻与 `Wait()` 已涵盖执行完成；设计通过分别记录请求、提交返回与 `Wait()` 区间，保证无论同步还是未来异步 `ExecuteGraphTimed` 都能如实归因而不假定二者重合。
