## Why

需要让同一份业务插桩先在真实分析器中工作。ThreadManager 的历史采集、渲染阶段探针与 NVTX 已各自存在，迁移要保留 H6 的异步提交行为和历史回归能力。

## What Changes

- US1 增加可选 Profiler_Tracy 模块，映射原生事件并保留来源和嵌套关系。
- US2 迁移工作线程及双后端 CPU 阶段，撤掉旧计时器默认采集路径，让既有诊断脚本和 NVTX 仍可独立使用。
- US3 验证能读取的真实 Tracy 轨迹、未连接成本、无依赖构建及两后端行为一致性。

## Non-goals

不改变 GPUGraph 同步、不加 GPU 查询、不接内存分配钩子。本次不新增独立的 NVTX 后端。

## Capabilities

### New Capabilities

- `tracy-profiler-backend` — Tracy 适配与现有原生插桩迁移。

### Modified Capabilities

无。

## Impact

依赖 P1。涉及 ThreadManager、TimerSystem_Impl、旧 ImGui 时间线、GraphSubmissionProbe、GPUBackendTester、构建开关和采集工具。默认构建无需 Tracy。
