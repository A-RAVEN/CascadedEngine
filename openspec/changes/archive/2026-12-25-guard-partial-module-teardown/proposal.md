## Why

**RA-04 · P0 · 模块初始化中断后的安全析构**（B02）

CaModuleManager 在工厂登记后、链接前退出时可能按错误长度访问实例表。消除未链接时的越界访问。

## What Changes

- 由实际构造记录驱动销毁，区分工厂、空槽和已构造实例。
- 覆盖未链接退出、中途失败与正常逆序卸载。

## Non-goals

本项不涉及重排模块依赖或改写模块加载协议。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `module-lifecycle`：部分初始化按实际所有权清理。

## Impact

涉及 CACore 的 CaModuleManager 与模块生命周期回归。原始证据与反例见本 change 的设计审查。
