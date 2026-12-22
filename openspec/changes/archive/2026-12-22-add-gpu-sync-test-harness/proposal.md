## Why

GS-01 · 双后端同步回归基础设施。GPUBackendTester 已能执行延迟图和退休测试，GM-07 也能检查 D3D12 别名交接。现有报告难以统一回答某条依赖在哪次真实提交生效、读回是否被测试本身的等待保护。

## What Changes

- US1 沿用 GPUBackendTester 离屏入口、InstallGraphSubmissionProbe 和后端内部观察点，关联逻辑访问、物理对象、实际队列、屏障、提交、完成及回收。
- US2 建立独立的离线判定与受控阻塞。分列生产规划、实际命令与队列记录、GPU 结果，保留正例和损坏记录反例。
- US3 提供有限时、隔离输出的本地运行入口，支持常规构建对照与证据留存。

## Non-goals

不重写执行器，不改变 GPUGraph、同步或分配契约，不向公共接口添加测试 API，不引入在线第二套同步状态。专项压力图和生成器由后续 change 提供。

## Capabilities

### New Capabilities

- `gpu-sync-testing` 双后端同步回归的事件、判定与执行约定。

### Modified Capabilities

无。

## Impact

复用 H2、H5、H6 和 GM-07A/B 成果。涉及 Test/GPUBackendTester、Tools、D3D12RenderBackend 与 VulkanRenderBackendNew 的测试构建。保留现有命令、JSON 报告和探针消费者。
