## Why

GS-02 · 跨图依赖与回收回归。已有延迟图能验证典型交接，但写入可能漏等一个仍在读取的队列，过宽等待也可能把无关前缀一起阻塞。提交中途失败还可能混淆资源末态和执行槽回收。

## What Changes

- US1 在双后端验证写后多读再写、连续写、局部更新、实际队列合并、已完成依赖与无关工作推进。
- US2 在旧图挂起时释放调用方引用并创建替代对象，检查物理空间、描述符、代际与完成后回收。
- US3 分阶段注入录制、提交、信号及等待故障，对照实际成功前缀、资源发布和后续访问。

## Non-goals

不实现持久共页，不指定固定队列数、原生命令数量或毫秒阈值，不触发真实设备丢失。图内别名交给 GS-03。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-sync-testing` 在 GS-01 的主规范上追加跨图场景与判据。

## Impact

依赖 GS-01。扩展 TestDeferredGraphQueues、TestOrdinaryGraphRetirement 及双后端测试观察点。沿用 gpu-graph-synchronization 的时间线、资源访问与失败契约。
