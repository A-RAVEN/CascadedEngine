## Why

ScriptTaskBridge 只向后台和串行通道投递。增加主线程目标后，阻塞式 Drain 可能等到一个需要当前线程才能完成的续体。

## What Changes

- US1 增加内部续体投递和归属跟踪，区分主线程、后台和串行执行器。
- US2 让场景切换、热重载和宿主停机都能终结待恢复的操作，验证无旧场景写入。

## Non-goals

不发布脚本 await API，不替换全局 SynchronizationContext，不依赖 C++ stdexec 模块。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `scoped-script-tasks` — 新增要求，托管续体在所属执行位置交付并随场景、程序集和宿主排空。

## Impact

T4a，依赖 T3a，按计划排在 T3b 后。预计 45 分钟，包含复核、验证与归档。

ScriptTaskBridge、ScriptWorkGroup、ScriptTaskScope、CSharpHost 与宿主生命周期。复用原生投递和 WorkerDispatcher。
