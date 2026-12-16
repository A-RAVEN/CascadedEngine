## Why

I1 能避免相同字节的重写，但源文件消失时，某个路径本轮没有产出也可能来自导入失败、切换目录或手工注册。直接清文件有误删风险，旧登记还可能让已经移走的文件再次出现。

## What Changes

- US1 在独立临时工程比较移走源、移走产物与解除登记后重扫的结果，复原输入后确认恢复。
- US2 用真实快照对比未改动的旧产物与人工修改、换对象、缺根、冲突、未完成扫描等保护场景，写明后续清理的前提。

## Non-goals

不实现引擎自动清理，不改变登记接口、序列化、导入器协议和资产浏览器，不处理用户工程或假定磁盘名字能证明所有权。

## Capabilities

### New Capabilities

- `source-output-retirement` — 用真实 PNG 和 OBJ 重扫区分登记、产物和源文件的生命周期，记录可复核的归属条件。

### Modified Capabilities

无。

## Impact

I2 计划在香港时间 07:54 前完成。涉及GPUBackendTester 的 TestSourceImporters、归属审计测试、路线图和网页手册。
