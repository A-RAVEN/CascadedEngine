# Tasks: correlate-gpu-graph-timings (`P5` / `PROF-01b`)

## 1. Zero-Overhead RenderInterface Contract & Backend Clock Calibration

- [x] 1.1 [P] [US1-2] 在 `Interface/RenderInterface/header/GPUTiming.h` 与 `CRenderBackend.h` 增量新增纯值类型 `GPUBackendIdentity`、`GPUClockCalibrationSample` 及非纯虚默认方法 `GetBackendIdentity()` / `SampleClockCalibration(EGPUQueueType)`（标记 `CA_BIND_SKIP`，同步在 `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` 补充两行审计记录与计数更新；零修改普通 `ExecuteGraph`、零新增渲染后端 DLL PE 导出、零修改绑定锁）。
- [x] 1.2 [US2] 在 `D3D12RenderBackend`（`ID3D12CommandQueue::GetClockCalibration` + `GetTimestampFrequency`）与 `VulkanRenderBackendNew`（按设备扩展可用性可选启用 `VK_KHR_calibrated_timestamps` / `VK_EXT_calibrated_timestamps`，无扩展时优雅返回 `valid=false` 与原因）实现 `GetBackendIdentity()` 与 `SampleClockCalibration()`，验证 `Tools/check_gpu_timing.py` 与 `Tools/check_interface_encapsulation.py` 0 违规。

## 2. Execution-Level Correlation & `CAPF` v1.1 Extension

- [x] 2.1 [US1] 新增 `Interface/Profiler/header/Profiler/GpuCorrelation.h` 并扩展 `Profiler_Builtin` C ABI 会话接口与 P4 宿主装卸器门控（保持向后兼容与独立可卸载）：宿主在转发前核对活跃 `sessionId` 与 DLL 装载态，已停采/已卸载/跨会话的迟到结果由宿主侧拒绝并记账 `LateAfterSessionStop` / `CrossSession`（绝不访问已卸载 DLL）；活跃期内按复合主键 `(sessionId, backendInstanceId, backendGeneration, submissionId)` + `(passType, originalPassIndex)` + 实际队列深拷贝入有界缓冲区，分类计数 `Unavailable` / `Failed` / `DuplicateSubmission` / `BudgetDropped`。
- [x] 2.2 [US2] 将 `CAPF` 扩展至向后兼容的 v1.1（可选 `GPU_EXECUTIONS`、`GPU_PASSES`、`GPU_CLOCK_CALIBRATIONS` 段），并在 `Tools/profiler_cli.py` 与自包含 HTML 时间线中实现 v1.0 兼容读取、按执行主键联查 CPU/等待/GPU 队列、有效校准投影与无校准分轨展示（并行队列时长不直接求和）。

## 3. Dual-Backend Verification, Adversarial Edge Tests & Gates

- [x] 3.1 [US1-2] 扩展 `Tools/test_profiler_cli.py` 与原生测试覆盖确定性纯 CPU v1.0 兼容、有效校准/过期校准/不覆盖校准投影、同图重复提交、重名重排 Pass、逆序消费、释放后留存、重复/晚到/跨会话/超预算与重叠并发队列不求和。
- [x] 3.2 [US3] 在 `Test/GPUBackendTester/` 新增双后端（Vulkan & D3D12）三组对照用例（关闭 / 仅 CPU / 显式 GPU 计时关联），验证普通 `ExecuteGraph` 像素、提交、查询计数（0）与同步策略完全不变，实测双后端真实 `ExecuteGraphTimed` 关联输出与硬件校准能力如实报告。
- [x] 3.3 [US1-3] 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `BUILD SUCCESSFUL` 与 `check_bindings.py` 0 问题），运行全量静默门禁（`Tools/check_gpu_timing.py`、`Tools/check_interface_encapsulation.py` 双配置、`ProfilerTests`、`test_profiler_cli.py`、`GPUBackendTester` 双后端回归、`check_standalone_player.py`、`check_editor_launcher.py` 双配置），整理证据与文档后归档。
