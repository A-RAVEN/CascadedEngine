## Why

US1 编辑器脚本在宿主启动后生成或卸载，Tracy 采集器无法读取相应文件时会请求源码。当前无调用栈配置把请求交给未启动的符号线程，导致采集器和宿主在关闭时互相等待。

## What Changes

- US1 在可选 Profiler_Tracy 中对源码请求显式回复不可用，保留完整位置与事件。
- US2 用真实采集器验证时间戳、文件缺席和编辑器重载，移除采集时限规避。

## Non-goals

不启用符号线程，不引入源码传输，不改变图调度与托管 API。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `tracy-profiler-backend` 增补无可用源码时正常关闭的要求。

## Impact

仅影响带 Tracy 的构建、验收测试及文档。
