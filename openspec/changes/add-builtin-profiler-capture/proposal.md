## Why

日常回归需要可脚本化的离线证据。使用相同插桩的轻量后端可以让无图形界面的测试与本地网页共享数据，并验证接口是否真正独立于 Tracy。

## What Changes

- US1 实现 Profiler_Builtin，支持按需采集、多线程有界记录、丢失计数和安全停止。
- US2 提供有版本的离线文件及可复算 CLI，输出线程、调用树、计数器和耗时分位数。
- US3 提供可离线打开的自包含 HTML 时间线，核对 C++ 与 C# 标记、过滤、缩放和缺失区间。

## Non-goals

不依赖 Tracy 服务、网络、ImGui 或编辑器进程，不引入常驻采集，不在此阶段记录 GPU 查询。

## Capabilities

### New Capabilities

- `builtin-profiler-capture` — 内置有界采集、离线分析和网页时间线。

### Modified Capabilities

无。

## Impact

运行时只依赖 P1。按计划在 P3 后验收混合语言样本。涉及原生后端模块、Tools 和网页报告，沿用 P0 对照负载。
