# native-execution-schedulers Specification

## Purpose
规定可选 C++ 执行模块如何将 ThreadManager 的主线程、后台和具名队列暴露为 stdexec 调度器，如何在停止、投递失败和异步完成时保护接收者的寿命，以及如何保持默认构建独立。

## Requirements
### Requirement: 可选调度器使用引擎执行位置

可选适配 MUST 实现锁定版本 stdexec 的 scheduler 语义，共用引擎队列并保持默认构建独立。

#### Scenario: 依赖开关

- **WHEN** 分别在无外部头文件的默认配置和显式提供锁定版本的配置构建
- **THEN** 默认构建离线成功，启用时通过 scheduler 概念验证，错误版本有明确诊断

#### Scenario: 组合与执行位置

- **WHEN** 连接但尚未启动两个后台分支，随后启动、汇合并切换到具名队列和主线程
- **THEN** 启动前无工作，启动后各段在合格线程执行，结果与原生对照一致，不新增工作线程池

### Requirement: 操作状态只交付一次终态

适配器 MUST 区分成功、异常和停止并遵守 receiver 寿命，禁止在终态通知后继续访问已释放的操作。

#### Scenario: 停止竞争

- **WHEN** 启动前或已排队未执行时请求停止，或投递因关闭被拒绝
- **THEN** 未开始的业务步骤不运行，receiver 恰好收到一次 stopped，相关持有者最终释放

#### Scenario: 错误与同步销毁

- **WHEN** 目标无效、投递失败或 then 抛错，且接收方可在终态通知中销毁操作
- **THEN** 每次通过 error 保留原因，不重复调用，不因回调早于 start 返回而访问失效对象
