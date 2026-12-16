## Why

C# 工程和 ECS 系统需要与原生引擎共用采样点和调用栈。现有托管基准能测单段墙钟时间，但不能直接关联一次跨语言调用中的工作。

## What Changes

- US1 通过 CA_BIND 和现有 CodeGen 暴露原生采样点及定长值操作，C# 提供 Profiler.Scope、ProfilerMarker.Auto 和计数器。
- US2 区分首次注册与稳定调用，保证关闭采集时跳过逐次跨界，热路径无托管堆分配。
- US3 覆盖异常退出、非托管回调、脚本热重载、旧版本释放及独立会话。

## Non-goals

不引入第二套生成器，不向脚本暴露后端类型或指针，不承诺同步作用域跨 await。

## Capabilities

### New Capabilities

- `managed-profiler` — 统一的托管插桩和可重载生命周期。

### Modified Capabilities

无。

## Impact

依赖 P1，按计划在 P2 后用 Tracy 做跨语言验证。涉及 CSharpHost、Scripting.Managed、Tools/CodeGen 和托管测试。无 Tracy 时仍可生成、构建和执行。
