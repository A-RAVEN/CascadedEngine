## Why

旧采集器依赖全局指针，静态库分布在多个 DLL 中，模块、线程与编辑器可能无法观察同一实例。需要让业务代码长期保留插桩，同时允许宿主不加载任何采集后端。

## What Changes

- US1 提供 Interface/Profiler 的作用域、静态采样点、瞬时标记、计数器、线程名和可选边界标记。
- US2 由宿主创建唯一 ProfilerRuntime，通过 CAModuleManager 显式选择一个后端，支持关闭编译、缺席、停采和重新采集。
- US3 用记录型测试后端验证多 DLL 关联、嵌套、生命周期和低开销路径。

## Non-goals

不绑定 Tracy、ImGui、图形设备或脚本环境。不在线切换二进制，不把同步作用域跨线程使用。

## Capabilities

### New Capabilities

- `profiler-instrumentation` — 可选的进程级插桩服务和原生后端契约。

### Modified Capabilities

无。

## Impact

承接 P0 证据。新增接口与运行时模块，沿用模块工厂和逆序销毁。保留旧计时调用点至 P2 原子迁移，防止两个采集器重复记账。
