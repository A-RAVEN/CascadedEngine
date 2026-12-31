# Proposal: Correlate Explicit GPU Graph Timings with Built-in Profiler (`P5` / `PROF-01b`)

## Why

H6 异步提交机制允许 CPU 在 GPU 完成渲染前提前返回，仅靠 CPU 侧插桩无法回答某个 Render/Compute Pass 在 GPU 队列上的真实执行耗时与排队等待。本 change 在不改变普通 `ExecuteGraph` 零查询/零额外等待成本边界的前提下，将 `ExecuteGraphTimed` + `IGPUGraphTiming` 的显式双后端 GPU 计时结果按执行级主键可靠关联进独立可装卸的 `Profiler_Builtin` 轨迹与离线 CLI/HTML 报告。

## What Changes

- **US1 · 显式计时执行级关联与抗复用主键**：
  - 在 `Interface/RenderInterface/header/GPUTiming.h` 与 `CRenderBackend.h` 增量补充可选时钟校准查询（非纯虚带默认失败返回并标记 `CA_BIND_SKIP`，同步在 `bindable-audit.md` 补录 2 行审计记录，**零改动 `binding-methods.lock`、零新增渲染后端 DLL PE 导出、零改动普通 `ExecuteGraph` 路径**）与执行级身份元信息（后端实例 ID、后端代际、`SubmissionID`）。
  - 在显式 `ExecuteGraphTimed` 调用入口生成 CPU 关联 ID，在调用方完成既有 `IGPUGraphTiming::Wait()` 后，通过 `Profiler_Builtin` 的可选 GPU 关联记录入口（`P4` 预留 C ABI 扩展点）将逐 Pass 结果复制入有界记录块（绝不借用 `IGPUGraphTiming` 存储，绝不重播图），并分类记录请求、CPU 返回、显式等待、晚到、跨会话、重复、失效与超预算状态。
- **US2 · 诚实的多时间域呈现与时钟校准**：
  - 在 Vulkan（`VK_KHR_calibrated_timestamps` / `VK_EXT_calibrated_timestamps`，按设备扩展可用性探测）与 D3D12（`ID3D12CommandQueue::GetClockCalibration()`）按需采集可选 CPU↔GPU 校准样本与误差界；不支持或查询失败时如实返回不可用原因，绝不伪造零值或用 CPU 返回时刻推算 GPU 结束。
  - 将 `CAPF` 扩展为向后兼容的 **v1.1**（新增可选 `GPU_EXECUTIONS`、`GPU_PASSES` 与 `GPU_CLOCK_CALIBRATIONS` 段，旧 `CAPF` v1.0 纯 CPU 文件 100% 可读）。
  - 扩展 `Tools/profiler_cli.py` 与离线自包含 HTML 时间线：按执行主键联查 CPU 阶段、等待区间与各 GPU 队列/Pass；无有效覆盖校准时默认分轨并列展示局部相对时间，仅在存在同会话有效校准与误差界时映射到公共时间轴，并行队列时长绝不直接相加作为整图墙钟。
- **US3 · 双后端实证与普通路径零扰动回归**：
  - 在 Vulkan 与 D3D12 上对照验证“关闭 / 仅 CPU 采集 / 显式 GPU 计时关联”三组样本，复跑 `Tools/check_gpu_timing.py`、`Tools/check_interface_encapsulation.py` 与 H6 普通提交/像素/查询计数回归，覆盖同图重复执行、重名/重排 Pass、上下文复用、逆序读取、能力缺失、校准失效与超预算场景。

## Non-Goals

- 不改变公开 `CRenderBackend::ExecuteGraph` / `ExecuteGraphTimed` 签名，不在普通 `ExecuteGraph` 中插入任何时间戳查询、读回或额外同步（严格遵守 `Tools/check_gpu_timing.py` 静态与动态红线）。
- 不扩展传输（Transfer）和最终呈现（Present）阶段的计时范围，仍聚焦既有 Render 与 Compute Pass。
- 不要求目标机器硬件必然支持 Vulkan 校准时间戳扩展（无硬件扩展时以确定性合成样本验证校准算法与拒止边界，并如实记录本机硬件能力状态）。

## Capabilities

### New Capabilities

- `profiler-gpu-correlation` — 显式 GPU 计时与 CPU 插桩的执行级关联、可选时钟校准、v1.1 离线格式扩展与多时间域 CLI/HTML 联查。

### Modified Capabilities

- 无。

## Impact

- 依赖 `P1`（`ProfilerRuntime`）、`P4`（`add-builtin-profiler-capture` 的独立可装卸 `Profiler_Builtin.dll`、`CAPF` v1.0 与 `Tools/profiler_cli.py`）及已生效规范 `gpu-graph-timing`、`gpu-graph-synchronization`。
- 涉及 `Interface/RenderInterface/header/{GPUTiming.h,CRenderBackend.h}`、`VulkanRenderBackendNew`、`D3D12RenderBackend`、`Profiler_Builtin`（v1.1 扩展段）、`Tools/profiler_cli.py`、`Tools/test_profiler_cli.py` 与 `Test/GPUBackendTester/`。
