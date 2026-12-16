# managed-task-dispatch Specification

## Purpose

区分托管小批任务的发起、等待和分配成本。对照每项 RunAsync、每项 SwitchToWorker、ParallelMapAsync 和一次 RunAsync 循环，拆出调用端发起、等待和托管分配。逐项核对工作线程资格、覆盖与结果，检查零后台、取消和失效作用域，保留可重放配对报告。

## Requirements
### Requirement: 分阶段测量

基准 MUST 对照同一工作和有序结果，记录发起、等待、合计及调用线程与进程托管分配。

#### Scenario: 小批与计算负载

- **WHEN** 使用 1 或 4 个后台线程执行四种托管编排
- **THEN** 每条路径返回一致结果，记录分配和参与线程，依据同版噪声比较

### Requirement: 场景任务边界

基准 MUST 保护线程资格与失效隔离。

#### Scenario: 无后台或已取消

- **WHEN** 提交非空后台工作
- **THEN** 拒绝或取消并保持用户计算次数为零

#### Scenario: 场景更换

- **WHEN** 旧作用域已失效
- **THEN** 禁止旧写入，清理完成后可在新场景继续使用任务
